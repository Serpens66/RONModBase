#pragma once

#include "hooks/manager.hpp"

#include <array>

namespace rf::ai_spy_production {

inline constexpr std::uint32_t stock_ratio = 15;
inline constexpr std::uint32_t max_ratio = 127;

inline std::array<HookRequest, 2> plans(std::uint32_t combat_per_spy) {
    constexpr auto feature = "ai_spy_production_ratio";
    HookRequest arithmetic{"ai_spy_ratio", 0x2c55cf, {0xc1, 0xe0, 0x04, 0x2b, 0xc2}, HookKind::guard,
                           nullptr, nullptr, feature, "ronmodbase"};
    if (combat_per_spy != stock_ratio) {
        // IMUL EAX, EDX, imm8 leaves the native count and the following CMP intact.
        arithmetic.kind = HookKind::bytes;
        arithmetic.replacement = {0x6b, 0xc2, static_cast<std::uint8_t>(combat_per_spy), 0x90, 0x90};
    }
    return {{std::move(arithmetic),
        {"ai_spy_decision", 0x2c55d4, {0x3b, 0x83, 0x44, 0x09, 0, 0, 0x0f, 0x8f, 0x40, 0xfa, 0xff, 0xff},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"}}};
}

}
