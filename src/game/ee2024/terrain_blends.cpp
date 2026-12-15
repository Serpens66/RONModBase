#include "game/ee2024/terrain_blends.hpp"
#include "hooks/simulation_state.hpp"
#include "game/ee2024/world_generation.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>

namespace rf::terrain_blends {
namespace {

constexpr char feature[] = "terrain_blend_coast_any_fertile";
constexpr char neighbor_feature[] = "terrain_blend_neighbors";
constexpr std::uintptr_t active_tileset = 0xa885f0;
constexpr std::uintptr_t world_slot = 0x8061d0;
constexpr std::uint32_t accepted_combo = 0x47ac04;
constexpr std::uint32_t use_overlay = 0x462fcd;
constexpr int tile_stride = 28;
std::atomic<NeighborBlend*> installed{};

template <class T>
T read(std::uintptr_t address, std::ptrdiff_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof(value));
    return value;
}

int nearest_overlay(std::uintptr_t world, int x, int y, bool coastal, int subtype, int fertile_count) noexcept {
    if (!world) return -1;
    const auto width = read<int>(world);
    const auto height = read<int>(world, 4);
    const auto tiles = read<std::uintptr_t>(world, 0x134);
    const auto cells = static_cast<std::int64_t>(width) * height;
    if (!tiles || x < 0 || y < 0 || x >= width || y >= height ||
        cells > (std::numeric_limits<std::uintptr_t>::max() - tiles) / tile_stride ||
        cells != read<std::uint32_t>(world, 8)) return -1;

    const int radius = coastal ? 2 : 1;
    const int limit = coastal ? fertile_count : std::min(subtype, fertile_count);
    std::array<unsigned, 256> counts{};
    for (int dy = -radius; dy <= radius; ++dy) {
        if (dy < -y || dy >= height - y) continue;
        for (int dx = -radius; dx <= radius; ++dx) {
            if ((!dx && !dy) || dx < -x || dx >= width - x) continue;
            const auto cell = static_cast<std::uintptr_t>(y + dy) * width + (x + dx);
            const auto neighbor = tiles + cell * tile_stride;
            const auto texture = read<std::uint8_t>(neighbor, 3);
            if (read<std::uint8_t>(neighbor, 2) == 0 && texture < limit) ++counts[texture];
        }
    }
    const auto end = counts.begin() + limit;
    const auto best = std::max_element(counts.begin(), end);
    return best != end && *best ? static_cast<int>(best - counts.begin()) : -1;
}

void allow_neighbors(safetyhook::Context& context) noexcept {
    const auto* blend = installed.load(std::memory_order_acquire);
    if (!blend || static_cast<int>(context.eax) <= 1) return;
    const auto tileset = read<std::uintptr_t>(blend->image, active_tileset);
    if (!blend->matches(tileset)) return;
    const auto category = read<std::uint32_t>(context.ebp, 8);
    const auto count = static_cast<std::uint32_t>(subtype_count(tileset, category));
    if (context.esi < count && context.ecx < count)
        context.eip = blend->image + accepted_combo;
}

void select_overlay(safetyhook::Context& context) noexcept {
    const auto* blend = installed.load(std::memory_order_acquire);
    if (!blend || context.ebx > 1 || context.edx > 255 || !blend->matches(context.ecx)) return;
    const bool coastal = context.ebx == 1;
    const int fertile_count = subtype_count(context.ecx, 0);
    const int current_count = coastal ? subtype_count(context.ecx, 1) : fertile_count;
    const int subtype = static_cast<int>(context.edx);
    if (!fertile_count || subtype >= current_count) return;

    const auto world = read<std::uintptr_t>(blend->image, world_slot);
    const auto x = read<int>(context.ebp, -0x18);
    const auto y = read<int>(context.ebp, -0x20);
    int overlay = nearest_overlay(world, x, y, coastal, subtype, fertile_count);
    if (overlay < 0 && coastal) {
        overlay = world_generation::planned_ground(world, x, y);
        if (overlay < 0 || overlay >= fertile_count) {
            SimulationStateDispatch::observe_loading_coast(blend->image, world, x, y);
            overlay = read<int>(context.ecx, 0x62c);
        }
    }
    if (overlay < 0 || overlay >= fertile_count) return;

    context.ebx = 0;
    context.edx = overlay;
    std::memcpy(reinterpret_cast<void*>(context.ebp - 0x28), &overlay, sizeof(overlay));
    context.eip = blend->image + use_overlay;
}

}

NeighborBlend::~NeighborBlend() {
    auto* current = this;
    installed.compare_exchange_strong(current, nullptr, std::memory_order_release, std::memory_order_relaxed);
}

void NeighborBlend::attach(std::uintptr_t base) noexcept {
    image = base;
    installed.store(this, std::memory_order_release);
}

std::wstring_view tileset_name(std::uintptr_t tileset) noexcept {
    if (!tileset) return {};
    const auto data = read<std::uintptr_t>(tileset);
    const auto length = read<std::uint16_t>(tileset, 8);
    if (!data || !length) return {};
    const auto* text = read<std::uint8_t>(tileset, 10) & 1
        ? reinterpret_cast<const wchar_t*>(data) : read<const wchar_t*>(data);
    return text ? std::wstring_view(text + read<std::uint16_t>(tileset, 6), length) : std::wstring_view{};
}

int subtype_count(std::uintptr_t tileset, std::uint32_t category) noexcept {
    if (!tileset) return 0;
    const auto length = read<std::int32_t>(tileset, 0x20c);
    const auto counts = read<const int*>(tileset, 0x218);
    if (!counts || length <= 0 || category >= static_cast<std::uint32_t>(length)) return 0;
    return std::clamp(counts[category], 0, 256);
}

bool NeighborBlend::matches(std::uintptr_t tileset) const noexcept {
    return tilesets.contains(tileset_name(tileset));
}

bool NeighborBlend::active_for(std::uintptr_t base, std::uintptr_t tileset) noexcept {
    const auto* blend = installed.load(std::memory_order_acquire);
    return blend && blend->image == base && blend->matches(tileset);
}

std::array<HookRequest, 5> NeighborBlend::plans(std::uintptr_t base) {
    std::vector<std::uint8_t> tileset_load{0x8b, 0x0d, 0, 0, 0, 0};
    const auto address = base + active_tileset;
    std::memcpy(tileset_load.data() + 2, &address, sizeof(address));
    return {{
        {"terrain_same_category_test", 0x47abff, {0x83, 0xf8, 1, 0x7f, 0x0d},
         HookKind::mid_hook, reinterpret_cast<void*>(allow_neighbors), nullptr, neighbor_feature, "ronmodbase"},
        {"terrain_same_category_result", accepted_combo,
         {0x33, 0xc0, 0x3b, 0xf1, 0x5e, 0x0f, 0x9d, 0xc0, 0x40, 0x5d, 0xc2, 0x10, 0},
         HookKind::guard, nullptr, nullptr, neighbor_feature, "ronmodbase"},
        {"terrain_overlay_active_tileset", 0x462fa2, std::move(tileset_load),
         HookKind::guard, nullptr, nullptr, neighbor_feature, "ronmodbase"},
        {"terrain_neighbor_overlay", 0x462fa8,
         {0x85, 0xd2, 0x75, 0x1d, 0x85, 0xdb, 0x74, 0x1d, 0x83, 0xfb, 1, 0x75, 0x0a,
          0x8b, 0x91, 0x2c, 0x06, 0, 0, 0x33, 0xdb, 0xeb, 0x0b, 0x8b, 0x81, 0x18, 0x02, 0, 0,
          0x4b, 0x8b, 0x14, 0x98, 0x4a, 0x89, 0x55, 0xd8},
         HookKind::mid_hook, reinterpret_cast<void*>(select_overlay), nullptr, neighbor_feature, "ronmodbase"},
        {"terrain_overlay_texture_category", use_overlay, {0x8d, 0x04, 0xdd, 0, 0, 0, 0, 0x2b, 0xc3},
         HookKind::guard, nullptr, nullptr, neighbor_feature, "ronmodbase"},
    }};
}

std::array<HookRequest, 5> coast_any_fertile_plans() {
    // The native category branches still select the path. Only the result of
    // the coast-base subtype comparison changes, with the original direction.
    return {{
        {"fertile_to_coast_branch", 0x47ac18,
         {0x85, 0xc9, 0x75, 0x1b, 0x83, 0xfa, 1, 0x75, 0x3a, 0x8b, 0x50, 0x20, 0x33, 0xc0,
          0x8b, 0x4d, 0x0c, 0x5e, 0x3b, 0x8a, 0x2c, 0x06, 0, 0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"allow_fertile_to_coast", 0x47ac30, {0x0f, 0x94, 0xc0}, HookKind::bytes, nullptr, nullptr,
         feature, "ronmodbase", {0xb0, 1, 0x90}},
        {"coast_to_fertile_branch", 0x47ac33,
         {0x5d, 0xc2, 0x10, 0, 0x83, 0xf9, 1, 0x75, 0x1f, 0x85, 0xd2, 0x75, 0x1b, 0x8b, 0x50, 0x20,
          0xbe, 2, 0, 0, 0, 0x8b, 0x4d, 0x14, 0x33, 0xc0, 0x3b, 0x8a, 0x2c, 0x06, 0, 0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"allow_coast_to_fertile", 0x47ac53, {0x0f, 0x44, 0xc6}, HookKind::bytes, nullptr, nullptr,
         feature, "ronmodbase", {0x8b, 0xc6, 0x90}},
        {"coast_to_fertile_return", 0x47ac56, {0x5e, 0x5d, 0xc2, 0x10, 0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}

}
