#pragma once

#include <RoNFixes/shared_fixes.h>

#include "hooks/manager.hpp"

#include <cstring>

namespace rf::ai_training_limits {

inline constexpr std::uint32_t age_key = 0x62766;
inline constexpr std::uint32_t stock_facility_multiplier = 1;
inline constexpr std::uint32_t stock_batch_size = 7;

inline std::uint32_t facility_multiplier = stock_facility_multiplier;

inline void scale_trainer_age(safetyhook::Context& context) noexcept {
    const auto age = static_cast<std::uint32_t>(context.ecx) ^ age_key;
    context.ecx = (age * facility_multiplier) ^ age_key;
}

inline void scale_dock_age(safetyhook::Context& context) noexcept {
    const auto age = static_cast<std::uint32_t>(context.eax) ^ age_key;
    context.eax = (age * facility_multiplier) ^ age_key;
}

inline std::vector<HookRequest> facility_plans(std::uint32_t multiplier) {
    constexpr auto feature = "ai_training_facility_multiplier";
    HookRequest trainer{"scale age for military trainer count", 0x2c30c1, {0x81, 0xf1, 0x66, 0x27, 0x06, 0},
                        HookKind::guard, nullptr, nullptr, feature, "ronmodbase"};
    HookRequest dock{"scale age for dock count", 0x2c3233, {0x35, 0x66, 0x27, 0x06, 0},
                     HookKind::guard, nullptr, nullptr, feature, "ronmodbase"};
    if (multiplier != stock_facility_multiplier) {
        trainer.kind = dock.kind = HookKind::mid_hook;
        trainer.destination = reinterpret_cast<void*>(scale_trainer_age);
        dock.destination = reinterpret_cast<void*>(scale_dock_age);
    }
    return {
        {"load military trainer age", 0x2c30b5, {0x8b, 0x83, 0xb8, 0x6e, 0, 0, 0x8b, 0x88, 0xdc, 0, 0, 0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        std::move(trainer),
        {"load dock age", 0x2c3227, {0x8b, 0x83, 0xb8, 0x6e, 0, 0, 0x8b, 0x80, 0xdc, 0, 0, 0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        std::move(dock),
    };
}

inline std::vector<HookRequest> batch_plans(std::uint32_t limit) {
    constexpr auto feature = "ai_training_batch_limit";
    HookRequest batch{"cap affordable training batch", 0x2cbb9d, {0xb9, 7, 0, 0, 0},
                      HookKind::guard, nullptr, nullptr, feature, "ronmodbase"};
    if (limit != stock_batch_size) {
        batch.kind = HookKind::bytes;
        batch.replacement = batch.expected;
        std::memcpy(batch.replacement.data() + 1, &limit, sizeof(limit));
    }
    return {std::move(batch),
            {"compare with affordable quantity", 0x2cbba2, {0x3b, 0xc1, 0x0f, 0x4c, 0xc8},
             HookKind::guard, nullptr, nullptr, feature, "ronmodbase"}};
}

}
