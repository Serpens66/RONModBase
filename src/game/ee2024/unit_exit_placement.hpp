#pragma once

#include "hooks/manager.hpp"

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
                      int movement, int radius, Point& result) noexcept {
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

    bool fallback(const void* type, Point origin, Point& result) const noexcept {
        const auto* world = read<const void*>(reinterpret_cast<const void*>(image), world_slot);
        if (!world) return false;
        const auto width = read<int>(world, 0x18);
        const auto height = read<int>(world, 0x1c);
        const auto* cells = read<const std::uint16_t*>(world, 0x138);
        if (!cells || width < 3 || height < 3 || width > 4096 || height > 4096) return false;
        const auto count = static_cast<std::size_t>(width) * height;
        if (read<std::uint32_t>(world, 0x20) != count) return false;
        return find_cell({cells, count}, width, height, origin, read<int>(type, 0x218), radius, result);
    }
};

inline Placement placement;

inline int __fastcall search(void* type, void*, int x, int y, int* out_x, int* out_y, int minimum,
    int maximum, int step, std::uint32_t angle, int filter, int unit, int player, int relaxed,
    int formation, int holder, int holder_player, int region) noexcept {
    using Search = int(__thiscall*)(void*, int, int, int*, int*, int, int, int, std::uint32_t,
        int, int, int, int, int, int, int, int);
    const auto native = reinterpret_cast<Search>(placement.image + native_search);
    const auto status = native(type, x, y, out_x, out_y, minimum, maximum, step, angle, filter, unit, player,
                               relaxed, formation, holder, holder_player, region);
    if (!status || !placement.radius) return status;

    Point result{};
    if (!placement.fallback(type, {x, y}, result)) return status;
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
