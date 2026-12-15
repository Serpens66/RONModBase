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

struct Mountains {
    std::uintptr_t data;
    std::span<const int> xs, ys, map;
    std::span<const std::uintptr_t> templates;
    unsigned count;
};

std::optional<Mountains> read_mountains(std::uintptr_t base) noexcept {
    const auto object = read<std::uintptr_t>(base + 0x8061cc);
    if (!object) return std::nullopt;
    const auto* vbtable = read<const std::int32_t*>(object, 4);
    if (!vbtable) return std::nullopt;
    const auto data = object + 4 + vbtable[2];
    const auto xs = native_array<int>(data + 0x68), ys = native_array<int>(data + 0x84);
    const auto map = native_array<int>(data + 0xbc);
    const auto templates = native_array<std::uintptr_t>(data + 0x4c);
    const auto count = read<unsigned>(data, 0xa4);
    if (!xs || !ys || !map || !templates || count > std::min({xs->size(), ys->size(), map->size()}) ||
        !std::ranges::all_of(map->first(count), [&](int index) {
            return index >= 0 && static_cast<unsigned>(index) < templates->size() && (*templates)[index];
        })) return std::nullopt;
    return Mountains{data, *xs, *ys, *map, *templates, count};
}

struct Shape {
    std::span<const int> x, y;
};

std::optional<Shape> read_shape(const Mountains& mountains, unsigned index) noexcept {
    const auto shape = mountains.templates[mountains.map[index]];
    const auto* vbtable = read<const std::int32_t*>(shape, 4);
    if (!vbtable) return std::nullopt;
    const auto data = shape + 4 + vbtable[3];
    const auto x = native_array<int>(data + 0x74), y = native_array<int>(data + 0x90);
    if (!x || !y || x->size() != y->size()) return std::nullopt;
    return Shape{*x, *y};
}

CoordPair world_block(const Mountains& mountains, const Shape& shape, unsigned range, std::size_t n,
                     const World& world) noexcept {
    const auto x = static_cast<std::int64_t>(mountains.xs[range]) + shape.x[n];
    const auto y = static_cast<std::int64_t>(mountains.ys[range]) + shape.y[n];
    if (x < 0 || y < 0 || x >= world.width || y >= world.height) return {-1, -1};
    return {static_cast<int>(x), static_cast<int>(y)};
}

void count_ranges(const World& world, const Mountains& mountains, std::span<const std::uint8_t> textures,
                  RONModBaseMountainRangeCountsV1* counts) noexcept {
    for (unsigned range = 0; range < mountains.count; ++range) {
        const auto shape = read_shape(mountains, range);
        if (!shape || shape->x.empty()) continue;
        int rocks = 0, forest = 0, trees = 0, usable = 0;
        int range_region = -1, land_region = -1;
        unsigned subtype = RONMODBASE_MOUNTAIN_TEXTURE_COUNT;
        for (std::size_t i = 0; i < shape->x.size(); ++i) {
            const auto [x,y] = world_block(mountains, *shape, range, i, world);
            if (x < 0) continue;
            const auto block = world.block(x, y);
            if (!i) range_region = read<std::int16_t>(block, 4);
            const CoordPair center{x * 4 + 2, y * 4 + 2};
            if (!world.rock_at(center)) continue;
            ++rocks;
            if (read<std::uint8_t>(block) & 0x20) {
                ++forest;
                continue;
            }
            const auto center_index = static_cast<std::size_t>(center.y) * world.tile_width + center.x;
            if ((read<std::uint16_t>(world.tiles, center_index * 2) & 0x30) == 0x30) {
                ++trees;
                continue;
            }
            ++usable;
            for (int dy = -1; dy <= 1 && land_region < 0; ++dy) {
                for (int dx = -1; dx <= 1 && land_region < 0; ++dx) {
                    const auto ax = x + dx, ay = y + dy;
                    if (!world.contains(ax, ay) || world.rock_at({ax * 4 + 2, ay * 4 + 2})) continue;
                    const auto adjacent = world.block(ax, ay);
                    if (read<std::int8_t>(adjacent, 2)) continue;
                    land_region = read<std::int16_t>(adjacent, 4);
                    subtype = textures[static_cast<std::size_t>(ay) * world.width + ax];
                }
            }
        }
        auto& row = counts[subtype];
        if (!rocks) ++row.no_rock;
        else if (!usable && forest && !trees) ++row.forest_marked;
        else if (!usable) ++row.tree_marked;
        else if (land_region >= 0 && range_region != land_region) ++row.other_region;
        else ++row.usable;
    }
}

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
    if (!world_address || x < 0 || y < 0) return evidence;

    const World world{read<int>(world_address), read<int>(world_address, 4), read<int>(world_address, 0x18),
        read<int>(world_address, 0x1c), read<std::uintptr_t>(world_address, 0x134),
        read<std::uintptr_t>(world_address, 0x138)};
    if (!world.valid() || !world.contains(x / 768, y / 768)) return evidence;

    const auto mountains = read_mountains(base);
    if (!mountains) return evidence;
    const auto data = mountains->data;
    const auto instances = static_cast<int>(mountains->count);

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

    const auto shape = read_shape(*mountains, range);
    if (!shape) return evidence;

    const auto list = native_array<CoordPair>(reinterpret_cast<std::uintptr_t>(mining_list));
    if (list) evidence.list_entries = static_cast<int>(list->size());
    const auto leaders = read<std::uintptr_t>(base + 0x8061e0);
    for (std::size_t i = 0; i < shape->x.size(); ++i) {
        const auto [wx, wy] = world_block(*mountains, *shape, range, i, world);
        if (wx < 0) continue;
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

bool repair_generated_mountain_ranges(std::uintptr_t base, std::uintptr_t world_address,
                                      std::span<const std::uint8_t> textures,
                                      RONModBaseGeneratedMountainDiagnosticsV1& report) noexcept {
    if (!world_address || world_address != read<std::uintptr_t>(base + 0x8061d0)) return false;
    const World world{read<int>(world_address), read<int>(world_address, 4), read<int>(world_address, 0x18),
        read<int>(world_address, 0x1c), read<std::uintptr_t>(world_address, 0x134),
        read<std::uintptr_t>(world_address, 0x138)};
    if (!world.valid() || world.tile_width != 4LL * world.width || world.tile_height != 4LL * world.height ||
        read<std::uint32_t>(world_address, 0x20) != static_cast<std::uint64_t>(world.tile_width) * world.tile_height ||
        textures.size() != static_cast<std::size_t>(world.width) * world.height) return false;
    const auto mountains = read_mountains(base);
    if (!mountains || mountains->count > textures.size()) return false;
    for (unsigned range = 0; range < mountains->count; ++range) {
        const auto shape = read_shape(*mountains, range);
        if (!shape || shape->x.size() > 4096) return false;
    }

    report = {};
    count_ranges(world, *mountains, textures, report.before);
    using SetTree = void (__thiscall *)(std::uintptr_t, int*, int*, int);
    const auto set_tree = reinterpret_cast<SetTree>(base + 0x2b2060);
    for (unsigned range = 0; range < mountains->count; ++range) {
        const auto shape = *read_shape(*mountains, range);
        for (std::size_t n = 0; n < shape.x.size(); ++n) {
            const auto [x,y] = world_block(*mountains, shape, range, n, world);
            if (x < 0 || !world.rock_at({x * 4 + 2, y * 4 + 2})) continue;
            const auto block = world.block(x, y);
            const auto flags = read<std::uint8_t>(block);
            if (flags & 0x20) {
                *reinterpret_cast<std::uint8_t*>(block) = flags & 0xdf;
                ++report.cleared_forest_blocks;
            }
            for (int ty = y * 4; ty < y * 4 + 4; ++ty) {
                for (int tx = x * 4; tx < x * 4 + 4; ++tx) {
                    const auto tile = static_cast<std::size_t>(ty) * world.tile_width + tx;
                    if ((read<std::uint16_t>(world.tiles, tile * 2) & 0x33) != 0x32) continue;
                    auto cell_x = tx, cell_y = ty;
                    set_tree(world_address, &cell_x, &cell_y, 0);
                    ++report.cleared_tree_tiles;
                }
            }
        }
    }
    count_ranges(world, *mountains, textures, report.after);
    return true;
}

}
