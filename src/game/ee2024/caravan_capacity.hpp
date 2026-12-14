#pragma once

#include "hooks/manager.hpp"

#include <array>

namespace rf::caravan_capacity {

inline constexpr std::uint32_t stock_multiplier = 1;
inline constexpr std::uint32_t maximum_multiplier = 99;
inline constexpr std::uint32_t epoch_key = 0x63187;
inline constexpr std::uint32_t rule_rva = 0x2dca6a;

// Set during plugin preparation, before the game thread is released.
inline std::uint32_t commerce_multiplier = stock_multiplier;

inline void scale_base(safetyhook::Context& context) noexcept {
    const auto commerce = static_cast<std::uint32_t>(context.esi) ^ epoch_key;
    const auto base = (commerce + 1U) * commerce_multiplier;
    // The displaced XOR and INC still run and produce the scaled base.
    context.esi = (base - 1U) ^ epoch_key;
}

inline std::array<HookRequest, 2> plans(std::uint32_t multiplier) {
    constexpr auto feature = "caravan_capacity_multiplier";
    HookRequest rule{"scale caravan commerce base", rule_rva, {0x81, 0xf6, 0x87, 0x31, 0x06, 0x00, 0x46},
                     HookKind::guard, nullptr, nullptr, feature, "ronmodbase"};
    if (multiplier != stock_multiplier) {
        rule.kind = HookKind::mid_hook;
        rule.destination = reinterpret_cast<void*>(scale_base);
    }
    return {{{"load commerce epoch", 0x2dca64, {0x8b, 0xb0, 0xf0, 0x00, 0x00, 0x00},
              HookKind::guard, nullptr, nullptr, feature, "ronmodbase"}, std::move(rule)}};
}

}
