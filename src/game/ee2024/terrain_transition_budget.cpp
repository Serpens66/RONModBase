#include "game/ee2024/terrain_transition_budget.hpp"

#include <atomic>
#include <cstddef>
#include <cstring>
#include <stdexcept>

namespace rf {
namespace {

std::atomic<TerrainTransitionBudget*> installed{};

template<class T>
T field(const void* object, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(object) + offset, sizeof(value));
    return value;
}

bool patch_fits(const void* terrain, const void* coord, std::int32_t limit) noexcept {
    const auto patch = field<const void*>(coord, 0x2c);
    // Native add_patch returns before looking up its batch when no faces are pending.
    if (!patch || !field<std::int32_t>(patch, 0x3c)) return true;

    const auto bucket = field<std::uint8_t>(patch, 0x54);
    const auto texture = field<std::uint8_t>(patch, 0x55);
    const auto bucket_count = field<std::int32_t>(terrain, 0x3a44);
    const auto texture_count = field<std::int32_t>(terrain, 0x6a60);
    const auto buckets = field<const void*>(terrain, 0x3a50);
    if (!buckets || bucket >= bucket_count || texture >= texture_count) return false;

    // Each bucket contains one Vert3Array per base texture. The count is in vertices.
    const auto vertices = field<const void*>(buckets, bucket * sizeof(void*));
    if (!vertices) return false;
    const auto count = field<std::int32_t>(vertices, texture * 0x1c + 4);
    return count >= 0 && count <= limit;
}

void __fastcall add_patch_hook(void* terrain, void*, const void* coord, int lod) {
    installed.load(std::memory_order_acquire)->add_patch(terrain, coord, lod);
}

}

TerrainTransitionBudget::~TerrainTransitionBudget() {
    auto active = this;
    installed.compare_exchange_strong(active, nullptr, std::memory_order_release, std::memory_order_relaxed);
}

HookRequest TerrainTransitionBudget::plan() {
    return {"terrain_add_transition_patch", 0x4548b0, {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf8},
            HookKind::inline_hook, reinterpret_cast<void*>(add_patch_hook), &original_,
            "terrain_transition_budget", "ronmodbase"};
}

void TerrainTransitionBudget::attach(std::uint32_t limit) {
    if (limit > max_limit || installed.load(std::memory_order_relaxed))
        throw std::logic_error("Invalid terrain transition budget activation");
    limit_ = static_cast<std::int32_t>(limit);
    installed.store(this, std::memory_order_release);
}

void TerrainTransitionBudget::add_patch(void* terrain, const void* coord, int lod) const {
    if (!terrain || !coord || !patch_fits(terrain, coord, limit_)) return;
    using Native = void(__thiscall*)(void*, const void*, int);
    reinterpret_cast<Native>(original_)(terrain, coord, lod);
}

}
