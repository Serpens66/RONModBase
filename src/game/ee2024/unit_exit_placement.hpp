#pragma once

#include "hooks/manager.hpp"
#include "unit_exit_origin.hpp"
#include <RoNFixes/shared_fixes.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <span>

namespace rf::unit_exit_placement {
inline constexpr std::uint32_t max_radius = 24;
inline constexpr std::uint32_t native_search = 0x21de70;
inline constexpr std::uint32_t world_slot = 0x806188;
inline constexpr char feature[] = "unit_exit_placement";
inline constexpr int cell_size = 192;

struct Point {
    int x;
    int y;
};

inline bool accepts(std::uint16_t cell, int movement, bool prefer_clear) noexcept {
    if (movement == 2) return true;
    if (cell & 0x4000) return false;
    const auto terrain = cell & 0x30;
    if (movement == 1) return terrain == 0x20;
    if (terrain == 0x20 || (cell & 0x80)) return false;
    return !prefer_clear || (terrain == 0 && !(cell & 0x2000));
}

inline bool find_cell(std::span<const std::uint16_t> grid, int width, int height, Point origin,
                      int movement, int radius, Point& result, int* found_ring = nullptr) noexcept {
    if (width < 3 || height < 3 || width > 4096 || height > 4096 ||
        grid.size() != static_cast<std::size_t>(width) * height || radius < 1 ||
        radius > static_cast<int>(max_radius) || movement < 0 || movement > 2 ||
        origin.x < 0 || origin.y < 0) return false;

    const auto cx = origin.x / cell_size;
    const auto cy = origin.y / cell_size;
    if (cx >= width || cy >= height) return false;

    for (bool prefer_clear : {true, false}) {
        for (int ring = 1; ring <= radius; ++ring) {
            for (int dy = -ring; dy <= ring; ++dy) {
                const auto y = cy + dy;
                if (y <= 0 || y >= height - 1) continue;
                const auto step = (dy == -ring || dy == ring) ? 1 : 2 * ring;
                for (int dx = -ring; dx <= ring; dx += step) {
                    const auto x = cx + dx;
                    if (x <= 0 || x >= width - 1 || !accepts(grid[y * width + x], movement, prefer_clear))
                        continue;
                    result = {x * cell_size + cell_size / 2, y * cell_size + cell_size / 2};
                    if (found_ring) *found_ring = ring + (prefer_clear ? 0 : 100);
                    return true;
                }
            }
        }
        // The second pass relaxes only the land terrain preference.
        if (movement != 0) break;
    }
    return false;
}

template<class T>
T read(const void* ptr, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(ptr) + offset, sizeof(value));
    return value;
}

struct Placement {
    std::uintptr_t image{};
    int radius{};

    bool fallback(const void* type, Point origin, Point& result,
                  RONModBaseUnitExitPlacementDiagnosticsV1* diagnostic = nullptr) const noexcept {
        const auto* world = read<const void*>(reinterpret_cast<const void*>(image), world_slot);
        if (!world) return false;
        const auto width = read<int>(world, 0x18);
        const auto height = read<int>(world, 0x1c);
        const auto* cells = read<const std::uint16_t*>(world, 0x138);
        if (!cells || width < 3 || height < 3 || width > 4096 || height > 4096) return false;
        const auto count = static_cast<std::size_t>(width) * height;
        if (read<std::uint32_t>(world, 0x20) != count) return false;
        const auto movement = read<int>(type, 0x218);
        if (diagnostic && origin.x >= 0 && origin.y >= 0 && origin.x / cell_size < width &&
            origin.y / cell_size < height && movement >= 0 && movement <= 2) {
            diagnostic->flags |= RONMODBASE_UNIT_EXIT_HAS_GRID;
            diagnostic->origin_cell_x = origin.x / cell_size;
            diagnostic->origin_cell_y = origin.y / cell_size;
            diagnostic->movement = movement;
            for (int dy = -6; dy <= 6; ++dy) for (int dx = -6; dx <= 6; ++dx) {
                const auto x = diagnostic->origin_cell_x + dx, y = diagnostic->origin_cell_y + dy;
                if (x < 0 || y < 0 || x >= width || y >= height) continue;
                const auto cell = cells[y * width + x];
                ++diagnostic->sampled_cells;
                diagnostic->blocked_cells += (cell & 0x4000) != 0;
                diagnostic->building_cells += (cell & 0x80) != 0;
                diagnostic->water_cells += (cell & 0x30) == 0x20;
            }
        }
        return find_cell({cells, count}, width, height, origin, movement, radius, result,
                         diagnostic ? &diagnostic->ring : nullptr);
    }
};

inline Placement placement;
inline thread_local RONModBaseUnitExitPlacementDiagnosticsV1 diagnostics{};

inline bool read_diagnostics(RONModBaseUnitExitPlacementDiagnosticsV1& out) noexcept {
    if (!placement.image || !placement.radius) return false;
    out = diagnostics;
    return true;
}
static_assert(sizeof(RONModBaseUnitExitPlacementDiagnosticsV1) == 80);

inline int __fastcall search(void* type, void*, int x, int y, int* out_x, int* out_y, int minimum,
    int maximum, int step, std::uint32_t angle, int filter, int unit, int player, int relaxed,
    int formation, int holder, int holder_player, int region) noexcept {
    using Search = int(__thiscall*)(void*, int, int, int*, int*, int, int, int, std::uint32_t,
        int, int, int, int, int, int, int, int);
    const auto native = reinterpret_cast<Search>(placement.image + native_search);
    const auto status = native(type, x, y, out_x, out_y, minimum, maximum, step, angle, filter, unit, player,
                               relaxed, formation, holder, holder_player, region);
    if (!status || !placement.radius) return status;

    // Copy diagnostics only at this authenticated synchronous native exit.
    const auto origin = unit_exit_origin::capture(placement.image,
        static_cast<std::uint8_t>(player), static_cast<std::int16_t>(unit), type);
    const auto failures = diagnostics.native_failures + 1;
    const auto successes = diagnostics.fallback_successes;
    diagnostics = {};
    diagnostics.native_failures = failures;
    diagnostics.fallback_successes = successes;
    diagnostics.flags = RONMODBASE_UNIT_EXIT_HAS_FAILURE;
    diagnostics.origin_cell_x = diagnostics.origin_cell_y = diagnostics.movement = diagnostics.ring = -1;
    diagnostics.unit_owner = origin.owner;
    diagnostics.unit_slot = origin.slot;
    diagnostics.unit_uid = origin.unit_uid;
    diagnostics.unit_type = origin.unit_type;
    diagnostics.holder_kind = static_cast<std::uint32_t>(origin.holder);
    diagnostics.building_type = origin.building_type;
    if (origin.unit_type >= 0) diagnostics.flags |= RONMODBASE_UNIT_EXIT_HAS_UNIT;

    Point result{};
    if (!placement.fallback(type, {x, y}, result, &diagnostics)) return status;
    ++diagnostics.fallback_successes;
    *out_x = result.x;
    *out_y = result.y;
    return 0;
}

inline std::array<HookRequest, 3> plans(std::uintptr_t base, bool enable) {
    std::array<HookRequest, 3> result{{
        {"unit_exit_uncontained_retry", 0x217dd1, {0xe8,0x9a,0x60,0,0}, HookKind::guard,
         nullptr, nullptr, feature, "ronmodbase"},
        {"unit_exit_radiusless_retry", 0x21855c, {0xe8,0x0f,0x59,0,0}, HookKind::guard,
         nullptr, nullptr, feature, "ronmodbase"},
        {"unit_exit_radius_retry", 0x218642, {0xe8,0x29,0x58,0,0}, HookKind::guard,
         nullptr, nullptr, feature, "ronmodbase"}
    }};
    if (enable) {
        for (auto& site : result) {
            const auto displacement = reinterpret_cast<std::uintptr_t>(search) - (base + site.rva + 5);
            site.kind = HookKind::bytes;
            site.replacement = site.expected;
            std::memcpy(site.replacement.data() + 1, &displacement, sizeof(displacement));
        }
    }
    return result;
}
}
