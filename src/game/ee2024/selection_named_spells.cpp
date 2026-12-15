#include "game/ee2024/selection_named_spells.hpp"

#include "game/ee2024/command_outbox.hpp"
#include "game/ee2024/local_game_message.hpp"
#include "game/ee2024/selection_call.hpp"
#include "game/ee2024/selection_spell.hpp"
#include "game/ee2024/selection_spell_receive.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <algorithm>
#include <array>
#include <bitset>
#include <cstring>
#include <utility>

namespace rf::selection_named_spells {
namespace {
using selection_spell_command::NamedCast;
using selection_spell_command::ObjectIdentity;
using selection_spell_command::kind;
using selection_spell_command::version;
using selection_spell_command::area_kind;
using selection_spell_command::area_version;

constexpr std::uintptr_t options_rva = 0x8061b4;
constexpr std::uintptr_t units_rva = 0x80aeb0;
constexpr std::uintptr_t casting_rva = 0x20a530;
constexpr std::uintptr_t castable_rva = 0x275bc0;
constexpr std::uintptr_t mana_rva = 0x209a30;
constexpr std::uintptr_t validator_rva = 0x3095e0;
constexpr std::uintptr_t activate_rva = 0x308290;
constexpr std::uintptr_t select_group_count_rva = 0x3169f0;
constexpr int paradrop_spell = 0x284;
constexpr host_commands::Schema group_schema{selection_group_spell::kind, selection_group_spell::version};

host_commands::Schema schema_for_spell(int spell) noexcept {
    return spell == paradrop_spell ? host_commands::Schema{area_kind, area_version} : host_commands::Schema{kind, version};
}
constexpr auto capacity = command_outbox::group_capacity;
constexpr std::size_t group_count = 0x0c, group_owner = 0x4a, group_list = 0x8cc;
constexpr unsigned area_target = 0x08, object_target = 0x06, single_cast_flag = 0x1000;
std::uintptr_t image{};
std::array<selection_overflow::Member, selection_overflow::maximum_supported_extra> extras;

template<class T>
T read(std::uintptr_t address) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof value);
    return value;
}

template<class T>
void store(std::uint8_t* address, T value) noexcept {
    std::memcpy(address, &value, sizeof value);
}

bool supported_spell(int spell) noexcept {
    return spell >= 0x275 && spell <= 0x283 && spell != 0x27e;
}

std::uintptr_t named_rule(std::uintptr_t base, int spell) noexcept {
    if (!supported_spell(spell) && spell != paradrop_spell) return 0;
    const auto rule = selection_spell::loaded_rule(base, spell);
    if (!rule) return 0;
    const auto flags = read<unsigned>(rule + 0x1c8);
    if (!(flags & single_cast_flag)) return 0;
    if (spell == paradrop_spell) return (flags & (area_target | object_target)) == area_target ? rule : 0;
    return (flags & area_target) == 0 ? rule : 0;
}

bool valid_point(std::uintptr_t base, bool targeted, int x, int y) noexcept {
    if (!targeted) return !x && !y;
    if (x == -1 && y == -1) return true;
    const auto world = read<std::uintptr_t>(base + 0x806188);
    if (world < 0x10000 || x < 0 || y < 0) return false;
    return x / 768 < read<int>(world) && y / 768 < read<int>(world + 4);
}

bool valid_area_point(std::uintptr_t base, int x, int y) noexcept {
    return x >= 0 && y >= 0 && valid_point(base, true, x, y);
}

bool valid_area_origin(std::uintptr_t base, std::uintptr_t unit) noexcept {
    constexpr int coordinate_mask = 0x63637;
    return unit >= 0x10000 &&
        valid_area_point(base, read<int>(unit + 0x10) ^ coordinate_mask, read<int>(unit + 0x14) ^ coordinate_mask);
}

command_outbox::LocalSession local_cast(int spell, bool group = false) noexcept {
    if (group && spell && !supported_spell(spell)) return {};
    if (!host_commands::sender_ready(group ? group_schema : schema_for_spell(spell)) ||
        !object_lifetimes::live_state().active()) return {};
    const auto local = command_outbox::local_session(image);
    if (!local.game || !object_lifetimes::on_world_thread(reinterpret_cast<const void*>(local.game))) return {};
    const auto options = read<std::uintptr_t>(image + options_rva);
    if (options < 0x10000 || bool(read<unsigned>(options + 0x20 * local.owner + 0x1c) & 1) != group) return {};
    return local;
}

command_outbox::LocalSession local_supported_cast(int spell = 0) noexcept {
    const auto single = local_cast(spell);
    return single.game ? single : local_cast(spell, true);
}

std::uintptr_t unit_record(std::uintptr_t base, int owner, int slot) noexcept {
    const auto table = base + units_rva + owner * 0x1c;
    const auto count = read<int>(table + 4);
    if (slot < 0 || slot >= count || count > read<int>(table + 8)) return 0;
    const auto data = read<std::uintptr_t>(table + 0x10);
    if (data < 0x10000) return 0;
    return read<std::uintptr_t>(data + slot * sizeof(std::uintptr_t));
}

int native_mana(std::uintptr_t rule, int owner, int spell, const selection_overflow::Member& member) noexcept {
    if (unit_record(image, owner, member.index) != member.object ||
        (spell == paradrop_spell && !valid_area_origin(image, member.object))) return 0;
    const auto vtable = read<std::uintptr_t>(member.object);
    if (vtable < 0x10000) return 0;
    using Predicate = int (__thiscall *)(std::uintptr_t);
    const auto on_map = read<Predicate>(vtable + 0xbc);
    if (!on_map || !on_map(member.object)) return 0;

    using Casting = int (__thiscall *)(std::uintptr_t, int);
    using Castable = int (__thiscall *)(std::uintptr_t, int, int, int);
    const auto is_casting = reinterpret_cast<Casting>(image + casting_rva);
    const auto is_castable = reinterpret_cast<Castable>(image + castable_rva);
    const auto mana_left = reinterpret_cast<Predicate>(image + mana_rva);
    return !is_casting(member.object, spell) && is_castable(rule, member.index, owner, 0) == 3
        ? mana_left(member.object) : 0;
}

std::optional<ObjectIdentity> best_caster(std::uintptr_t group, int owner, int spell, std::uintptr_t rule,
    std::span<const selection_overflow::Member> additional) noexcept {
    int best_mana{};
    std::optional<ObjectIdentity> best;
    const auto consider = [&](const selection_overflow::Member& candidate) {
        const auto mana = native_mana(rule, owner, spell, candidate);
        if (mana <= best_mana) return;
        const auto current = selection_spell_receive::identify(image, owner, candidate.index);
        if (!current || candidate.uid != current->uid) return;
        best_mana = mana;
        best = current;
    };
    const auto count = read<int>(group + group_count);
    if (count < 0 || count > static_cast<int>(capacity)) return {};
    for (int i = 0; i < count; ++i) {
        const auto slot = read<std::int16_t>(group + group_list + i * sizeof(std::int16_t));
        if (const auto candidate = selection_overflow::capture_identity(owner, slot)) consider(*candidate);
    }
    for (const auto& candidate : additional) consider(candidate);
    return best;
}

using Query = int (__thiscall *)(std::uintptr_t, int);

int find_caster(Query query, std::uintptr_t group, int spell, bool require_unit = false) noexcept {
    const auto stock = query(group, spell);
    if (stock >= 0 || !named_rule(image, spell)) return stock;
    const auto local = local_supported_cast(spell);
    if (!local.game) return stock;
    const auto count = selection_overflow::snapshot(group, extras);
    if (!count) return stock;

    alignas(4) std::array<std::uint8_t, group_list + capacity * sizeof(std::int16_t)> scratch{};
    scratch[group_owner] = static_cast<std::uint8_t>(local.owner);
    for (std::size_t offset = 0; offset < count; offset += capacity) {
        const auto batch = std::span(extras).subspan(offset, std::min(count - offset, capacity));
        int length{};
        for (const auto& member : batch) {
            if ((require_unit || spell == paradrop_spell) && unit_record(image, local.owner, member.index) != member.object)
                continue;
            if (spell == paradrop_spell && !valid_area_origin(image, member.object)) continue;
            store(scratch.data() + group_list + length * sizeof(std::int16_t), static_cast<std::int16_t>(member.index));
            ++length;
        }
        if (!length) continue;
        store(scratch.data() + group_count, length);
        const auto candidate = query(reinterpret_cast<std::uintptr_t>(scratch.data()), spell);
        if (candidate >= 0) return candidate;
    }
    return stock;
}

using UnitPredicate = int (__thiscall *)(std::uintptr_t);
using CastableQuery = int (__thiscall *)(std::uintptr_t, int, int, int);
using SpellPredicate = int (__thiscall *)(std::uintptr_t, int);

constexpr std::uintptr_t add_option_rva = 0x32c290;
constexpr std::uintptr_t has_spell_rva = 0x2e0bc0;
constexpr std::uintptr_t busy_rva = 0x20a370;
constexpr std::uintptr_t is_spellcaster_rva = 0x2623e0;
constexpr std::uintptr_t is_rare_collector_rva = 0x06fae0;
constexpr int spell_option = 4, spell_row = 1, option_capacity = 100;

struct SpellOption {
    std::uintptr_t rule{}, existing{};
    int column{-1};
    bool visible{}, enabled{};
};

std::optional<std::span<const int>> scenario_ignored_units(int owner) noexcept {
    if (!read<int>(image + 0x8c02f8)) return std::span<const int>{};
    const auto list = image + 0xad6570 + owner * 0x1c;
    const auto count = read<int>(list + 4);
    if (!count) return std::span<const int>{};
    const auto data = read<std::uintptr_t>(list + 0x10);
    if (count < 0 || count > read<int>(list + 8) || data < 0x10000) return {};
    return std::span(reinterpret_cast<const int*>(data), static_cast<std::size_t>(count));
}

bool visible_spell_for_unit(std::uintptr_t rule, std::uintptr_t unit, unsigned flags,
    std::uintptr_t unit_type, bool rare_profile, bool rare_scenario) noexcept {
    const auto table = read<std::uintptr_t>(rule);
    if (table < 0x10000) return false;
    const auto first = read<UnitPredicate>(table + 0x50);
    const auto second = read<UnitPredicate>(table + 0x54);
    if (!first || !second) return false;
    const bool rare_unit = (flags & 0x80000) != 0;
    if (first(rule) && (rare_unit || !(rare_profile || rare_scenario ||
        reinterpret_cast<UnitPredicate>(image + is_rare_collector_rva)(unit)))) return false;
    return !second(rule) || (rare_unit &&
        (rare_scenario || (rare_profile && read<int>(unit_type + 0x1e8))));
}

void append_spell_options(safetyhook::Context& context) {
    const auto group = context.esi;
    if (read<std::uint8_t>(group + 0x49)) return;
    const auto local = local_supported_cast();
    if (!local.game || (read<std::uint8_t>(local.game + 0x820) & 0x40) ||
        read<std::uint8_t>(group + group_owner) != local.owner) return;
    const auto count = selection_overflow::snapshot(group, extras);
    if (!count) return;

    const auto options = read<std::uintptr_t>(image + 0x806204);
    const auto iface = read<std::uintptr_t>(image + 0xa37b9c);
    const auto leaders = read<std::uintptr_t>(image + 0x8061e0);
    const auto game = read<std::uintptr_t>(image + 0x8061e8);
    if (options < 0x10000 || iface < 0x10000 || leaders < 0x10000 || game < 0x10000 ||
        read<int>(options + 0x74) != 0) return;
    const auto panel = iface + 0x4074;
    if (read<std::uintptr_t>(panel) != image + 0x73864c) return;
    const auto width = read<int>(panel + 0x470);
    const auto height = read<int>(panel + 0x474);
    if (width < 1 || width > 10 || height <= spell_row || height > 10) return;

    const auto num = read<int>(options + 0x20);
    const auto entries = read<std::uintptr_t>(options + 0x10);
    const auto ignored = scenario_ignored_units(local.owner);
    if (num < 0 || num > option_capacity || entries < 0x10000 || !ignored) return;

    constexpr int first = 0x275, last = paradrop_spell;
    std::array<SpellOption, last - first + 1> spells{};
    for (int spell = first; spell < last; ++spell) spells[spell - first].rule = named_rule(image, spell);
    if (local_cast(last).game) spells.back().rule = named_rule(image, last);

    std::array<bool, 10> occupied{};
    for (int i = 0; i < num; ++i) {
        const auto entry = entries + i * 0x14;
        const auto column = read<std::int8_t>(entry + 0x10);
        if (column >= 0 && column < width && read<std::int8_t>(entry + 0x11) == spell_row)
            occupied[column] = true;
        const auto type = read<int>(entry + 4);
        if (read<int>(entry) != spell_option || type < first || type > last) continue;
        auto& spell = spells[type - first];
        if (!spell.existing) {
            spell.existing = entry;
            spell.enabled = read<int>(entry + 0x0c) == 0;
        }
    }

    const bool rare_profile = (read<std::uint8_t>(image + 0xacd064) & 2) != 0;
    const bool rare_scenario = (read<std::uint8_t>(game + 0x821) & 8) != 0;
    const auto leader = leaders + local.owner * 0x6eec;
    const auto has_spell = reinterpret_cast<SpellPredicate>(image + has_spell_rva);
    const auto is_castable = reinterpret_cast<CastableQuery>(image + castable_rva);
    const auto is_busy = reinterpret_cast<UnitPredicate>(image + busy_rva);
    const auto is_casting = reinterpret_cast<SpellPredicate>(image + casting_rva);
    const auto is_spellcaster = reinterpret_cast<UnitPredicate>(image + is_spellcaster_rva);

    for (const auto& member : std::span(extras).first(count)) {
        const auto unit = member.object;
        if (unit_record(image, local.owner, member.index) != unit ||
            std::ranges::find(*ignored, member.index) != ignored->end()) continue;
        const auto table = read<std::uintptr_t>(unit);
        if (table < 0x10000 || read<std::uintptr_t>(table + 0x54) != image + 0x215fc0) continue;
        const auto captain = read<UnitPredicate>(table + 0xe8);
        const auto flags = read<unsigned>(unit + 0x68);
        const auto unit_type = read<std::uintptr_t>(unit + 0x18);
        if ((flags & 1) || unit_type < 0x10000 || !captain || !captain(unit) || !is_spellcaster(unit))
            continue;

        const bool busy = is_busy(unit) != 0;
        for (int type = first; type <= last; ++type) {
            auto& spell = spells[type - first];
            if (!spell.rule || spell.enabled || (type == paradrop_spell && !valid_area_origin(image, unit)) ||
                !is_castable(spell.rule, member.index, local.owner, 0) ||
                !visible_spell_for_unit(spell.rule, unit, flags, unit_type, rare_profile, rare_scenario)) continue;

            const bool enabled = has_spell(leader, type) && !busy && !is_casting(unit, type);
            if (spell.visible && !enabled) continue;
            auto column = static_cast<int>(read<std::int8_t>(spell.rule + 0x5c));
            if (type == first) {
                using MatchesType = int (__thiscall *)(std::uintptr_t, int, int);
                const auto matches = read<MatchesType>(table + 0xb8);
                if (matches && matches(unit, 0x161, 1)) column = 4;
            }
            if (!spell.existing && (column < 0 || column >= width || occupied[column] ||
                !read<std::uintptr_t>(panel + 0x484 + (column * 10 + spell_row) * sizeof(std::uintptr_t)))) continue;
            spell.column = column;
            spell.visible = true;
            spell.enabled = enabled;
        }
    }

    using AddOption = void (__thiscall *)(std::uintptr_t, int, int, int, int, int, int);
    const auto add = reinterpret_cast<AddOption>(image + add_option_rva);
    for (int type = first; type <= last; ++type) {
        const auto& spell = spells[type - first];
        if (!spell.visible) continue;
        if (spell.existing) {
            if (spell.enabled) add(options, spell_option, spell.column, spell_row, type, 0, 0);
        } else if (!occupied[spell.column] && read<int>(options + 0x20) < option_capacity) {
            add(options, spell_option, spell.column, spell_row, type, spell.enabled ? 0 : 1, 0);
            occupied[spell.column] = true;
        }
    }
}

int __fastcall activate_or_find(std::uintptr_t group, int spell, int mode, int owner) noexcept {
    using Activate = int (__thiscall *)(std::uintptr_t, int, int);
    const auto activate = reinterpret_cast<Activate>(image + activate_rva);
    const auto stock = activate(group, mode, owner);
    if (stock || mode != 1 || owner != -1) return stock;
    const auto rule = named_rule(image, spell);
    if (!rule) return stock;
    const auto local = local_supported_cast(spell);
    if (!local.game) return stock;
    const auto count = selection_overflow::snapshot(group, extras);
    if (!count || read<std::uint8_t>(group + group_owner) != local.owner) return stock;
    const auto vtable = read<std::uintptr_t>(group);
    if (vtable < 0x10000 || read<std::uintptr_t>(vtable + 4) != image + select_group_count_rva) return stock;

    for (const auto& member : std::span(extras).first(count)) {
        if (native_mana(rule, local.owner, spell, member) <= 0) continue;
        alignas(4) std::array<std::uint8_t, group_list + sizeof(std::int16_t)> single{};
        store(single.data(), vtable);
        store(single.data() + group_count, 1);
        store(single.data() + group_owner, static_cast<std::uint8_t>(local.owner));
        store(single.data() + group_list, static_cast<std::int16_t>(member.index));
        return activate(reinterpret_cast<std::uintptr_t>(single.data()), mode, local.owner);
    }
    return stock;
}

__declspec(naked) void activate_spell_option() {
    __asm {
        // Options::do_spell keeps the requested spell in its caller frame.
        mov edx, [ebp + 8]
        push dword ptr [esp + 8]
        push dword ptr [esp + 8]
        call activate_or_find
        ret 8
    }
}

int __fastcall query_available(std::uintptr_t group, void*, int spell) noexcept {
    return find_caster(reinterpret_cast<Query>(image + 0x30ca10), group, spell);
}

int __fastcall query_tooltip(std::uintptr_t group, void*, int spell) noexcept {
    // Options::describe dereferences the returned slot in the owner's Units table.
    return find_caster(reinterpret_cast<Query>(image + 0x30ca10), group, spell, true);
}

constexpr std::uintptr_t tooltip_mana_success = 0x32827c;

void check_extra_tooltip_mana(safetyhook::Context& context) noexcept {
    const PreserveThreadState preserve;
    const auto type = read<int>(context.ebp - 0x3c);
    const auto cost = read<int>(context.ebp + 8);
    if (cost <= 0 || context.esi != static_cast<std::uintptr_t>(cost)) return;

    const auto rule = named_rule(image, type);
    if (!rule || read<int>(rule + 0x1d0) != cost) return;
    const auto local = local_supported_cast(type);
    if (!local.game || local.owner != read<int>(context.ebp + 0x10)) return;
    const auto storage = read<std::uintptr_t>(image + 0xa8d444);
    if (storage < 0x10000) return;
    const auto group = storage + local.seat * 0x9f0;
    const auto count = selection_overflow::snapshot(group, extras);

    const auto is_castable = reinterpret_cast<CastableQuery>(image + castable_rva);
    const auto mana_left = reinterpret_cast<UnitPredicate>(image + mana_rva);
    for (const auto& member : std::span(extras).first(count)) {
        const auto unit = member.object;
        if (unit_record(image, local.owner, member.index) != unit ||
            (type == paradrop_spell && !valid_area_origin(image, unit))) continue;
        const auto table = read<std::uintptr_t>(unit);
        if (table < 0x10000) continue;
        const auto is_unit = read<UnitPredicate>(table + 0x18);
        if (is_unit && is_unit(unit) && is_castable(rule, member.index, local.owner, 0) &&
            mana_left(unit) >= cost) {
            context.eip = image + tooltip_mana_success;
            return;
        }
    }
}

int __fastcall query_valid(std::uintptr_t group, void*, int spell) noexcept {
    return find_caster(reinterpret_cast<Query>(image + 0x30c770), group, spell);
}

enum class GroupSubmission { stock, queued, rejected };

GroupSubmission submit_group(std::uintptr_t group, command_outbox::LocalSession local, std::uint64_t revision,
    int spell, std::optional<ObjectIdentity> target, int x, int y,
    std::span<const selection_overflow::Member> additional) {
    if (read<std::uint8_t>(group + group_owner) != local.owner) return GroupSubmission::stock;
    const auto count = read<int>(group + group_count);
    if (count < 0 || count > static_cast<int>(capacity)) return GroupSubmission::stock;

    std::vector<ObjectIdentity> casters;
    casters.reserve(count + additional.size());
    std::bitset<32768> selected;
    const auto append = [&](const selection_overflow::Member& member) {
        if (member.index < 0 || member.index >= static_cast<int>(selected.size()) || member.owner != local.owner ||
            selected.test(member.index) || unit_record(image, local.owner, member.index) != member.object) return;
        const auto identity = selection_spell_receive::identify(image, local.owner, member.index);
        if (!identity || identity->uid != member.uid) return;
        selected.set(member.index);
        casters.push_back(*identity);
    };
    for (int i = 0; i < count; ++i) {
        const auto slot = read<std::int16_t>(group + group_list + i * sizeof(std::int16_t));
        if (const auto member = selection_overflow::capture_identity(local.owner, slot)) append(*member);
    }
    const auto native_count = casters.size();
    for (const auto& member : additional) append(member);
    if (casters.size() == native_count) return GroupSubmission::stock;

    static thread_local std::uint32_t operation{};
    if (++operation == 0) ++operation;
    const selection_group_spell::Cast cast{operation, static_cast<std::uint8_t>(local.owner), target,
        static_cast<std::uint16_t>(spell), x, y};
    constexpr auto fragment_size = selection_group_spell::casters_per_fragment;
    const auto fragments = (casters.size() + fragment_size - 1) / fragment_size;
    std::vector<std::array<std::uint8_t, selection_group_spell::maximum_body_size>> bytes(fragments);
    std::vector<host_commands::CommandBody> bodies;
    bodies.reserve(fragments);
    for (std::size_t i = 0; i < fragments; ++i) {
        const auto size = selection_group_spell::encode_fragment(cast, casters, i * fragment_size, bytes[i]);
        if (!size) return GroupSubmission::rejected;
        bodies.emplace_back(std::span(bytes[i]).first(size));
    }
    constexpr auto token = (selection_group_spell::kind << 8) | selection_group_spell::version;
    const auto queued = object_lifetimes::live_state().revision() == revision &&
        command_outbox::local_session(image) == local &&
        host_commands::queue_batch_from_plugin(token, bodies) == RONMODBASE_SIMULATION_SEND_QUEUED;
    return queued ? GroupSubmission::queued : GroupSubmission::rejected;
}

int __fastcall validate_or_submit(std::uintptr_t group, void*, int spell, int index, int owner, int x, int y) noexcept {
    using Validate = int (__thiscall *)(std::uintptr_t, int, int, int, int, int);
    const auto native = reinterpret_cast<Validate>(image + validator_rva);
    const auto stock = [&] { return native(group, spell, index, owner, x, y); };
    const bool targeted = index >= 0 && owner >= 0;
    if (!targeted && (index != -1 || owner != -1)) return stock();
    if (spell == paradrop_spell) {
        if (targeted || !named_rule(image, spell) || !valid_area_point(image, x, y))
            return stock();
    } else if (!admits(image, spell, targeted) || !valid_point(image, targeted, x, y)) {
        return stock();
    }
    const auto group_session = local_cast(spell, true);
    const auto local = group_session.game ? group_session : local_cast(spell);
    if (!local.game) return stock();

    const auto revision = object_lifetimes::live_state().revision();
    const auto count = selection_overflow::snapshot(group, extras);
    if (!count) return stock();
    const auto target = targeted ? selection_spell_receive::identify(image, owner, index) : std::nullopt;
    if (targeted && !target) return stock();
    if (group_session.game) {
        try {
            const auto outcome = submit_group(group, local, revision, spell, target, x, y, std::span(extras).first(count));
            if (outcome == GroupSubmission::stock) return stock();
            if (outcome == GroupSubmission::queued) return 1;
        } catch (...) {
            // The complete batch is prepared before it can enter the native sender.
        }
        show_local_game_message(image, "The full selected group's spell could not be queued.");
        return 1;
    }
    const auto caster = best_caster(group, local.owner, spell, named_rule(image, spell), std::span(extras).first(count));
    if (!caster) return stock();
    std::array<std::uint8_t, selection_spell_command::body_size> bytes;
    const auto size = selection_spell_command::encode_body({*caster, target, static_cast<std::uint16_t>(spell), x, y}, bytes);
    if (!size) return stock();

    alignas(4) selection_spell_receive::SingleGroup scratch{};
    const auto single_group = selection_spell_receive::initialize_group(image, scratch, *caster);
    const auto schema = schema_for_spell(spell);
    const auto send_token = (schema.kind << 8) | schema.version;
    if (!native(single_group, spell, index, owner, x, y) &&
        object_lifetimes::live_state().revision() == revision && command_outbox::local_session(image) == local &&
        host_commands::queue_from_plugin(send_token, bytes.data(), static_cast<std::uint32_t>(size)) !=
            RONMODBASE_SIMULATION_SEND_QUEUED)
        show_local_game_message(image, "The selected caster's spell could not be queued.");
    // The local callers skip the native writer for any nonzero validation result.
    return 1;
}

std::uint32_t __stdcall validate_body(void*, const std::uint8_t* bytes, std::uint32_t size) noexcept {
    const auto cast = selection_spell_command::decode({bytes, size});
    return cast && supported_spell(cast->spell) &&
        (cast->target.has_value() || (!cast->x && !cast->y));
}

bool area_payload(const NamedCast& cast) noexcept {
    return cast.spell == paradrop_spell && !cast.target && cast.x >= 0 && cast.y >= 0;
}

std::uint32_t __stdcall validate_area_body(void*, const std::uint8_t* bytes, std::uint32_t size) noexcept {
    const auto cast = selection_spell_command::decode({bytes, size});
    return cast && area_payload(*cast);
}

bool admit_area_cast(std::uintptr_t base, const NamedCast& cast) noexcept {
    return area_payload(cast) && named_rule(base, cast.spell) && valid_area_point(base, cast.x, cast.y) &&
        valid_area_origin(base, unit_record(base, cast.caster.owner, cast.caster.index));
}

std::uint32_t __stdcall execute_area(void*, std::uint32_t stamp, std::int32_t seat, std::int32_t frame,
    const std::uint8_t* body, std::uint32_t size) noexcept {
    return selection_spell_receive::receive(image, {stamp, seat, frame}, {body, size}, admit_area_cast);
}

std::uint32_t __stdcall validate_group_body(void*, const std::uint8_t* bytes, std::uint32_t size) noexcept {
    return selection_group_spell::valid_fragment({bytes, size});
}

int score_group_caster(std::uintptr_t object, const ObjectIdentity& id, int spell) noexcept {
    const auto rule = named_rule(image, spell);
    return rule ? native_mana(rule, id.owner, spell, {id.index, id.owner, id.uid, object}) : 0;
}

std::uint32_t __stdcall execute_group(void*, std::uint32_t stamp, std::int32_t seat, std::int32_t frame,
    const std::uint8_t* body, std::uint32_t size) noexcept {
    static thread_local std::array<selection_group_spell::Assembly, 8> groups;
    if (seat < 0 || seat >= static_cast<int>(groups.size())) return 1;
    const auto cast = groups[seat].accept(object_lifetimes::live_state().revision(), {body, size});
    if (cast && admits(image, cast->cast.spell, cast->cast.target.has_value()) &&
        valid_point(image, cast->cast.target.has_value(), cast->cast.x, cast->cast.y)) {
        selection_spell_receive::apply_group(image, {stamp, seat, frame}, *cast, score_group_caster);
    }
    return 1;
}

bool admit_cast(std::uintptr_t base, const NamedCast& cast) noexcept {
    const auto targeted = cast.target.has_value();
    return admits(base, cast.spell, targeted) && valid_point(base, targeted, cast.x, cast.y);
}

std::uint32_t __stdcall execute(void*, std::uint32_t stamp, std::int32_t seat, std::int32_t frame,
    const std::uint8_t* body, std::uint32_t size) noexcept {
    return selection_spell_receive::receive(image, {stamp, seat, frame}, {body, size}, admit_cast);
}
}

bool admits(std::uintptr_t base, int spell, bool has_target) noexcept {
    if (!supported_spell(spell)) return false;
    const auto rule = named_rule(base, spell);
    return rule && (((read<unsigned>(rule + 0x1c8) & object_target) != 0) == has_target);
}

const RONModBaseSimulationCommandV1& registration() noexcept {
    static constexpr RONModBaseSimulationCommandV1 command{
        sizeof command, kind, version, validate_body, execute, nullptr};
    return command;
}

const RONModBaseSimulationCommandV1& area_registration() noexcept {
    static constexpr RONModBaseSimulationCommandV1 command{
        sizeof command, area_kind, area_version, validate_area_body, execute_area, nullptr};
    return command;
}

const RONModBaseSimulationCommandV1& group_registration() noexcept {
    static constexpr RONModBaseSimulationCommandV1 command{
        sizeof command, selection_group_spell::kind, selection_group_spell::version,
        validate_group_body, execute_group, nullptr};
    return command;
}

std::vector<HookRequest> group_plans(std::uintptr_t base) {
    std::vector<std::uint8_t> expected{0x0f,0xb6,0x4e,0x4a,0xa1,0,0,0,0,0xc1,0xe1,0x05,0xf6,0x44,0x01,0x1c,0x01,
        0x0f,0x85,0x29,0x01,0x00,0x00};
    store(expected.data() + 5, static_cast<std::uint32_t>(base + options_rva));
    return {
        {"group spell receiver preference", 0x2fe2c2, std::move(expected),
         HookKind::guard, nullptr, nullptr, "selection_group_spells", "ronmodbase"},
    };
}

std::array<HookRequest, 2> area_plans(std::uintptr_t base) {
    constexpr auto feature = "selection_named_area_spell";
    return {{
        {"named area spell target shape", 0x322455, {0xff,0x75,0x08,0x6a,0xff,0x6a,0xff,0x56},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"named area spell target picker", 0x32245d, selection_call::bytes(base + 0x32245d, base + 0x31dda0),
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}

std::array<HookRequest, 8> option_plans(std::uintptr_t base) {
    constexpr auto feature = "selection_named_spell_options";
    return {{
        {"named caster option list", 0x3168b2, {0x80,0x7e,0x49,0x00,0x5b},
         HookKind::mid_hook, reinterpret_cast<void*>(append_spell_options), nullptr, feature, "ronmodbase"},
        {"named caster option list continuation", 0x3168b7, {0x74,0x06},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"named caster native options add", add_option_rva, {0x55,0x8b,0xec,0x64,0xa1,0,0,0,0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"named caster option eligibility", is_spellcaster_rva, {0x56,0x8b,0xf1,0x8b,0x06,0xff,0x50,0x08},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"named caster option learned", has_spell_rva, {0x55,0x8b,0xec},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"named caster option busy", busy_rva, {0x56,0x8b,0xf1,0x57},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"named caster native unit options", 0x215fc0, {0x55,0x8b,0xec,0x83,0xec,0x0c},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"named caster native spell add", 0x21660e, selection_call::bytes(base + 0x21660e, base + add_option_rva),
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
    }};
}

std::array<HookRequest, 7> activation_plans(std::uintptr_t base) {
    constexpr auto feature = "selection_named_spell_activation";
    constexpr auto call = 0x31d7d6;
    return {{
        {"named caster option activation", call, selection_call::bytes(base + call, base + activate_rva),
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         selection_call::bytes(base + call, reinterpret_cast<std::uintptr_t>(activate_spell_option))},
        {"named caster activation caller frame", 0x31d7a0, {0x55,0x8b,0xec,0x64,0xa1,0,0,0,0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"named caster activation arguments", 0x31d7cc, {0x6a,0xff,0x6a,0x01},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"named caster activation result", 0x31d7db, {0x85,0xc0,0x0f,0x84,0xa0,0x02,0,0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"named caster native activation", activate_rva, {0x55,0x8b,0xec,0x64,0xa1,0,0,0,0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"named caster activation live count", select_group_count_rva, {0x57,0x8b,0xf9,0x8b,0x57,0x0c},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"named caster activation count modes", 0x311720, {0x55,0x8b,0xec,0x83,0xec,0x10},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
    }};
}

std::array<HookRequest, 4> tooltip_mana_plans(std::uintptr_t base) {
    constexpr auto feature = "selection_named_spell_tooltip_mana";
    std::vector<std::uint8_t> red_load{0xa1, 0, 0, 0, 0};
    store(red_load.data() + 1, static_cast<std::uint32_t>(base + 0x88d25c));
    return {{
        {"named caster insufficient mana color", 0x32838e, std::move(red_load), HookKind::mid_hook,
         reinterpret_cast<void*>(check_extra_tooltip_mana), nullptr, feature, "ronmodbase"},
        {"named caster funded mana color", tooltip_mana_success, {0xb8,0x01,0,0,0,0xe9,0x20,0x01,0,0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"named caster tooltip mana available", mana_rva, {0x56,0x8b,0xf1,0xe8,0x18,0,0,0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"named caster tooltip can cast", castable_rva, {0x55,0x8b,0xec,0x8b,0x45,0x0c},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
    }};
}

std::array<HookRequest, 3> tooltip_plans(std::uintptr_t base) {
    constexpr auto feature = "selection_named_spell_tooltip";
    constexpr auto call = 0x32810f;
    return {{
        {"named caster tooltip query", call, selection_call::bytes(base + call, base + 0x30ca10),
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         selection_call::bytes(base + call, reinterpret_cast<std::uintptr_t>(query_tooltip))},
        {"named caster tooltip slot", 0x328114, {0x8b,0xd0,0x89,0x55,0x14,0x85,0xd2},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"named caster tooltip negative result", 0x32813e, {0x0f,0x88,0x44,0x0b,0,0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
    }};
}

std::vector<HookRequest> plans(std::uintptr_t base) {
    image = base;
    constexpr auto feature = "selection_named_spells";
    const auto redirect = [base, feature](const char* name, unsigned call, unsigned original, auto replacement) {
        return HookRequest{name, call, selection_call::bytes(base + call, base + original), HookKind::bytes, nullptr,
            nullptr, feature, "ronmodbase", selection_call::bytes(base + call, reinterpret_cast<std::uintptr_t>(replacement))};
    };
    std::vector<HookRequest> result{
        redirect("named caster options availability", 0x31d87c, 0x30ca10, query_available),
        redirect("named caster options validation", 0x31d8f5, 0x30c770, query_valid),
        redirect("named caster options order", 0x31de7b, validator_rva, validate_or_submit),
        redirect("named caster group order", 0x3095b3, validator_rva, validate_or_submit),
        {"named caster options skip", 0x31de80, {0x85,0xc0,0x75,0x13},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"named caster group skip", 0x3095b8, {0x85,0xc0,0x75,0x15},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"named caster validator", validator_rva, {0x55,0x8b,0xec,0x6a,0xff},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"named caster in-progress query", casting_rva, {0x55,0x8b,0xec,0x8b,0x45,0x08},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"named caster castability query", castable_rva, {0x55,0x8b,0xec,0x8b,0x45,0x0c},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"named caster mana query", mana_rva, {0x56,0x8b,0xf1,0xe8,0x18,0,0,0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
    };
    for (auto& guard : selection_spell_receive::guards()) result.push_back(std::move(guard));
    return result;
}

}
