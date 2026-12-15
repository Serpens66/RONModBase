#include "selection_spell.hpp"

#include "selection_call.hpp"

#include <algorithm>
#include <cstring>

namespace rf::selection_spell {
namespace {

constexpr std::uintptr_t spelltypes_rva = 0x8061a8;
constexpr std::uintptr_t type_list_rva = 0xa85dcc;
constexpr std::uintptr_t find_caster_rva = 0x30ca10;
constexpr std::uintptr_t find_valid_caster_rva = 0x30c770;
constexpr std::size_t native_capacity = 128;
constexpr std::size_t count_offset = 0x0c;
constexpr std::size_t owner_offset = 0x4a;
constexpr std::size_t list_offset = 0x8cc;

std::uintptr_t image;
Snapshot snapshot_selection;
std::array<selection_overflow::Member, selection_overflow::maximum_supported_extra> extras;

template <class T>
T read(std::uintptr_t address) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

std::uintptr_t at(std::uintptr_t table, int type) noexcept {
    if (table < 0x10000)
        return 0;
    const auto count = read<int>(table + 4);
    const auto capacity = read<int>(table + 8);
    const auto data = read<std::uintptr_t>(table + 0x10);
    if (count > capacity || type >= count || data < 0x10000)
        return 0;
    return read<std::uintptr_t>(data + type * sizeof(std::uintptr_t));
}

using Query = int (__thiscall *)(std::uintptr_t group, int type);

int find_caster(Query query, std::uintptr_t group, int type) noexcept {
    const auto native_result = query(group, type);
    if (native_result >= 0 || !snapshot_selection || !independent_ability(image, type))
        return native_result;

    const auto count = snapshot_selection(group, extras);
    if (!count)
        return native_result;

    // The audited GroupData queries read only the count, owner and member list from the group.
    alignas(4) std::array<std::uint8_t, list_offset + native_capacity * sizeof(std::int16_t)> scratch{};
    const auto owner = read<std::uint8_t>(group + owner_offset);
    scratch[owner_offset] = owner;
    for (std::size_t start = 0; start < count; start += native_capacity) {
        const auto batch = static_cast<int>(std::min(count - start, native_capacity));
        std::memcpy(scratch.data() + count_offset, &batch, sizeof(batch));
        for (int i = 0; i < batch; ++i) {
            const auto index = static_cast<std::int16_t>(extras[start + i].index);
            std::memcpy(scratch.data() + list_offset + i * sizeof(index), &index, sizeof(index));
        }
        const auto candidate = query(reinterpret_cast<std::uintptr_t>(scratch.data()), type);
        if (candidate >= 0)
            return candidate;
    }
    return native_result;
}

int __fastcall get_spellcaster(std::uintptr_t group, void*, int type) noexcept {
    return find_caster(reinterpret_cast<Query>(image + find_caster_rva), group, type);
}

int __fastcall get_valid_spellcaster(std::uintptr_t group, void*, int type) noexcept {
    return find_caster(reinterpret_cast<Query>(image + find_valid_caster_rva), group, type);
}

}

std::uintptr_t loaded_rule(std::uintptr_t base, int type) noexcept {
    if (!base || type < 0) return 0;
    const auto spell = at(read<std::uintptr_t>(base + spelltypes_rva), type);
    return spell >= 0x10000 && spell == at(base + type_list_rva, type) && read<std::int32_t>(spell + 4) == type
        ? spell : 0;
}

bool independent_ability(std::uintptr_t base, int type) noexcept {
    // These TypeIndex cases in SpellType::cast operate on the individual casting unit.
    if (!base || !((type >= 0x28b && type <= 0x294) || type == 0x297 || type == 0x298))
        return false;
    const auto spell = loaded_rule(base, type);
    if (!spell) return false;

    constexpr unsigned target_kind = 0x0e;
    constexpr unsigned group_cast_preference = 0x1000;
    return (read<unsigned>(spell + 0x1c8) & (target_kind | group_cast_preference)) == 0;
}

std::array<HookRequest, 2> plans(std::uintptr_t base, Snapshot snapshot) {
    image = base;
    snapshot_selection = snapshot;
    const auto plan = [base](const char* name, unsigned call, std::uintptr_t original, auto replacement) {
        return HookRequest{name, call, selection_call::bytes(base + call, base + original), HookKind::bytes, nullptr,
            nullptr, "selection_ability_queries", "ronmodbase",
            selection_call::bytes(base + call, reinterpret_cast<std::uintptr_t>(replacement))};
    };
    return {{plan("selection_find_spellcaster", 0x31d87c, find_caster_rva, get_spellcaster),
             plan("selection_find_valid_spellcaster", 0x31d8f5, find_valid_caster_rva, get_valid_spellcaster)}};
}

}
