#include "game/ee2024/selection_overflow.hpp"

#include <algorithm>
#include <array>
#include <bitset>
#include <cstring>
#include <initializer_list>

namespace rf::selection_overflow {
namespace {
constexpr std::uintptr_t world_rva = 0x8061d0;
constexpr std::uintptr_t console_rva = 0x806210;
constexpr std::uintptr_t objects_rva = 0x80ab74;
constexpr std::uintptr_t units_rva = 0x80aeb0;
constexpr std::uintptr_t primary_groups_rva = 0xa8d434;
constexpr std::uintptr_t entering_or_exiting_rva = 0x20a6f0;
constexpr std::size_t per_leader_stride = 0x1c;
constexpr std::size_t selection_stride = 0x9f0;
constexpr int leader_count = 8;
constexpr int index_count = 32768;
constexpr int stock_capacity = 128;
constexpr unsigned stock_list_offset = 0x8cc;
constexpr unsigned stock_count_offset = 0x0c;
constexpr unsigned stock_class_offset = 0x49;
constexpr unsigned stock_owner_offset = 0x4a;
constexpr unsigned object_flags_offset = 0x08;
constexpr unsigned object_owner_offset = 0x09;
constexpr unsigned object_index_offset = 0x0a;
constexpr unsigned object_uid_offset = 0x30;
constexpr unsigned parent_unit_offset = 0x8e;
constexpr unsigned linked_unit_offset = 0x90;
using Predicate = int (__thiscall *)(void*);

std::uintptr_t image{}, world{};
std::uint64_t epoch{};
unsigned limit{};
std::array<std::array<std::uint64_t, index_count>, leader_count> generations{};

struct SelectionScope {
    std::uintptr_t group{}, console{}, storage{};
    int owner{-1}, player{-1};
    bool operator==(const SelectionScope&) const = default;
};

SelectionScope bound{};
std::array<Member, maximum_supported_extra> entries{};
std::array<std::uint16_t, index_count> entry_slots{};
std::size_t used{}, stored{};

template <class T = std::uintptr_t>
T read(std::uintptr_t address, std::size_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof value);
    return value;
}

bool valid_id(int owner, int index) noexcept {
    return owner >= 0 && owner < leader_count && index >= 0 && index < index_count;
}

bool pointer_entry(std::uintptr_t value) noexcept { return value >= 0x10000; }

std::uintptr_t array_slot(std::uintptr_t descriptor, int index, std::size_t stride) noexcept {
    const auto count = read<int>(descriptor, 4);
    const auto capacity = read<int>(descriptor, 8);
    const auto data = read(descriptor, 0x10);
    if (index < 0 || count <= index || capacity < count || !pointer_entry(data)) return 0;
    return data + static_cast<std::size_t>(index) * stride;
}

std::uintptr_t object_at(int owner, int index, bool require_alive) noexcept {
    if (!valid_id(owner, index)) return 0;
    const auto slot = array_slot(image + objects_rva + owner * per_leader_stride, index, sizeof(std::uintptr_t));
    const auto object = slot ? read(slot) : 0;
    if (!pointer_entry(object) || read<std::uint8_t>(object, object_owner_offset) != owner ||
        read<std::int16_t>(object, object_index_offset) != index ||
        (require_alive && !(read<std::uint8_t>(object, object_flags_offset) & 1))) return 0;
    return object;
}

std::uintptr_t unit_at(int owner, int index) noexcept {
    const auto slot = array_slot(image + units_rva + owner * per_leader_stride, index, sizeof(std::uintptr_t));
    const auto unit = slot ? read(slot) : 0;
    return pointer_entry(unit) ? unit : 0;
}

bool predicate(std::uintptr_t object, unsigned slot) noexcept {
    const auto table = read(object);
    const auto callback = pointer_entry(table) ? read<Predicate>(table, slot) : nullptr;
    return callback && callback(reinterpret_cast<void*>(object)) != 0;
}

bool stock_contains(std::uintptr_t group, int index) noexcept {
    const auto count = read<int>(group, stock_count_offset);
    if (count < 0 || count > stock_capacity) return false;
    for (int position = 0; position < count; ++position) {
        if (read<std::int16_t>(group, stock_list_offset + position * sizeof(std::int16_t)) == index) return true;
    }
    return false;
}

void erase(int index) noexcept {
    if (index < 0 || index >= index_count) return;
    const auto position = entry_slots[index];
    if (position == 0) return;
    entry_slots[index] = 0;
    entries[position - 1].object = 0;
    --stored;
}

void clear_selection() noexcept {
    for (std::size_t i = 0; i < used; ++i) {
        if (entries[i].object) entry_slots[entries[i].index] = 0;
    }
    used = stored = 0;
    bound = {};
}

Member identity_of(int owner, int index, std::uintptr_t object) noexcept {
    return {index, owner, read<std::uint16_t>(object, object_uid_offset), object, generations[owner][index], epoch};
}

bool same_object(const Member& member, bool require_alive) noexcept {
    if (!member.object || !valid_id(member.owner, member.index) || member.world_generation != epoch ||
        member.generation != generations[member.owner][member.index]) return false;
    const auto current = object_at(member.owner, member.index, require_alive);
    return current == member.object && read<std::uint16_t>(current, object_uid_offset) == member.uid;
}

SelectionScope current_scope() noexcept {
    if (!world_generation()) return {};
    const auto console = read(image + console_rva);
    if (!pointer_entry(console)) return {};
    const auto player = read<int>(console, 0x2a0);
    const auto owner = read<int>(console, 0x298);
    if (player < 0 || player >= leader_count || owner < 0 || owner >= leader_count) return {};
    const auto array = image + primary_groups_rva;
    const auto group = array_slot(array, player, selection_stride);
    if (!group || read<std::uint8_t>(group, stock_owner_offset) != owner) return {};
    const auto storage = read(array, 0x10);
    return {group, console, storage, owner, player};
}

SelectionScope selection_scope() noexcept {
    const auto scope = current_scope();
    if (bound.group && bound != scope) clear_selection();
    return scope;
}

void compact() noexcept {
    std::size_t write = 0;
    for (std::size_t i = 0; i < used; ++i) {
        const auto candidate = entries[i];
        if (!candidate.object) continue;
        if (!same_object(candidate, true) || stock_contains(bound.group, candidate.index)) {
            entry_slots[candidate.index] = 0;
            continue;
        }
        entries[write] = candidate;
        entry_slots[candidate.index] = static_cast<std::uint16_t>(++write);
    }
    used = stored = write;
}

bool store(const SelectionScope& scope, int index, std::uintptr_t object) noexcept {
    if (stock_contains(scope.group, index)) return true;
    const auto position = entry_slots[index];
    if (position) {
        if (same_object(entries[position - 1], true)) return true;
        erase(index);
    }
    if (used == limit) compact();
    if (used == limit) return false;
    entries[used] = identity_of(scope.owner, index, object);
    entry_slots[index] = static_cast<std::uint16_t>(++used);
    ++stored;
    return true;
}

struct Candidate {
    int index{-1};
    std::uintptr_t object{}, unit{};
};

Candidate candidate_at(int owner, int index, bool check_captain, bool require_alive) noexcept {
    std::bitset<index_count> visited;
    while (valid_id(owner, index) && !visited[index]) {
        visited[index] = true;
        const auto object = object_at(owner, index, require_alive);
        if (!object) return {};
        const bool unit_object = predicate(object, 8) || predicate(object, 0x18);
        const auto unit = unit_object ? unit_at(owner, index) : 0;
        if (unit_object && !unit) return {};
        if (!unit || !check_captain || !predicate(object, 0x18) || predicate(unit, 0xe8)) return {index, object, unit};
        index = read<std::int16_t>(unit, parent_unit_offset);
    }
    return {};
}

void before_add(safetyhook::Context& context) noexcept {
    const auto group = context.ecx;
    const auto scope = selection_scope();
    if (!limit || !group || scope.group != group || read<int>(group, stock_count_offset) != stock_capacity) return;
    const auto owner = read<int>(context.esp, 8);
    if (owner != scope.owner) return;
    auto index = read<int>(context.esp, 4);
    auto flag = read<int>(context.esp, 12);
    std::bitset<index_count> visited;
    const bool building_group = read<std::uint8_t>(group, stock_class_offset) != 0;
    bound = scope;
    while (true) {
        const auto candidate = candidate_at(owner, index, flag == 0, true);
        if (!candidate.object || visited[candidate.index] || predicate(candidate.object, 0x0c) != building_group) return;
        visited[candidate.index] = true;
        if (candidate.unit && predicate(candidate.object, 8) &&
            reinterpret_cast<Predicate>(image + entering_or_exiting_rva)(reinterpret_cast<void*>(candidate.unit))) return;
        if (!store(scope, candidate.index, candidate.object) || !candidate.unit) return;
        // Vanilla includes the linked object only for its active-unit branch.
        if (!predicate(candidate.object, 8)) return;
        index = read<std::int16_t>(candidate.unit, linked_unit_offset);
        flag = 1;
    }
}

void before_clear(safetyhook::Context& context) noexcept {
    if (bound.group && context.ecx == bound.group) clear_selection();
}

void before_kill(safetyhook::Context& context) noexcept {
    if (!stored || selection_scope().group != context.ecx) return;
    const auto owner = read<int>(context.esp, 8);
    if (owner != bound.owner) return;
    auto index = read<int>(context.esp, 4);
    auto flag = read<int>(context.esp, 12);
    std::bitset<index_count> visited;
    while (true) {
        const auto candidate = candidate_at(owner, index, flag == 0, false);
        if (!candidate.object || visited[candidate.index]) return;
        visited[candidate.index] = true;
        erase(candidate.index);
        if (!candidate.unit || !predicate(candidate.object, 0x18)) return;
        index = read<std::int16_t>(candidate.unit, linked_unit_offset);
        flag = 1;
    }
}

void before_copy(safetyhook::Context& context) noexcept {
    if (bound.group && context.ecx == bound.group && context.ecx != context.edx) clear_selection();
}

void before_world_reset(safetyhook::Context&) noexcept { reset(); }

void before_object_init(safetyhook::Context& context) noexcept {
    const auto owner = read<int>(context.esp, 4);
    const auto index = read<int>(context.esp, 12);
    if (!valid_id(owner, index)) return;
    ++generations[owner][index];
    if (bound.owner == owner) erase(index);
}

std::vector<std::uint8_t> relocated_guard(std::initializer_list<std::uint8_t> before,
                                         std::uintptr_t operand, std::initializer_list<std::uint8_t> after = {}) {
    const auto pointer = static_cast<std::uint32_t>(operand);
    std::vector<std::uint8_t> result(before);
    const auto offset = result.size();
    result.resize(offset + sizeof pointer);
    std::memcpy(result.data() + offset, &pointer, sizeof pointer);
    result.insert(result.end(), after);
    return result;
}
}

void reset() noexcept {
    clear_selection();
    world = 0;
    ++epoch;
}

std::uint64_t world_generation() noexcept {
    if (!image) return 0;
    const auto current = read(image + world_rva);
    if (current != world) {
        reset();
        world = current;
    }
    return current ? epoch : 0;
}

bool contains(std::uintptr_t group, int index, int owner, int require_alive) noexcept {
    if (!stored || !valid_id(owner, index)) return false;
    const auto scope = selection_scope();
    if (scope.group != group || bound != scope || owner != bound.owner) return false;
    const auto position = entry_slots[index];
    return position && same_object(entries[position - 1], require_alive != 0) && !stock_contains(group, index);
}

std::size_t snapshot(std::uintptr_t group, std::span<Member> output) noexcept {
    if (!stored || output.empty()) return 0;
    const auto scope = selection_scope();
    if (scope.group != group || bound != scope) return 0;
    compact();
    const auto copied = std::min(stored, output.size());
    std::copy_n(entries.begin(), copied, output.begin());
    return copied;
}

std::optional<Member> capture_identity(int owner, int index) noexcept {
    if (!world_generation()) return std::nullopt;
    const auto object = object_at(owner, index, true);
    if (!object) return std::nullopt;
    return identity_of(owner, index, object);
}

bool is_live(const Member& member) noexcept {
    return world_generation() && same_object(member, true);
}

std::vector<HookRequest> plans(std::uintptr_t base, unsigned maximum_extra) {
    image = base;
    limit = std::min(maximum_extra, maximum_supported_extra);
    reset();
    if (!base || !limit) return {};
    return {
        {"selection_overflow_add", 0x316c10, {0x55,0x8b,0xec,0x6a,0xff}, HookKind::mid_hook,
         reinterpret_cast<void*>(before_add), nullptr, feature, "ronmodbase"},
        {"selection_overflow_clear", 0x317270, {0x55,0x8b,0xec,0x83,0xe4,0xf8}, HookKind::mid_hook,
         reinterpret_cast<void*>(before_clear), nullptr, feature, "ronmodbase"},
        {"selection_overflow_kill", 0x316a50, relocated_guard({0x55,0x8b,0xec,0x51,0xa1}, base + 0x806204),
         HookKind::mid_hook, reinterpret_cast<void*>(before_kill), nullptr, feature, "ronmodbase"},
        {"selection_overflow_copy", 0x316220, relocated_guard({0xa1}, base + 0x80620c), HookKind::mid_hook,
         reinterpret_cast<void*>(before_copy), nullptr, feature, "ronmodbase"},
        {"selection_overflow_groups_reset", 0x317300, relocated_guard({0x53,0x83,0xcb,0xff,0xc7,0x05},
          base + primary_groups_rva + 4, {0,0,0,0}), HookKind::mid_hook,
         reinterpret_cast<void*>(before_world_reset), nullptr, feature, "ronmodbase"},
        {"selection_overflow_objects_close", 0x25e710, {0x55,0x8b,0xec,0x6a,0xff}, HookKind::mid_hook,
         reinterpret_cast<void*>(before_world_reset), nullptr, feature, "ronmodbase"},
        {"selection_overflow_object_init", 0x247750, {0x55,0x8b,0xec,0x53,0x8b,0x5d,0x08}, HookKind::mid_hook,
         reinterpret_cast<void*>(before_object_init), nullptr, feature, "ronmodbase"},
    };
}
}
