#include "game/ee2024/minimap_selection_candidates.hpp"
#include "game/ee2024/selection_unit_kind.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>

namespace rf::minimap_selection {
namespace {
constexpr std::uintptr_t world_rva = 0x8061d0;
constexpr std::uintptr_t leaders_rva = 0x8061e0;
constexpr std::uintptr_t game_rva = 0x8061e8;
constexpr std::uintptr_t options_rva = 0x806204;
constexpr std::uintptr_t scene_rva = 0x80620c;
constexpr std::uintptr_t console_rva = 0x806210;
constexpr std::uintptr_t current_map_rva = 0xa399ac;
constexpr std::uintptr_t mouse_selection_disabled_rva = 0x8b7dfb;
constexpr std::uintptr_t object_arrays_rva = 0x80ab74;
constexpr std::uintptr_t unit_arrays_rva = 0x80aeb0;
constexpr std::uintptr_t category_end_array_rva = 0x80ad58;
constexpr std::uintptr_t category_begin_rva = 0x8ab2fc;
constexpr std::uintptr_t select_list_rva = 0xa8d434;
constexpr std::uintptr_t clear_group_rva = 0x317270;
constexpr std::uintptr_t member_rva = 0x30f8f0;
constexpr std::uintptr_t selection_sound_rva = 0x3162c0;
constexpr std::size_t per_leader_stride = 0x1c;
constexpr std::size_t select_group_size = 0x9f0;
constexpr std::size_t group_count_offset = 0x0c;
constexpr std::uint32_t encoded_coord_mask = 0x63637;
constexpr int leader_count = 8;
constexpr int native_group_capacity = 128;

using ObjectPredicate = int (__thiscall *)(void*);
using ClearGroup = void (__thiscall *)(void*, int);
using GroupMember = int (__thiscall *)(void*, int, int, int);
using AddGroupMember = void (__thiscall *)(void*, int, int, int);
using PlaySelectionSound = void (__thiscall *)(void*);

template <class T = std::uintptr_t>
T read(std::uintptr_t address, std::size_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof value);
    return value;
}

struct Array {
    int count, capacity;
    std::uintptr_t data;

    bool valid() const noexcept { return count >= 0 && capacity >= count && (count == 0 || data != 0); }
};

Array read_array(std::uintptr_t descriptor) noexcept {
    return {read<int>(descriptor, 4), read<int>(descriptor, 8), read(descriptor, 0x10)};
}

std::uintptr_t entry(std::uintptr_t table, int index) noexcept {
    return read(table, static_cast<std::size_t>(index) * sizeof(std::uintptr_t));
}

// Recycled table slots can contain small integer free-list links.
bool is_pointer_entry(std::uintptr_t address) noexcept { return address >= 0x10000; }

struct Box {
    Point first, last;

    bool is_click() const noexcept {
        return static_cast<long long>(last.x) - first.x < 3 && static_cast<long long>(last.y) - first.y < 3;
    }

    bool contains(double x, double y) const noexcept {
        return x >= first.x && x <= last.x && y >= first.y && y <= last.y;
    }
};

struct Projection {
    std::array<float, 16> matrix;
    int width, height;

    bool valid() const noexcept {
        if (width <= 0 || height <= 0 ||
            !std::all_of(matrix.begin(), matrix.end(), [](float value) { return std::isfinite(value); })) return false;
        const auto& m = matrix;
        const auto determinant = static_cast<double>(m[0]) * (m[5] * static_cast<double>(m[15]) - m[7] * static_cast<double>(m[13])) -
            static_cast<double>(m[4]) * (m[1] * static_cast<double>(m[15]) - m[3] * static_cast<double>(m[13])) +
            static_cast<double>(m[12]) * (m[1] * static_cast<double>(m[7]) - m[3] * static_cast<double>(m[5]));
        return determinant != 0;
    }

    bool contains(std::uintptr_t object, const Box& box) const noexcept {
        const auto x = static_cast<double>(static_cast<std::int32_t>(read<std::uint32_t>(object, 0x10) ^ encoded_coord_mask));
        const auto y = static_cast<double>(static_cast<std::int32_t>(read<std::uint32_t>(object, 0x14) ^ encoded_coord_mask));
        const auto& m = matrix;
        const auto w = m[3] * x + m[7] * y + m[15];
        if (w == 0) return false;
        const auto px = (m[0] * x + m[4] * y + m[12]) / w;
        const auto py = (m[1] * x + m[5] * y + m[13]) / w;
        return box.contains((px + 1) * width * 0.5, (1 - py) * height * 0.5);
    }
};

bool eligible(std::uintptr_t object, const Projection& projection, const Box& box) noexcept {
    if (!is_pointer_entry(object) || !(read<std::uint8_t>(object, 8) & 1) || !projection.contains(object, box)) return false;
    const auto table = read(object);
    if (!table) return false;
    const auto on_map = read<ObjectPredicate>(table, 0xbc);
    const auto is_wall = read<ObjectPredicate>(table, 0x1c);
    auto* const instance = reinterpret_cast<void*>(object);
    return on_map && is_wall && on_map(instance) && !is_wall(instance);
}

bool is_military(std::uintptr_t type) noexcept {
    return selection_unit_kind::is_military(read<int>(type, 4), read<int>(type, 0x14));
}

struct SelectionContext {
    std::uintptr_t console, group, objects, units;
    int who, play, begin, end;
};

bool read_selection_context(std::uintptr_t base, std::uintptr_t map, SelectionContext& selection) noexcept {
    if (!base || !map || map != read(base + current_map_rva) || read<std::uint8_t>(base + mouse_selection_disabled_rva)) return false;
    const auto options = read(base + options_rva);
    const auto console = read(base + console_rva);
    if (!options || read<int>(options, 0x24) || !console || !read(base + scene_rva) ||
        !read(base + world_rva) || !read(base + game_rva) || !read(base + leaders_rva)) return false;

    const auto who = read<int>(console, 0x298);
    const auto play = read<int>(console, 0x2a0);
    if (who < 0 || who >= leader_count || play < 0 || play >= leader_count) return false;
    const auto groups = read_array(base + select_list_rva);
    if (!groups.valid() || play >= groups.count) return false;
    const auto group = groups.data + play * select_group_size;
    const auto count = read<int>(group, group_count_offset);
    if (count < 0 || count > native_group_capacity) return false;

    const auto ends = read(base + category_end_array_rva);
    if (!ends) return false;
    const auto begin = read<int>(base + category_begin_rva);
    const auto category_limit = read<int>(base + category_begin_rva, sizeof(int));
    const auto end = read<int>(ends, who * sizeof(int));
    if (begin < 0 || end < begin || end > category_limit || end > std::numeric_limits<std::int16_t>::max() + 1) return false;

    const auto objects = read_array(base + object_arrays_rva + who * per_leader_stride);
    const auto units = read_array(base + unit_arrays_rva + who * per_leader_stride);
    if (!objects.valid() || !units.valid() || end > objects.count || end > units.count) return false;
    selection = {console, group, objects.data, units.data, who, play, begin, end};
    return true;
}

bool context_matches(std::uintptr_t base, std::uintptr_t map, const SelectionContext& selection) noexcept {
    return read(base + current_map_rva) == map && read(base + console_rva) == selection.console &&
           read<int>(selection.console, 0x298) == selection.who && read<int>(selection.console, 0x2a0) == selection.play;
}

void add_pass(std::uintptr_t base, std::uintptr_t map, const SelectionContext& selection,
              const Projection& projection, const Box& box, bool prefer_military) {
    const auto member = reinterpret_cast<GroupMember>(base + member_rva);
    auto* const group = reinterpret_cast<void*>(selection.group);
    for (auto index = selection.begin; index < selection.end; ++index) {
        if (!context_matches(base, map, selection)) return;
        const auto object = entry(selection.objects, index);
        if (!eligible(object, projection, box)) continue;
        const auto unit = entry(selection.units, index);
        if (!is_pointer_entry(unit)) continue;
        const auto type = read(unit, 0x18);
        if (!is_pointer_entry(type) || (prefer_military && !is_military(type))) continue;
        const auto table = read(selection.group);
        if (!table) return;
        const auto add = read<AddGroupMember>(table, 0x18);
        if (add && !member(group, index, selection.who, 1)) add(group, index, selection.who, 0);
    }
}
}

void select_units(std::uintptr_t base, std::uintptr_t map, Point from, Point to) {
    const Box box{{std::min(from.x, to.x), std::min(from.y, to.y)}, {std::max(from.x, to.x), std::max(from.y, to.y)}};
    SelectionContext selection{};
    if (box.is_click() || !read_selection_context(base, map, selection)) return;

    const auto camera = map + 0x808;
    const Projection projection{read<std::array<float, 16>>(camera, 0x240), read<int>(map, 0x274), read<int>(map, 0x278)};
    if (!read<std::uint8_t>(camera, 0xb1) || !projection.valid()) return;
    const auto group_table = read(selection.group);
    if (!group_table || !read<AddGroupMember>(group_table, 0x18)) return;

    auto* const group = reinterpret_cast<void*>(selection.group);
    reinterpret_cast<ClearGroup>(base + clear_group_rva)(group, -1);
    add_pass(base, map, selection, projection, box, true);
    if (!context_matches(base, map, selection)) return;
    // Native add can reject a unit or add its captain instead. Count the resulting group.
    if (read<int>(selection.group, group_count_offset) == 0) add_pass(base, map, selection, projection, box, false);
    if (context_matches(base, map, selection) && read<int>(selection.group, group_count_offset) > 0)
        reinterpret_cast<PlaySelectionSound>(base + selection_sound_rva)(group);
}
}
