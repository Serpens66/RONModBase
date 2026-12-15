#include "selection_spell_receive.hpp"
#include "game/ee2024/command_outbox.hpp"

#include <algorithm>
#include <cstring>

namespace rf::selection_spell_receive {
namespace {

using selection_spell_command::ObjectIdentity;

constexpr std::uintptr_t game_rva = 0x8061ec;
constexpr std::uintptr_t objects_rva = 0x80618c;
constexpr std::uintptr_t units_rva = 0x80aeb0;
constexpr std::uintptr_t options_rva = 0x8061b4;
constexpr std::uintptr_t ignore_orders_rva = 0x8c02f8;
constexpr std::uintptr_t ignored_objects_rva = 0xad6570;
constexpr std::uintptr_t clear_group_rva = 0x313e80;
constexpr std::uintptr_t construct_group_rva = 0x3140c0;
constexpr std::uintptr_t kill_in_group_rva = 0x314110;
constexpr std::uintptr_t cast_from_group_rva = 0x2fe1a0;

constexpr int seats = 8;
constexpr std::size_t owner_stride = 0x1c;
constexpr std::size_t group_count = 0x0c;
constexpr std::size_t group_owner = 0x4a;
constexpr std::size_t group_first_slot = 0x8cc;
constexpr std::size_t unit_seat = 0xb6;

template <class T>
T read(std::uintptr_t address) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

template <class T>
void write(std::uintptr_t address, T value) noexcept {
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
}

std::uintptr_t pointer_at(std::uintptr_t descriptor, int index) noexcept {
    const auto count = read<int>(descriptor + 4);
    const auto data = read<std::uintptr_t>(descriptor + 0x10);
    if (index < 0 || index >= count || count > read<int>(descriptor + 8) || data < 0x10000)
        return 0;
    return read<std::uintptr_t>(data + static_cast<std::size_t>(index) * sizeof(std::uintptr_t));
}

std::uintptr_t resolve(std::uintptr_t objects, const ObjectIdentity& id,
                       const object_lifetimes::State& lifetimes) noexcept {
    const auto object = pointer_at(objects + 4 + owner_stride * id.owner, id.index);
    if (object < 0x10000 || (read<std::uint8_t>(object + 8) & 1) == 0 ||
        read<std::uint8_t>(object + 9) != id.owner || read<std::int16_t>(object + 0x0a) != id.index ||
        read<std::uint16_t>(object + 0x30) != id.uid || lifetimes.generation(id.owner, id.index, id.uid) != id.generation)
        return 0;
    return object;
}

bool is_unit(std::uintptr_t object) noexcept {
    const auto vtable = read<std::uintptr_t>(object);
    using Query = int (__thiscall *)(std::uintptr_t);
    const auto query = vtable >= 0x10000 ? read<Query>(vtable + 0x18) : nullptr;
    return query && query(object) != 0;
}

std::uintptr_t admitted_objects(std::uintptr_t base, const host_commands::Context& context, int owner) noexcept {
    if (!base || context.seat < 0 || context.seat >= seats || owner < 0 || owner >= seats)
        return 0;
    const auto game = read<std::uintptr_t>(base + game_rva);
    const auto objects = read<std::uintptr_t>(base + objects_rva);
    if (game < 0x10000 || objects < 0x10000)
        return 0;
    const auto player = game + 0x44 + 0x8c * context.seat;
    const auto flags = read<std::uint16_t>(player + 0x30);
    return (flags & 1) != 0 && (flags & 0x1d0) == 0 && read<std::uint8_t>(player + 0x33) == owner ? objects : 0;
}

std::uintptr_t resolve_caster(std::uintptr_t base, std::uintptr_t objects, const ObjectIdentity& id,
                              const object_lifetimes::State& lifetimes) noexcept {
    const auto caster = resolve(objects, id, lifetimes);
    return caster && id.index < read<int>(objects + 0x15c + sizeof(int) * id.owner) &&
        caster == pointer_at(base + units_rva + owner_stride * id.owner, id.index) && is_unit(caster) ? caster : 0;
}

bool scenario_allows(std::uintptr_t base, std::uintptr_t group, std::uintptr_t owner_objects, int owner) noexcept {
    if (!read<int>(base + ignore_orders_rva))
        return true;

    const auto list = base + ignored_objects_rva + owner_stride * owner;
    const auto count = read<int>(list + 4);
    const auto data = read<std::uintptr_t>(list + 0x10);
    if (count < 0 || count > read<int>(list + 8) || (count && data < 0x10000))
        return false;

    const auto table = read<std::uintptr_t>(group);
    using Kill = void (__thiscall *)(std::uintptr_t, int, int, int, int);
    const auto kill = reinterpret_cast<Kill>(base + kill_in_group_rva);
    if (table < 0x10000 || read<Kill>(table + 0x10) != kill)
        return false;
    for (int i = 0; i < count; ++i) {
        const auto index = read<int>(data + sizeof(int) * i);
        if (index < 0)
            continue;
        if (pointer_at(owner_objects, index) < 0x10000)
            return false;
        // Native Kill follows captain and follower links before checking membership.
        kill(group, index, owner, 0, 0);
        if (read<int>(group + group_count) == 0)
            return false;
    }
    return true;
}

}

std::optional<ObjectIdentity> identify(std::uintptr_t base, int owner, int slot) noexcept {
    if (!base || owner < 0 || owner >= 10 || slot < 0 || slot > 0x7fff) return {};
    const auto objects = read<std::uintptr_t>(base + objects_rva);
    if (objects < 0x10000) return {};
    const auto& lifetimes = object_lifetimes::live_state();
    const auto object = pointer_at(objects + 4 + owner_stride * owner, slot);
    if (object < 0x10000) return {};
    const auto uid = read<std::uint16_t>(object + 0x30);
    const auto generation = lifetimes.generation(owner, slot, uid);
    const ObjectIdentity id{static_cast<std::uint16_t>(slot), static_cast<std::uint8_t>(owner), uid, generation};
    return generation && resolve(objects, id, lifetimes) ? std::optional{id} : std::nullopt;
}

std::uintptr_t initialize_group(std::uintptr_t base, SingleGroup& scratch, int owner,
                                std::span<const ObjectIdentity> casters) noexcept {
    const auto group = reinterpret_cast<std::uintptr_t>(scratch.data());
    using Construct = std::uintptr_t (__thiscall *)(std::uintptr_t, int);
    reinterpret_cast<Construct>(base + construct_group_rva)(group, 1);
    write(group + group_count, static_cast<int>(casters.size()));
    write(group + group_owner, static_cast<std::uint8_t>(owner));
    for (std::size_t index = 0; index < casters.size(); ++index)
        write(group + group_first_slot + index * sizeof(std::int16_t), static_cast<std::int16_t>(casters[index].index));
    return group;
}

std::uintptr_t initialize_group(std::uintptr_t base, SingleGroup& scratch, const ObjectIdentity& caster) noexcept {
    return initialize_group(base, scratch, caster.owner, std::span(&caster, 1));
}

std::array<HookRequest, 4> guards() {
    return {{{"named caster group construction", construct_group_rva, {0x55, 0x8b, 0xec, 0x83, 0x7d, 0x08, 0x00, 0x74, 0x0a},
              HookKind::guard, nullptr, nullptr, "host_commands", "ronmodbase"},
             {"named caster group clear", clear_group_rva, {0x55, 0x8b, 0xec, 0x8b, 0x45, 0x08, 0x85, 0xc0, 0x78, 0x03},
              HookKind::guard, nullptr, nullptr, "host_commands", "ronmodbase"},
             {"named caster scenario filter", kill_in_group_rva, {0x55, 0x8b, 0xec, 0x8b, 0x45, 0x0c, 0x53, 0x56, 0x57},
              HookKind::guard, nullptr, nullptr, "host_commands", "ronmodbase"},
             {"named caster spell action", cast_from_group_rva, {0x55, 0x8b, 0xec, 0x6a, 0xff},
              HookKind::guard, nullptr, nullptr, "host_commands", "ronmodbase"}}};
}

bool receive(std::uintptr_t base, const host_commands::Context& context,
             std::span<const std::uint8_t> body, AdmitSpell admits, const object_lifetimes::State& lifetimes) noexcept {
    const auto cast = selection_spell_command::decode(body);
    if (!cast)
        return false;
    const auto owner = cast->caster.owner;
    const auto objects = admitted_objects(base, context, owner);
    if (!objects || !admits || !admits(base, *cast))
        return true;

    const auto caster = resolve_caster(base, objects, cast->caster, lifetimes);
    if (!caster || (cast->target && !resolve(objects, *cast->target, lifetimes)))
        return true;

    // Group::add would expand the linked formation. Populate only the validated slot.
    alignas(4) SingleGroup scratch{};
    const auto group = initialize_group(base, scratch, cast->caster);
    if (!scenario_allows(base, group, objects + 4 + owner_stride * owner, owner))
        return true;

    write(caster + unit_seat, static_cast<std::uint8_t>(context.seat));
    const int target = cast->target ? cast->target->index : -1;
    const int target_owner = cast->target ? cast->target->owner : -1;
    using Action = void (__thiscall *)(std::uintptr_t, int, int, int, std::int32_t, std::int32_t);
    reinterpret_cast<Action>(base + cast_from_group_rva)(group, cast->spell, target, target_owner, cast->x, cast->y);
    return true;
}

void apply_group(std::uintptr_t base, const host_commands::Context& context, const selection_group_spell::Complete& cast,
                 ScoreCaster score, const object_lifetimes::State& lifetimes) noexcept {
    const auto owner = cast.cast.owner;
    const auto objects = admitted_objects(base, context, owner);
    if (!objects || !score || cast.casters.empty() || (cast.cast.target && !resolve(objects, *cast.cast.target, lifetimes)))
        return;
    const auto options = read<std::uintptr_t>(base + options_rva);
    if (options < 0x10000) return;
    const bool single = (read<unsigned>(options + owner * 0x20 + 0x1c) & 1) == 0;
    const auto owner_objects = objects + 4 + owner_stride * owner;
    alignas(4) SingleGroup scratch{};
    auto casters = cast.casters;
    std::optional<ObjectIdentity> chosen;

    if (single) {
        int best{};
        for (const auto& id : casters) {
            if (id.owner != owner) continue;
            const auto unit = resolve_caster(base, objects, id, lifetimes);
            if (!unit) continue;
            if (read<int>(base + ignore_orders_rva) &&
                !scenario_allows(base, initialize_group(base, scratch, id), owner_objects, owner)) continue;
            const auto mana = score(unit, id, cast.cast.spell);
            if (mana <= best) continue;
            best = mana;
            chosen = id;
        }
        // Vanilla leaves the preferred slot unset when no candidate has positive mana.
        if (chosen) casters = std::span(&*chosen, 1);
    }

    using Action = void (__thiscall *)(std::uintptr_t, int, int, int, std::int32_t, std::int32_t);
    const auto action = reinterpret_cast<Action>(base + cast_from_group_rva);
    const int target_index = cast.cast.target ? cast.cast.target->index : -1;
    const int target_owner = cast.cast.target ? cast.cast.target->owner : -1;
    constexpr auto capacity = command_outbox::group_capacity;
    std::array<ObjectIdentity, capacity> members;
    for (std::size_t offset = 0; offset < casters.size(); offset += capacity) {
        if (cast.cast.target && !resolve(objects, *cast.cast.target, lifetimes)) return;
        std::size_t count{};
        for (const auto& id : casters.subspan(offset, std::min(capacity, casters.size() - offset))) {
            if (id.owner == owner && resolve_caster(base, objects, id, lifetimes)) members[count++] = id;
        }
        if (!count) continue;
        const auto group = initialize_group(base, scratch, owner, std::span(members).first(count));
        if (!scenario_allows(base, group, owner_objects, owner)) continue;
        const auto size = read<int>(group + group_count);
        if (size <= 0 || size > static_cast<int>(count)) continue;
        for (int index = 0; index < size; ++index) {
            const auto slot = read<std::int16_t>(group + group_first_slot + sizeof(std::int16_t) * index);
            const auto unit = pointer_at(base + units_rva + owner_stride * owner, slot);
            if (unit >= 0x10000) write(unit + unit_seat, static_cast<std::uint8_t>(context.seat));
        }
        action(group, cast.cast.spell, target_index, target_owner, cast.cast.x, cast.cast.y);
    }
}

}
