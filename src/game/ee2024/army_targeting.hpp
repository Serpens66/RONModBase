#pragma once

#include <RoNFixes/shared_fixes.h>
#include <RoNFixes/simulation.h>

#include "hooks/manager.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace rf::army_targeting {

inline constexpr std::uint32_t choice_rva = 0x2f8206;
inline constexpr std::uint32_t march_return_rva = 0x2f4038;
inline constexpr std::uint32_t transport_return_rva = 0x2f493f;
inline constexpr std::uint32_t maximum_radius_tiles = 4096;
inline constexpr int owners = 8;
inline constexpr int army_slots = 16;
inline constexpr int tile_size = 768;

inline std::uintptr_t image{};
inline RONModBaseArmyTargetingSettingsV1 settings{};

struct FlankingSettings {
    std::uint32_t cooldown_frames{};
    std::uint32_t defender_radius_tiles{};
    std::uint32_t first_building_type{};
    std::uint32_t fallback_weight{};
    std::vector<std::uint16_t> weights;

    bool operator==(const FlankingSettings&) const = default;

    int weight(int type) const noexcept {
        if (type >= 0 && static_cast<std::uint32_t>(type) >= first_building_type) {
            const auto offset = static_cast<std::uint32_t>(type) - first_building_type;
            if (offset < weights.size()) return weights[offset];
        }
        return fallback_weight;
    }
};

inline FlankingSettings flanking;
inline constexpr std::string_view flanking_state_id = "@army_flanking";
inline std::array<std::int32_t, owners * army_slots> flank_attempts{};

inline std::uint32_t __stdcall write_flanking_state(std::uint8_t* data, std::uint32_t length) noexcept {
    if (!data || length != sizeof flank_attempts) return 0;
    std::memcpy(data, flank_attempts.data(), length);
    return 1;
}

inline std::uint32_t __stdcall validate_flanking_state(const std::uint8_t* data, std::uint32_t length) noexcept {
    if (!data || length != sizeof flank_attempts) return 0;
    decltype(flank_attempts) loaded;
    std::memcpy(loaded.data(), data, length);
    return std::ranges::all_of(loaded, [](int frame) { return frame >= 0; });
}

inline void __stdcall restore_flanking_state(const std::uint8_t* data, std::uint32_t length) noexcept {
    if (validate_flanking_state(data, length)) std::memcpy(flank_attempts.data(), data, length);
    else flank_attempts.fill(0);
}

inline constexpr RONModBaseSimulationStateV1 flanking_state{
    sizeof(RONModBaseSimulationStateV1), 1, sizeof(flank_attempts),
    write_flanking_state, validate_flanking_state, restore_flanking_state};

template<class T>
T read(std::uintptr_t address, std::ptrdiff_t offset = 0) noexcept {
    return *reinterpret_cast<const T*>(address + offset);
}

struct Target {
    int owner;
    int slot;

    bool operator==(const Target&) const = default;
};

struct List {
    std::uintptr_t table{};
    int count{};

    explicit List(std::uintptr_t descriptor) noexcept {
        const auto length = read<int>(descriptor, 4);
        if (length <= 0 || length > read<int>(descriptor, 8)) return;
        table = read<std::uintptr_t>(descriptor, 0x10);
        if (table) count = length;
    }

    std::uintptr_t at(int index) const noexcept {
        if (index < 0 || index >= count) return 0;
        return read<std::uintptr_t>(table, index * sizeof(std::uintptr_t));
    }
};

struct Position {
    int x;
    int y;
};

struct Map {
    std::uintptr_t tiles;
    int width;
    int height;

    int region(Position p) const noexcept {
        if (p.x < 0 || p.y < 0) return -1;
        const int x = p.x / tile_size;
        const int y = p.y / tile_size;
        if (!tiles || x >= width || y >= height) return -1;
        const auto index = static_cast<std::size_t>(y) * width + x;
        return read<std::int16_t>(tiles, index * 0x1c + 4);
    }
};

inline Position position(std::uintptr_t object) noexcept {
    return {read<int>(object, 0x10) ^ 0x63637, read<int>(object, 0x14) ^ 0x63637};
}

inline std::uintptr_t object_entry(std::uintptr_t objects, Target id) noexcept {
    const auto entry = List(objects + 4 + id.owner * 0x1c).at(id.slot);
    if (!entry || read<std::uint8_t>(entry, 9) != id.owner || read<std::int16_t>(entry, 0xa) != id.slot) return 0;
    return entry;
}

inline std::uintptr_t active_object(std::uintptr_t objects, Target id) noexcept {
    const auto entry = object_entry(objects, id);
    return entry && (read<std::uint8_t>(entry, 8) & 1) ? entry : 0;
}

inline bool army_position(std::uintptr_t army, int owner, std::uintptr_t objects, const List& groups,
                          int first_building, Position& result) noexcept {
    constexpr int sample_limit = 12;
    const auto group_count = std::min<int>(read<std::int16_t>(army, 0x96), 16);
    std::int64_t x = 0;
    std::int64_t y = 0;
    int sampled = 0;
    for (int i = 0; i < group_count && sampled < sample_limit; ++i) {
        const int group_index = read<int>(army, 0x54 + i * 4);
        if (group_index < 0 || group_index >= std::min(groups.count, 512)) continue;
        const auto group = groups.table + group_index * 0x9d4;
        const int members = std::min(read<int>(group, 0xc), 8);
        for (int member = 0; member < members && sampled < sample_limit; ++member) {
            const int slot = read<std::int16_t>(group, 0x8cc + member * 2);
            if (slot < 0 || slot >= first_building) continue;
            const auto unit = active_object(objects, {owner, slot});
            if (!unit) continue;
            const auto p = position(unit);
            x += p.x;
            y += p.y;
            ++sampled;
        }
    }
    if (!sampled) return false;
    result = {static_cast<int>(x / sampled), static_cast<int>(y / sampled)};
    return true;
}

inline bool within_radius(Position a, Position b, std::uint32_t radius_tiles) noexcept {
    const auto x = std::abs(static_cast<std::int64_t>(a.x) - b.x) / 192;
    const auto y = std::abs(static_cast<std::int64_t>(a.y) - b.y) / 192;
    const auto low = std::min(x, y);
    const auto high = std::max(x, y);
    return high + low * low / (2 * high + 1) <= radius_tiles * 4;
}

inline bool active_land_army(std::uintptr_t army, int owner) noexcept {
    return army && read<std::int16_t>(army, 0) && !read<int>(army, 0x24) && read<std::int16_t>(army, 0x94) == owner;
}

inline std::uintptr_t leader(int owner) noexcept {
    return image + 0xa3a390 + owner * 0x6eec;
}

inline bool active_ai(int owner) noexcept {
    return (read<std::uint32_t>(leader(owner)) & 5) == 1;
}

inline List armies(int owner) noexcept {
    return List(image + 0x809700 + owner * 0x1c);
}

inline int flank_slot(std::uintptr_t army, int owner) noexcept {
    if (read<int>(army, 0x10) < 20) return -1;
    const auto list = armies(owner);
    int own_slot = -1;
    int qualifying = 0;
    for (int slot = 0; slot < std::min(list.count, army_slots); ++slot) {
        const auto neighbor = list.at(slot);
        if (!active_land_army(neighbor, owner) || read<int>(neighbor, 0x10) < 20) continue;
        ++qualifying;
        if (neighbor == army) own_slot = slot;
    }
    return qualifying >= 3 && own_slot % 3 == 2 ? own_slot : -1;
}

inline int building_value(std::uintptr_t entry, bool center) noexcept {
    const auto vtable = read<std::uintptr_t>(entry);
    const auto type = read<std::uintptr_t>(entry, 0x18);
    if (!vtable || !type) return -1;
    using Hits = int (__thiscall *)(const void*, int);
    const auto hits = reinterpret_cast<Hits>(read<std::uintptr_t>(vtable, 0x11c));
    if (!hits) return -1;
    const auto maximum = hits(reinterpret_cast<const void*>(entry), 0);
    const auto left = static_cast<std::int64_t>(maximum) - read<int>(entry, 0x24);
    if (maximum <= 0 || left <= 0 || (center && left * 100 <= static_cast<std::int64_t>(maximum) * 30)) return -1;
    const auto percent = std::min<std::int64_t>(100, left * 100 / maximum);
    return static_cast<int>(flanking.weight(read<int>(type, 4)) * percent / 100);
}

inline int city_value(std::uintptr_t objects, Target center, int first_building, int object_end,
                      std::uint16_t flags) noexcept {
    int value = 0;
    bool eligible = false;
    auto building = center;
    for (int visited = 0; visited < 400 && building.slot >= first_building && building.slot < object_end; ++visited) {
        const auto entry = object_entry(objects, building);
        if (!entry) break;
        if (read<std::uint8_t>(entry, 8) & 1) {
            const int part = building_value(entry, building == center);
            if (part >= 0) {
                value += part;
                eligible = true;
            }
        }
        building.slot = read<std::int16_t>(entry, 0x74);
    }
    if (!eligible) return 0;
    if (flags & 2) value /= 3;
    else if (flags & 0x1000) value = value * 2 / 3;
    return std::max(1, value);
}

inline int defenders(std::uintptr_t objects, int owner, Position city, int first_building) noexcept {
    const List units(image + 0x80aeb0 + owner * 0x1c);
    const int limit = std::min({units.count, first_building, read<int>(objects, 0x15c + owner * 4)});
    const auto radius = static_cast<std::int64_t>(flanking.defender_radius_tiles) * tile_size;
    int count = 0;
    for (int slot = 0; slot < limit; ++slot) {
        const auto object = active_object(objects, {owner, slot});
        if (!object) continue;
        const auto p = position(object);
        if (std::abs(static_cast<std::int64_t>(p.x) - city.x) > radius ||
            std::abs(static_cast<std::int64_t>(p.y) - city.y) > radius) continue;
        const auto unit = units.at(slot);
        if (!unit || read<std::uint8_t>(unit, 9) != owner || read<std::int16_t>(unit, 0xa) != slot) continue;
        const auto type = read<std::uintptr_t>(unit, 0x18);
        if (type && read<int>(type, 0x218) == 0 && (read<std::uint32_t>(type, 0x2c8) & 0x10000)) ++count;
    }
    return count;
}

inline bool has_army_target(std::uintptr_t army, const List& allies, Target target) noexcept {
    for (int slot = 0; slot < std::min(allies.count, army_slots); ++slot) {
        const auto other = allies.at(slot);
        if (other && other != army && read<std::int16_t>(other) &&
            read<int>(other, 0x30) == target.slot && read<int>(other, 0x34) == target.owner) return true;
    }
    return false;
}

inline Target choose_flank(std::uintptr_t army, int owner, int slot, Target stock, const Map& map, int region,
                           std::uintptr_t objects, int first_building, int object_end) noexcept {
    const auto game = read<std::uintptr_t>(image + 0x8061ec);
    if (!game) return stock;
    const int frame = read<int>(game, 0x550);
    if (frame < 0) return stock;
    auto& previous = flank_attempts[owner * army_slots + slot];
    if (frame >= previous && static_cast<std::uint32_t>(frame - previous) < flanking.cooldown_frames) return stock;
    previous = frame;

    const auto allies = armies(owner);
    Target best = stock;
    std::int64_t best_score = -1;
    for (int enemy = 0; enemy < owners; ++enemy) {
        if (enemy == owner || !(read<std::uint32_t>(leader(enemy)) & 1) ||
            read<int>(leader(owner), 0x74 + enemy * 4) != 0) continue;
        const List cities(image + 0x809960 + enemy * 0x1c);
        const auto city_limit = std::min({cities.count, 512, read<int>(leader(enemy), 0x408)});
        for (int city_slot = 0; city_slot < city_limit; ++city_slot) {
            const auto city = cities.at(city_slot);
            if (!city || read<std::int8_t>(city, 0x5e) != enemy || read<std::int8_t>(city, 0x5f) != enemy) continue;
            const auto flags = read<std::uint16_t>(city, 4);
            const Position point{read<int>(city, 0x0c), read<int>(city, 0x10)};
            if (!(flags & 1) || map.region(point) != region) continue;
            const Target center{enemy, read<std::int16_t>(city, 8)};
            if (center.slot < first_building || center.slot >= object_end ||
                !active_object(objects, center) || has_army_target(army, allies, center)) continue;
            const auto value = city_value(objects, center, first_building, object_end, flags);
            if (!value) continue;
            const auto score = static_cast<std::int64_t>(value) * 1000 / (1 + defenders(objects, enemy, point, first_building));
            if (score > best_score) {
                best = center;
                best_score = score;
            }
        }
    }
    return best;
}

inline Target choose(std::uintptr_t army, Target stock) noexcept {
    const auto owner = read<std::int16_t>(army, 0x94);
    if (owner < 0 || owner >= owners || !active_ai(owner) || !active_land_army(army, owner)) return stock;
    const bool reserve_flanks = flanking.cooldown_frames || (settings.flags & RONMODBASE_ARMY_TARGETING_RESERVE_FLANKS);
    const int flank = reserve_flanks ? flank_slot(army, owner) : -1;
    if (flank >= 0 ? !flanking.cooldown_frames : !settings.radius_tiles) return stock;
    const auto world = read<std::uintptr_t>(image + 0x8061d0);
    const auto objects = read<std::uintptr_t>(image + 0x80618c);
    const int first_building = read<int>(image + 0x8ab300);
    const int object_end = read<int>(image + 0x8ab304);
    if (!world || !objects || first_building <= 0 || object_end <= first_building || object_end > 32768) return stock;
    const Map map{read<std::uintptr_t>(world, 0x134), read<int>(world), read<int>(world, 4)};
    if (map.width <= 0 || map.height <= 0 || map.width > 4096 || map.height > 4096) return stock;
    const List groups(image + 0xa85f10);
    Position center{};
    if (!army_position(army, owner, objects, groups, first_building, center)) return stock;
    const int region = map.region(center);
    if (region < 0) return stock;
    if (flank >= 0) return choose_flank(army, owner, flank, stock, map, region, objects, first_building, object_end);

    struct Vote {
        Target target;
        std::int64_t weight;
    };
    std::array<Vote, 64> votes{};
    std::size_t count = 0;
    bool neighbor_voted = false;
    for (int ally = 0; ally < owners; ++ally) {
        if (!active_ai(ally) || (ally != owner && read<int>(leader(owner), 0x74 + ally * 4) != 2)) continue;
        const auto list = armies(ally);
        for (int slot = 0; slot < std::min(list.count, army_slots); ++slot) {
            const auto neighbor = list.at(slot);
            if (!active_land_army(neighbor, ally)) continue;
            const Target target = neighbor == army ? stock : Target{read<int>(neighbor, 0x34), read<int>(neighbor, 0x30)};
            if (target.owner < 0 || target.owner >= owners || target.owner == owner ||
                target.slot < 0 || read<int>(leader(owner), 0x74 + target.owner * 4) != 0) continue;
            if (neighbor != army) {
                Position other{};
                if (!army_position(neighbor, ally, objects, groups, first_building, other) ||
                    !within_radius(center, other, settings.radius_tiles) || map.region(other) != region) continue;
                neighbor_voted = true;
            }
            const auto end = votes.begin() + count;
            const auto vote = std::find_if(votes.begin(), end, [&](const Vote& v) { return v.target == target; });
            const int weight = read<int>(neighbor, 0x10);
            if (vote != end) vote->weight += weight;
            else if (count < votes.size()) votes[count++] = {target, weight};
        }
    }
    if (!neighbor_voted || !count) return stock;
    const auto best = std::max_element(votes.begin(), votes.begin() + count,
        [](const Vote& a, const Vote& b) { return a.weight < b.weight; })->target;
    if (best == stock || best.slot < first_building || best.slot >= object_end) return stock;
    const auto building = active_object(objects, best);
    return building && map.region(position(building)) == region ? best : stock;
}

inline void coordinate(safetyhook::Context& context) noexcept {
    if (!image) return;
    const auto caller = read<std::uintptr_t>(context.ebp, 4) - image;
    if (caller != march_return_rva && caller != transport_return_rva) return;
    auto& slot = *reinterpret_cast<int*>(context.ebp - 0x28);
    auto& owner = *reinterpret_cast<int*>(context.ebp - 0x34);
    // The failed first pass can still find a stock candidate in the second.
    if (slot < 0 && read<int>(context.ebp, -0x58) == 0) return;
    const auto army = read<std::uintptr_t>(context.ebp, -4);
    if (!army || context.eax != army) return;
    const auto target = choose(army, {owner, slot});
    slot = target.slot;
    owner = target.owner;
}

inline std::array<HookRequest, 4> plans() {
    constexpr auto feature = "army_target_coordination";
    return {{
        {"find target while marching", march_return_rva - 5, {0xe8, 0x78, 0x29, 0, 0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"find target while transporting", transport_return_rva - 5, {0xe8, 0x71, 0x20, 0, 0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"coordinate AI armies before the native target commit", choice_rva, {0x8b, 0x55, 0xd8, 0x85, 0xd2},
         HookKind::mid_hook, reinterpret_cast<void*>(coordinate), nullptr, feature, "ronmodbase"},
        {"take native target acceptance branch", choice_rva + 5, {0x79, 0x27},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}

}
