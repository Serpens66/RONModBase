#pragma once

#include <RoNFixes/shared_fixes.h>

#include "hooks/manager.hpp"
#include "selection_call.hpp"

#include <algorithm>
#include <array>

namespace rf::ai_unit_planning {

inline constexpr std::uint32_t call_rva = 0x2c1b35;
inline constexpr std::uint32_t planner_rva = 0x2c40a0;
inline constexpr std::uint32_t city_mark_offset = 0x408;
inline constexpr std::uint32_t cap_offset = 0x7e4;

using Planner = void (__thiscall *)(void*);
inline Planner native_planner{};
inline RONModBaseAiUnitPlanningLimitsV1 limits{};

inline void __fastcall select_planning_cap(void* leader, void*) {
    auto* const object = static_cast<std::byte*>(leader);
    auto& cap = *reinterpret_cast<std::int32_t*>(object + cap_offset);
    const auto city_mark = *reinterpret_cast<const std::int32_t*>(object + city_mark_offset);
    const auto planned = limits.base + static_cast<std::int64_t>(limits.per_city_slot) *
                         std::max(city_mark, 1);
    struct RestoreCap {
        std::int32_t& slot;
        std::int32_t original;
        ~RestoreCap() { slot = original; }
    };
    const RestoreCap restore{cap, cap};
    cap = static_cast<std::int32_t>(std::min<std::int64_t>(cap, planned));
    native_planner(leader);
}

inline std::array<HookRequest, 1> plans(std::uintptr_t base) {
    return {{{"scope the population cap to AI unit planning", call_rva, {0xe8, 0x66, 0x25, 0, 0},
              HookKind::bytes, nullptr, nullptr, "ai_unit_planning_limits", "ronmodbase",
              selection_call::bytes(base + call_rva, reinterpret_cast<std::uintptr_t>(select_planning_cap))}}};
}

}
