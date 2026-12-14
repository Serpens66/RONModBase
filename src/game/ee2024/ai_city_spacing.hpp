#pragma once

#include "hooks/manager.hpp"

#include <array>
#include <cstring>
#include <limits>

namespace rf::ai_city_spacing {

inline constexpr std::uint32_t constants_slot_rva = 0x8061e4;
inline constexpr std::uint32_t leaders_rva = 0xa3a390;
inline constexpr std::uint32_t leader_stride = 0x6eec;
inline constexpr std::uint32_t human_flag = 4;
inline constexpr std::uint32_t stock_per_mille = 1000;
inline constexpr std::uint32_t maximum_per_mille = 65535;

// Bound at host startup, before the placement path can execute.
inline std::uintptr_t image{};
inline std::uint32_t per_mille = stock_per_mille;

inline void scale_distance(safetyhook::Context& context) noexcept {
    const auto player = *reinterpret_cast<const std::uint32_t*>(context.ebp + 0x18);
    if (!image || player >= 8) return;
    const auto leader = image + leaders_rva + player * leader_stride;
    if (*reinterpret_cast<const std::uint32_t*>(leader) & human_flag) return;

    const auto distance = static_cast<std::int32_t>(context.eax);
    const auto scaled = static_cast<std::int64_t>(distance) * per_mille / stock_per_mille;
    if (scaled >= std::numeric_limits<std::int32_t>::min() && scaled <= std::numeric_limits<std::int32_t>::max())
        context.eax = static_cast<std::uint32_t>(scaled);
}

inline std::array<HookRequest, 2> plans(std::uintptr_t base, std::uint32_t factor) {
    constexpr auto feature = "ai_city_spacing";
    HookRequest read{"load city spacing from constants", 0x2378fa,
                     {0xa1, 0, 0, 0, 0, 0x8b, 0x80, 0x38, 0x01, 0, 0},
                     HookKind::guard, nullptr, nullptr, feature, "ronmodbase"};
    const auto slot = static_cast<std::uint32_t>(base + constants_slot_rva);
    std::memcpy(read.expected.data() + 1, &slot, sizeof(slot));
    HookRequest use{"store city spacing before region relaxation", 0x237905,
                    {0x89, 0x45, 0xf8, 0x69, 0x45, 0x18, 0x76, 0x37, 0, 0},
                    HookKind::guard, nullptr, nullptr, feature, "ronmodbase"};
    if (factor != stock_per_mille) {
        use.kind = HookKind::mid_hook;
        use.destination = reinterpret_cast<void*>(scale_distance);
    }
    return {std::move(read), std::move(use)};
}

}
