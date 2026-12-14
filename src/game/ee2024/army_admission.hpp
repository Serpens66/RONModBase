#pragma once

#include <RoNFixes/shared_fixes.h>

#include "game/ee2024/unit_domains.hpp"
#include "hooks/manager.hpp"

namespace rf::army_admission {

inline constexpr std::uint32_t join_rva = 0x1f7740;

using Join = int (__thiscall *)(void*);
inline void* original_join{};

inline int __fastcall join_army_without_fixed_wing(void* unit, void*) {
    if (unit_domains::fixed_wing(unit)) return -1;
    return reinterpret_cast<Join>(original_join)(unit);
}

inline std::vector<HookRequest> plans(std::uint32_t rule) {
    if (rule == RONMODBASE_ARMY_ADMISSION_EXCLUDE_FIXED_WING) {
        return {{"keep fixed-wing aircraft out of the unit army join path", join_rva,
                 {0x55, 0x8b, 0xec, 0x51, 0x53, 0x56}, HookKind::inline_hook,
                 reinterpret_cast<void*>(join_army_without_fixed_wing), &original_join, "army_admission_fixed_wing", "ronmodbase"}};
    }
    constexpr auto feature = "army_admission_local_gathering";
    return {
        {"compare local army difficulty", 0x2f33c5, {0x83, 0xf8, 2},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"remove the local gathering bypass", 0x2f33c8, {0x7f, 0x0a},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase", {0x90, 0x90}},
        {"require the native gathering status bit", 0x2f33ca, {0xf6, 0x46, 0x04, 1, 0x0f, 0x84, 0xf0, 0, 0, 0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    };
}

}
