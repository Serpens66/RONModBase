#pragma once

#include "game/ee2024/unit_domains.hpp"
#include "hooks/manager.hpp"

namespace rf::autonomous_targeting {

inline constexpr std::uint32_t think_attack_rva = 0x1f5a80;
inline constexpr std::uint32_t leaders_rva = 0xa3a390;
inline constexpr std::uint32_t leader_stride = 0x6eec;
using ThinkAttack = int (__thiscall *)(void*);
inline void* original_think_attack{};
inline std::uintptr_t image{};

inline int __fastcall suppress_ai_fixed_wing(void* unit, void*) {
    if (image && unit_domains::fixed_wing(unit)) {
        const auto owner = static_cast<const std::uint8_t*>(unit)[9];
        if (owner < 8) {
            const auto address = image + leaders_rva + owner * leader_stride;
            const auto flags = *reinterpret_cast<const std::uint32_t*>(address);
            if ((flags & 5) == 1) return 0;
        }
    }
    return reinterpret_cast<ThinkAttack>(original_think_attack)(unit);
}

inline HookRequest plan() {
    return {"suppress autonomous AI fixed-wing attack decisions", think_attack_rva,
            {0x55, 0x8b, 0xec, 0x83, 0xec, 0x28}, HookKind::inline_hook,
            reinterpret_cast<void*>(suppress_ai_fixed_wing), &original_think_attack,
            "ai_fixed_wing_autonomous_targeting", "ronmodbase"};
}

}
