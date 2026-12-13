#include "game/ee2024/mountain_point_indices.hpp"
#include "core/platform.hpp"

#include <array>
#include <cstddef>
#include <cstring>
#include <exception>
#include <limits>
#include <stdexcept>

namespace rf {
namespace {

std::atomic<MountainPointIndices*> installed{};

constexpr std::size_t near_master = 0x4b4;
constexpr std::size_t far_master = 0x5f0;
constexpr std::uint32_t word_max = std::numeric_limits<std::uint16_t>::max();
constexpr std::uint32_t read_continuation = 0x44cdd7;

template<class T>
T field(const void* object, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(object) + offset, sizeof(value));
    return value;
}

const void* master_vertices(const void* helper) noexcept {
    const auto pass = field<std::int32_t>(helper, 0x124);
    const auto count = field<std::int32_t>(helper, 0x58);
    const auto lists = field<const void*>(helper, 0x64);
    return lists && pass >= 0 && pass < count ? field<const void*>(lists, pass * sizeof(void*)) : nullptr;
}

}

MountainPointIndices::~MountainPointIndices() {
    auto active = this;
    installed.compare_exchange_strong(active, nullptr, std::memory_order_release, std::memory_order_relaxed);
}

std::vector<HookRequest> MountainPointIndices::plans() {
    constexpr char feature[] = "mountain_point_indices";
    std::vector<HookRequest> hooks{
        {"reset_mountain_points_on_init", 0x451ccb, {0xf3, 0x0f, 0x11, 0x8b, 0xf0, 0x55, 0, 0},
         HookKind::mid_hook, reinterpret_cast<void*>(reset_hook), nullptr, feature, "ronmodbase"},
        {"reset_mountain_points_on_close", 0x4653cf, {0xc7, 0x87, 0xb0, 0x03, 0, 0, 0, 0, 0, 0},
         HookKind::mid_hook, reinterpret_cast<void*>(reset_hook), nullptr, feature, "ronmodbase"},
        {"read_mountain_point", 0x44cdd0, {0x8b, 0x42, 0x10, 0x0f, 0xb7, 0x1c, 0x48},
         HookKind::mid_hook, reinterpret_cast<void*>(read_hook), nullptr, feature, "ronmodbase"},
    };
    const auto add_stores = [&](const auto& sites, std::string_view name, void* hook) {
        for (std::size_t index = 0; index < sites.size(); ++index) {
            // The six native stores for each LOD have identical registers and instructions.
            hooks.push_back({std::string(name) + std::to_string(index + 1), sites[index],
                {0x66, 0x89, 0x1c, 0x48, 0xff, 0x46, 0x04}, HookKind::mid_hook, hook, nullptr, feature, "ronmodbase"});
        }
    };
    add_stores(std::array{0x470abeu, 0x470b02u, 0x470b46u, 0x470b89u, 0x470bcdu, 0x470c25u},
               "capture_near_mountain_point_", reinterpret_cast<void*>(near_store_hook));
    add_stores(std::array{0x470d1eu, 0x470d62u, 0x470da6u, 0x470de9u, 0x470e2du, 0x470e76u},
               "capture_far_mountain_point_", reinterpret_cast<void*>(far_store_hook));
    return hooks;
}

void MountainPointIndices::attach(std::uintptr_t game_base) {
    if (!game_base || installed.load(std::memory_order_relaxed))
        throw std::logic_error("Invalid mountain point index activation");
    game_base_ = game_base;
    installed.store(this, std::memory_order_release);
}

void MountainPointIndices::clear() noexcept {
    const std::scoped_lock lock(mutex_);
    faces_.clear();
    capture_.store(Capture::empty, std::memory_order_release);
}

void MountainPointIndices::record(safetyhook::Context& context, std::size_t master_offset) noexcept {
    const auto point = static_cast<std::uint32_t>(context.ebx);
    const auto mode = capture_.load(std::memory_order_acquire);
    const bool extended = point > word_max && point <= static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max());
    if (mode == Capture::failed || (!extended && mode == Capture::empty)) return;

    const auto face = reinterpret_cast<const void*>(context.esi);
    const auto index = static_cast<std::int32_t>(context.ecx);
    if (!face) return;
    if (index < 0 || index != field<std::int32_t>(face, 4) || index >= field<std::int32_t>(face, 8)) {
        const std::scoped_lock lock(mutex_);
        faces_.erase(face);
        return;
    }

    const void* vertices{};
    if (extended) {
        const auto terrain = field<const std::byte*>(reinterpret_cast<const void*>(context.ebp - 0x2c), 0);
        if (terrain) vertices = master_vertices(terrain + master_offset);
    }

    const std::scoped_lock lock(mutex_);
    if (capture_.load(std::memory_order_relaxed) == Capture::failed) return;
    if (!vertices || static_cast<std::int32_t>(point) >= field<std::int32_t>(vertices, 4)) {
        const auto previous = faces_.find(face);
        if (previous != faces_.end() && static_cast<std::size_t>(index) < previous->second.extended_indices.size())
            previous->second.extended_indices[index] = 0;
        return;
    }

    try {
        auto& entry = faces_[face];
        if (entry.vertices != vertices) {
            entry.vertices = vertices;
            entry.extended_indices.clear();
        }
        if (static_cast<std::size_t>(index) >= entry.extended_indices.size())
            entry.extended_indices.resize(static_cast<std::size_t>(index) + 1);
        entry.extended_indices[index] = point;
        capture_.store(Capture::active, std::memory_order_release);
    } catch (const std::exception&) {
        faces_.clear();
        capture_.store(Capture::failed, std::memory_order_release);
        runtime_event("Mountain point index storage could not grow; using native indices until terrain rebuild");
    }
}

void MountainPointIndices::restore(safetyhook::Context& context) noexcept {
    if (capture_.load(std::memory_order_acquire) != Capture::active) return;

    const auto face = reinterpret_cast<const void*>(context.edx);
    const auto index = static_cast<std::int32_t>(context.ecx);
    if (!face || index < 0 || index >= field<std::int32_t>(face, 4)) return;

    const std::scoped_lock lock(mutex_);
    const auto entry = faces_.find(face);
    if (entry == faces_.end() || static_cast<std::size_t>(index) >= entry->second.extended_indices.size()) return;

    const auto point = entry->second.extended_indices[index];
    if (!point) return;
    const auto data = field<const void*>(face, 0x10);
    if (!data || static_cast<std::uint16_t>(point) != field<std::uint16_t>(data, index * sizeof(std::uint16_t))) return;
    const auto helper = reinterpret_cast<const void*>(context.edi);
    if (!helper || !field<const void*>(helper, 0x118) ||
        static_cast<std::int32_t>(point) >= field<std::int32_t>(helper, 0x11c)) return;
    const auto vertices = master_vertices(helper);
    if (!vertices || vertices != entry->second.vertices ||
        static_cast<std::int32_t>(point) >= field<std::int32_t>(vertices, 4)) return;

    // Replay the displaced face-data load and provide the full EBX before native remapping.
    context.eax = reinterpret_cast<std::uintptr_t>(data);
    context.ebx = point;
    context.eip = game_base_ + read_continuation;
}

void MountainPointIndices::reset_hook(safetyhook::Context&) noexcept {
    if (const auto adapter = installed.load(std::memory_order_acquire)) adapter->clear();
}

void MountainPointIndices::near_store_hook(safetyhook::Context& context) noexcept {
    if (const auto adapter = installed.load(std::memory_order_acquire)) adapter->record(context, near_master);
}

void MountainPointIndices::far_store_hook(safetyhook::Context& context) noexcept {
    if (const auto adapter = installed.load(std::memory_order_acquire)) adapter->record(context, far_master);
}

void MountainPointIndices::read_hook(safetyhook::Context& context) noexcept {
    if (const auto adapter = installed.load(std::memory_order_acquire)) adapter->restore(context);
}

}
