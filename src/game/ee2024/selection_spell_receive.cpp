#include "selection_spell_receive.hpp"

#include <cstring>

namespace rf::selection_spell_receive {
namespace {

using selection_spell_command::ObjectIdentity;

constexpr std::uintptr_t game_rva = 0x8061ec;
constexpr std::uintptr_t objects_rva = 0x80618c;
constexpr std::uintptr_t units_rva = 0x80aeb0;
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

std::uintptr_t initialize_group(std::uintptr_t base, SingleGroup& scratch, const ObjectIdentity& caster) noexcept {
    const auto group = reinterpret_cast<std::uintptr_t>(scratch.data());
    using Construct = std::uintptr_t (__thiscall *)(std::uintptr_t, int);
    reinterpret_cast<Construct>(base + construct_group_rva)(group, 1);
    write(group + group_count, 1);
    write(group + group_owner, caster.owner);
    write(group + group_first_slot, static_cast<std::int16_t>(caster.index));
    return group;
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
    if (!base || !admits || context.seat < 0 || context.seat >= seats)
        return true;
    const auto game = read<std::uintptr_t>(base + game_rva);
    const auto objects = read<std::uintptr_t>(base + objects_rva);
    if (game < 0x10000 || objects < 0x10000)
        return true;
    const auto player = game + 0x44 + 0x8c * context.seat;
    const auto flags = read<std::uint16_t>(player + 0x30);
    const auto owner = cast->caster.owner;
    if ((flags & 1) == 0 || (flags & 0x1d0) != 0 || read<std::uint8_t>(player + 0x33) != owner ||
        !admits(base, *cast))
        return true;

    const auto caster = resolve(objects, cast->caster, lifetimes);
    if (!caster || cast->caster.index >= read<int>(objects + 0x15c + sizeof(int) * owner) ||
        caster != pointer_at(base + units_rva + owner_stride * owner, cast->caster.index) || !is_unit(caster) ||
        (cast->target && !resolve(objects, *cast->target, lifetimes)))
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

}
