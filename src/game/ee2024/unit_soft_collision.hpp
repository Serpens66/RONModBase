#pragma once

#include "hooks/manager.hpp"

#include <RoNFixes/shared_fixes.h>
#include <array>

namespace rf::unit_soft_collision {

inline std::array<HookRequest, 4> plans(std::uint32_t relationship) {
    constexpr auto feature = "unit_soft_collision";
    HookRequest condition{"unit_collision_relationship", 0x217676,
        {0x0f,0xb7,0x83,0x80,0,0,0, 0x66,0x3b,0x81,0x80,0,0,0, 0x0f,0x85,0x0f,0x01,0,0,
         0x66,0x83,0xf8,0xff, 0x0f,0x84,0x05,0x01,0,0},
        HookKind::guard, nullptr, nullptr, feature, "ronmodbase"};
    if (relationship == RONMODBASE_UNIT_SOFT_COLLISION_SAME_OWNER) {
        // Compare owner bytes. The mismatch branch still targets the native corner check.
        condition.kind = HookKind::bytes;
        condition.replacement = {0x0f,0xb6,0x43,0x09, 0x3a,0x41,0x09, 0x0f,0x85,0x16,0x01,0,0};
        condition.replacement.resize(condition.expected.size(), 0x90);
    }
    return {{
        std::move(condition),
        {"unit_collision_action_and_open_path_checks", 0x217694,
         {0x83,0x7d,0xe0,0, 0x0f,0x85,0xfb,0,0,0, 0x83,0xb9,0x04,0x01,0,0,0,
          0x0f,0x85,0xee,0,0,0, 0x83,0xb9,0xdc,0,0,0,0, 0x0f,0x84,0xb8,0x01,0,0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"unit_collision_corner_check", 0x217799, {0x83,0x7d,0xd8,0, 0x0f,0x84,0xd9,0,0,0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"unit_collision_soft_marker", 0x217870, {0xc7,0x45,0xfc,1,0,0,0, 0xe9,0x52,0xff,0xff,0xff},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}

}
