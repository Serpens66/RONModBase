#pragma once

#include "hooks/manager.hpp"

#include <algorithm>
#include <vector>

namespace rf::ai_gather_points {

inline constexpr std::uint32_t add_point_rva = 0x222e70;
using AddPoint = void (__thiscall *)(void*, int, int, int, int);
inline void* original_add_point{};
inline std::uintptr_t image{};
inline std::vector<std::int32_t> blocked_types;

inline void __fastcall add_unless_blocked(void* building, void*, int x, int y, int action, int queue) {
    const auto* entry = static_cast<const std::uint8_t*>(building);
    if (image && entry && entry[9] < 8) {
        const auto* type = *reinterpret_cast<const std::uint8_t* const*>(entry + 0x18);
        if (type && std::ranges::binary_search(blocked_types, *reinterpret_cast<const std::int32_t*>(type + 4))) {
            const auto leader = image + 0xa3a390 + entry[9] * 0x6eec;
            if ((*reinterpret_cast<const std::uint32_t*>(leader) & 5) == 1) return;
        }
    }
    reinterpret_cast<AddPoint>(original_add_point)(building, x, y, action, queue);
}

inline HookRequest plan() {
    return {"filter new gather points on selected AI building types", add_point_rva,
            {0x55, 0x8b, 0xec, 0x6a, 0xff}, HookKind::inline_hook,
            reinterpret_cast<void*>(add_unless_blocked), &original_add_point,
            "ai_building_gather_point_filter", "ronmodbase"};
}

}
