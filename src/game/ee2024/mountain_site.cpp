#include "game/ee2024/mountain_site.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <limits>
#include <optional>
#include <span>

namespace rf {
namespace {

template<class T>
T read(std::uintptr_t ptr, std::size_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(ptr + offset), sizeof(value));
    return value;
}

template<class T>
std::optional<std::span<const T>> native_array(std::uintptr_t descriptor) noexcept {
    if (!descriptor) return std::nullopt;
    const auto length = read<int>(descriptor, 4), capacity = read<int>(descriptor, 8);
    const auto* values = read<const T*>(descriptor, 0x10);
    if (length < 0 || length > capacity || (length && !values)) return std::nullopt;
    return std::span<const T>{values, static_cast<std::size_t>(length)};
}

struct CoordPair {
    int x;
    int y;
};

struct World {
    int width;
    int height;
    int tile_width;
    int tile_height;
    std::uintptr_t blocks;
    std::uintptr_t tiles;

    bool valid() const noexcept {
        return blocks && tiles && width > 0 && height > 0 && tile_width > 0 && tile_height > 0 &&
            std::uint64_t{static_cast<unsigned>(width)} * height <= std::numeric_limits<std::size_t>::max() / 28 &&
            std::uint64_t{static_cast<unsigned>(tile_width)} * tile_height <= std::numeric_limits<std::size_t>::max() / 2;
    }
    bool contains(int x, int y) const noexcept {
        return x >= 0 && y >= 0 && x < width && y < height;
    }
    std::uintptr_t block(int x, int y) const noexcept {
        return blocks + 28 * (static_cast<std::size_t>(y) * width + x);
    }
    bool rock_at(CoordPair tile) const noexcept {
        return tile.x < tile_width && tile.y < tile_height &&
            (read<std::uint16_t>(tiles, 2 * (static_cast<std::size_t>(tile.y) * tile_width + tile.x)) & 3) == 2;
    }
};

bool accessible(std::uintptr_t leaders, int owner, int territory) noexcept {
    if (territory < 0 || territory == owner) return true;
    if (!leaders || owner < 0 || owner >= 8 || territory >= 8) return false;
    const auto leader = leaders + 0x6eec * owner;
    const auto who = read<int>(leader, 8);
    if (who < 0 || who >= 8) return false;
    return who == territory ||
        (read<int>(leader, 0x74 + 4 * territory) == 2 &&
         read<int>(leaders + 0x6eec * territory, 0x74 + 4 * who) == 2);
}

}

RONModBaseMountainSiteV1 inspect_mountain_site(std::uintptr_t base, int x, int y, int owner,
                                              const void* mining_list) noexcept {
    RONModBaseMountainSiteV1 evidence{};
    evidence.range_index = evidence.distance = evidence.list_entries = evidence.first_excluding_owner = -1;
    const auto world_address = read<std::uintptr_t>(base + 0x8061d0);
    const auto mountain_object = read<std::uintptr_t>(base + 0x8061cc);
    if (!world_address || !mountain_object || x < 0 || y < 0) return evidence;

    const World world{read<int>(world_address), read<int>(world_address, 4), read<int>(world_address, 0x18),
        read<int>(world_address, 0x1c), read<std::uintptr_t>(world_address, 0x134),
        read<std::uintptr_t>(world_address, 0x138)};
    if (!world.valid() || !world.contains(x / 768, y / 768)) return evidence;

    const auto* vbtable = read<const std::int32_t*>(mountain_object, 4);
    if (!vbtable) return evidence;
    const auto data = mountain_object + 4 + vbtable[2];
    const auto xs = native_array<int>(data + 0x68), ys = native_array<int>(data + 0x84);
    const auto map = native_array<int>(data + 0xbc);
    const auto templates = native_array<std::uintptr_t>(data + 0x4c);
    const auto instances = read<int>(data, 0xa4);
    if (!xs || !ys || !map || !templates || instances < 0 ||
        static_cast<unsigned>(instances) > std::min({xs->size(), ys->size(), map->size()}) ||
        !std::ranges::all_of(map->first(static_cast<unsigned>(instances)), [&](int index) {
            return index >= 0 && static_cast<unsigned>(index) < templates->size() && (*templates)[index];
        })) return evidence;

    const auto region = read<std::int16_t>(world.block(x / 768, y / 768), 4);
    if (region < 0) return evidence;
    using Find = int(__thiscall*)(std::uintptr_t, int, int, int, int*);
    const auto find = reinterpret_cast<Find>(base + 0x49cd30);
    int distance{-1};
    const int range = find(data, x, y, region, &distance);
    if (range < 0) {
        const auto any = find(data, x, y, -1, &distance);
        if (any >= instances) return evidence;
        evidence.evidence = any < 0 ? RONMODBASE_MOUNTAIN_SITE_NO_RANGE : RONMODBASE_MOUNTAIN_SITE_OTHER_REGION;
        evidence.range_index = any;
        evidence.distance = any < 0 ? -1 : distance;
        return evidence;
    }
    if (range >= instances) return evidence;
    evidence.evidence = RONMODBASE_MOUNTAIN_SITE_SAME_REGION;
    evidence.range_index = range;
    evidence.distance = distance;

    const auto shape = (*templates)[(*map)[range]];
    const auto* shape_table = read<const std::int32_t*>(shape, 4);
    if (!shape_table) return evidence;
    const auto shape_data = shape + 4 + shape_table[3];
    const auto offsets_x = native_array<int>(shape_data + 0x74), offsets_y = native_array<int>(shape_data + 0x90);
    if (!offsets_x || !offsets_y || offsets_x->size() != offsets_y->size()) return evidence;

    const auto list = native_array<CoordPair>(reinterpret_cast<std::uintptr_t>(mining_list));
    if (list) evidence.list_entries = static_cast<int>(list->size());
    const auto leaders = read<std::uintptr_t>(base + 0x8061e0);
    for (std::size_t i = 0; i < offsets_x->size(); ++i) {
        const auto wx = static_cast<std::int64_t>((*xs)[range]) + (*offsets_x)[i];
        const auto wy = static_cast<std::int64_t>((*ys)[range]) + (*offsets_y)[i];
        if (wx < 0 || wy < 0 || wx >= world.width || wy >= world.height) continue;
        ++evidence.rock_blocks;
        if (wx * 4 + 2 >= world.tile_width || wy * 4 + 2 >= world.tile_height) continue;
        const CoordPair tile{static_cast<int>(wx * 4 + 2), static_cast<int>(wy * 4 + 2)};
        const auto block = world.block(static_cast<int>(wx), static_cast<int>(wy));
        if ((read<std::uint8_t>(block) & 0x20) || !world.rock_at(tile)) continue;
        ++evidence.clear_rock_blocks;

        const auto territory = read<std::int8_t>(block, 0xf);
        if (!accessible(leaders, owner, territory)) {
            ++evidence.territory_excluded;
            if (evidence.first_excluding_owner < 0) evidence.first_excluding_owner = territory;
        } else if (list) {
            if (std::ranges::any_of(*list, [&](const CoordPair& entry) {
                    return entry.x == tile.x && entry.y == tile.y;
                })) ++evidence.matching_blocks;
            else ++evidence.list_excluded;
        }
    }
    return evidence;
}

}
