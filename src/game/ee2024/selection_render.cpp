#include "game/ee2024/selection_render.hpp"

#include "game/ee2024/selection_call.hpp"

namespace rf::selection_render {
namespace {
constexpr std::uintptr_t native_member_rva = 0x30f8f0;
using NativeMember = int (__thiscall *)(void*, int, int, int);
NativeMember native_member;
Membership additional_member;

int __fastcall member_for_draw(void* group, void*, int object, int leader, int require_alive) noexcept {
    const auto member = native_member(group, object, leader, require_alive);
    if (member || !additional_member) return member;
    // These rendering call sites use the result as a predicate. Native group ordinals stay native.
    return additional_member(reinterpret_cast<std::uintptr_t>(group), object, leader, require_alive);
}

}

std::array<HookRequest, 14> plans(std::uintptr_t base, Membership fallback) {
    native_member = reinterpret_cast<NativeMember>(base + native_member_rva);
    additional_member = fallback;
    constexpr std::array<std::uint32_t, 14> sites{
        0x206d5a, 0x206d6d, 0x207000, 0x2070bb, // Air range and path overlays.
        0x21383d, 0x213cd9, 0x213ed1,           // Health bars.
        0x214319, 0x214554, 0x21469e, 0x214ab2, 0x214e32, // Unit underlays.
        0x21500d, 0x215194,                     // Unit overlays for the active selection.
    };
    std::array<HookRequest, sites.size()> requests;
    for (std::size_t index = 0; index < sites.size(); ++index) {
        const auto rva = sites[index];
        requests[index] = {"selection_render_membership", rva, selection_call::bytes(base + rva, base + native_member_rva),
            HookKind::bytes, nullptr, nullptr, "selection_overflow", "ronmodbase",
            selection_call::bytes(base + rva, reinterpret_cast<std::uintptr_t>(member_for_draw))};
    }
    return requests;
}
}
