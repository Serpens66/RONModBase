#pragma once

#include <RoNFixes/shared_fixes.h>

#include "hooks/manager.hpp"

#include <algorithm>
#include <array>

namespace rf::city_capacity {

using Table = std::array<std::uint16_t, RONMODBASE_CITY_CAPACITY_LEVELS_V1>;
inline constexpr std::uint32_t epoch_key = 0x63187;
inline constexpr std::uint32_t rule_rva = 0x2d6140;

// Installed during preparation before the game thread can enter this hook.
inline Table base_limits{};

inline void select_base(safetyhook::Context& context) noexcept {
    const auto civics = static_cast<std::int32_t>(context.esi ^ epoch_key);
    if (civics < 0) return;
    const auto level = std::min(static_cast<std::size_t>(civics), base_limits.size() - 1);
    // The displaced XOR decodes this value. The later native INC turns it into the base limit.
    context.esi = (static_cast<std::uint32_t>(base_limits[level]) - 1U) ^ epoch_key;
}

inline std::array<HookRequest, 2> plans() {
    constexpr auto feature = "city_capacity_by_civics";
    return {{{"load civic epoch", 0x2d613a, {0x8b, 0xb0, 0xec, 0x00, 0x00, 0x00},
              HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
             {"select civic city base", rule_rva, {0x81, 0xf6, 0x87, 0x31, 0x06, 0x00}, HookKind::mid_hook,
              reinterpret_cast<void*>(select_base), nullptr, feature, "ronmodbase"}}};
}

}
