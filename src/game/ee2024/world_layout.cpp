#include "game/ee2024/world_layout.hpp"

#include <algorithm>
#include <cstring>
#include <intrin.h>
#include <limits>
#include <utility>

namespace rf::world_layout {
namespace {

constexpr char feature[] = "world_layout_publication";
constexpr std::uintptr_t active_world = 0x806188;
constexpr std::uintptr_t active_regions = 0x8061b8;
constexpr std::uint32_t point_check = 0x29d6c1;
constexpr std::uint32_t call_size = 5;
constexpr unsigned max_region = 31;
constexpr unsigned max_players = 8;
constexpr unsigned region_stride = 0x88;
constexpr unsigned region_slots = 128;
constexpr unsigned tile_stride = 0x1c;

thread_local void* publishing_map;

struct Point {
    unsigned region;
    int x;
    int y;
};
thread_local const Point* approved_point;

struct PointScope {
    explicit PointScope(const Point& point) noexcept { approved_point = &point; }
    ~PointScope() { approved_point = nullptr; }
};

struct PublishScope {
    void* previous;
    explicit PublishScope(void* map) noexcept : previous(std::exchange(publishing_map, map)) {}
    ~PublishScope() { publishing_map = previous; }
};

template <class T>
T read(std::uintptr_t address, std::size_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof(value));
    return value;
}

template <class T>
void write(std::uintptr_t address, std::size_t offset, T value) noexcept {
    std::memcpy(reinterpret_cast<void*>(address + offset), &value, sizeof(value));
}

__declspec(noinline) int __fastcall point_grow_valid(void* map, void*, int region, int x, int y) {
    if (map == publishing_map && approved_point && approved_point->region == static_cast<unsigned>(region) &&
        approved_point->x == x && approved_point->y == y)
        return 1;
    const auto base = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - point_check - call_size;
    using GrowValid = int(__thiscall*)(void*, int, int, int);
    return reinterpret_cast<GrowValid>(base + 0x29d000)(map, region, x, y);
}

std::uint32_t bypass_displacement(std::uintptr_t base) noexcept {
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(point_grow_valid) -
                                     (base + point_check + call_size));
}

bool valid_layout(const Layout& layout) noexcept {
    const auto starts = layout.starts.size();
    if (layout.width < 2 || layout.height < 2 || starts == 0 || starts > max_players)
        return false;
    const auto size = static_cast<std::uint64_t>(layout.width) * layout.height;
    if (size > std::numeric_limits<std::uint32_t>::max() / tile_stride || size != layout.regions.size())
        return false;
    if (std::ranges::any_of(layout.regions, [](auto region) { return region > max_region; }))
        return false;
    // The native start writer also marks the tile to the west, north, and northwest.
    return std::ranges::all_of(layout.starts, [&](Position p) {
        return p.x > 0 && p.y > 0 && p.x < layout.width && p.y < layout.height &&
            layout.regions[static_cast<std::size_t>(p.y) * layout.width + p.x] != 0;
    });
}

void tune_region(std::uintptr_t table, unsigned id, bool player) noexcept {
    const auto region = table + id * region_stride;
    const int factor = player ? 12 : 6;
    write(region, 0, factor);
    write(region, 4, factor);
    if (player) write(region, 8, read<std::uint32_t>(region, 8) | 2);
}

}

std::array<HookRequest, 3> plans(std::uintptr_t base) {
    std::vector<std::uint8_t> bypass{0xe8, 0, 0, 0, 0};
    const auto displacement = bypass_displacement(base);
    std::memcpy(bypass.data() + 1, &displacement, sizeof(displacement));
    return {{
        {"world_layout_point_arguments", 0x29d6bb, {0x50, 0x51, 0x8b, 0x4d, 0xf0, 0x53},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"world_layout_point_grow_valid", point_check, {0xe8, 0x3a, 0xf9, 0xff, 0xff},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase", std::move(bypass)},
        {"world_layout_point_result", 0x29d6c6, {0x85, 0xc0, 0x75, 0x13},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}

bool publish(std::uintptr_t base, void* map, void* world, const Layout& layout) {
    if (!base || !map || !world || publishing_map || !valid_layout(layout))
        return false;
    if (read<std::uint8_t>(base + point_check) != 0xe8 ||
        read<std::uint32_t>(base + point_check, 1) != bypass_displacement(base))
        return false;

    if (read<void*>(base + active_world) != world) return false;
    const auto world_address = reinterpret_cast<std::uintptr_t>(world);
    const auto tiles = read<std::uintptr_t>(world_address, 0x134);
    if (!tiles || read<int>(world_address) != layout.width || read<int>(world_address, 4) != layout.height ||
        read<std::uint32_t>(world_address, 8) != layout.regions.size())
        return false;
    const auto regions = read<std::uintptr_t>(base + active_regions);
    if (!regions || read<int>(regions, 4) < static_cast<int>(region_slots))
        return false;
    const auto table = read<std::uintptr_t>(regions, 0x10);
    if (!table || !read<std::uintptr_t>(world_address, 0xf8) ||
        read<std::uint32_t>(world_address, 0xf4) < (layout.regions.size() + 7) / 8 ||
        read<int>(world_address, 0x84) || read<int>(world_address, 0xa0) ||
        read<int>(world_address, 0xbc) || read<int>(world_address, 0xd8))
        return false;
    for (unsigned region = 1; region <= max_region; ++region)
        if (read<int>(table + region * region_stride, 0x14) != 0) return false;
    for (std::size_t cell = 0; cell < layout.regions.size(); ++cell)
        if (read<std::uint16_t>(tiles + cell * tile_stride, 4) != 0) return false;

    using AddStart = int(__thiscall*)(void*, int*, int*);
    using MakeRegion = void(__thiscall*)(void*, int, int, int, int);
    using AddPoint = int(__thiscall*)(void*, int, int, int);
    const auto add_start = reinterpret_cast<AddStart>(base + 0x2b2de0);
    const auto make_region = reinterpret_cast<MakeRegion>(base + 0x29d3f0);
    const auto add_point = reinterpret_cast<AddPoint>(base + 0x29d5a0);

    const PublishScope scope(map);
    std::array<bool, max_region + 1> made{};
    unsigned region = 0;
    for (const auto start : layout.starts) {
        ++region;
        auto x = start.x;
        auto y = start.y;
        add_start(world, &x, &y);
        make_region(map, region, start.x, start.y, 0);
        tune_region(table, region, true);
        made[region] = true;
    }

    for (std::size_t cell = 0; cell < layout.regions.size(); ++cell) {
        region = layout.regions[cell];
        if (!region) continue;
        const int x = static_cast<int>(cell % layout.width);
        const int y = static_cast<int>(cell / layout.width);
        if (!made[region]) {
            make_region(map, region, x, y, 0);
            tune_region(table, region, false);
            made[region] = true;
        }
        // Map::point retains an existing assignment at a region origin.
        const Point point{region, x, y};
        const PointScope permit(point);
        add_point(map, region, x, y);
    }
    return true;
}

}
