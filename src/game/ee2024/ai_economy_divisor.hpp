#pragma once

#include "hooks/manager.hpp"

#include <array>
#include <limits>

namespace rf::ai_economy_divisor {

inline constexpr std::uint32_t stock_cap = std::numeric_limits<std::int32_t>::max();

// Set during preparation while game execution is still gated.
inline std::uint32_t cap = stock_cap;

inline void cap_settlement_count(safetyhook::Context& context) noexcept {
    const auto settlements = static_cast<std::int32_t>(context.eax);
    if (settlements > static_cast<std::int32_t>(cap)) context.eax = cap;
}

inline std::array<HookRequest, 3> plans(std::uint32_t requested_cap) {
    constexpr auto feature = "ai_economy_divisor_cap";
    HookRequest divide{"limit settlement divisor", 0x2c2259, {0x3b, 0xc1, 0x0f, 0x4f, 0xc8},
                       HookKind::guard, nullptr, nullptr, feature, "ronmodbase"};
    if (requested_cap != stock_cap) {
        divide.kind = HookKind::mid_hook;
        divide.destination = reinterpret_cast<void*>(cap_settlement_count);
    }
    return {{{"count cities and villages", 0x2c2248,
              {0x8b, 0x83, 0xf8, 0x03, 0, 0, 0xb9, 1, 0, 0, 0, 0x03, 0x83, 0xfc, 0x03, 0, 0},
              HookKind::guard, nullptr, nullptr, feature, "ronmodbase"}, std::move(divide),
             {"divide population score", 0x2c225e,
              {0x69, 0x83, 0x5c, 0x09, 0, 0, 0x58, 0x1b, 0, 0, 0x99, 0xf7, 0xf9},
              HookKind::guard, nullptr, nullptr, feature, "ronmodbase"}}};
}

}
