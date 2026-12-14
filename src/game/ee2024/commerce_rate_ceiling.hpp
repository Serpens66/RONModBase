#pragma once

#include "hooks/manager.hpp"

#include <array>
#include <cstring>

namespace rf::commerce_rate_ceiling {

inline constexpr std::uint32_t stock = 999;
inline constexpr std::uint32_t maximum = 9999;

inline std::array<HookRequest, 9> plans(std::uint32_t ceiling) {
    constexpr auto feature = "commerce_rate_ceiling";
    // The full instructions are guarded. Only their trailing four-byte operands vary.
    const auto patch = [ceiling](const char* name, std::uint32_t rva, std::vector<std::uint8_t> expected,
                                 std::uint32_t operand) {
        HookRequest result{name, rva, std::move(expected), HookKind::guard, nullptr, nullptr, feature, "ronmodbase"};
        if (ceiling != stock) {
            result.kind = HookKind::bytes;
            result.replacement = result.expected;
            std::memcpy(result.replacement.data() + result.replacement.size() - sizeof(operand), &operand, sizeof(operand));
        }
        return result;
    };
    const auto fixed_point = ceiling * 16;
    const auto encrypted = ceiling ^ 0x1281;
    return {{
        patch("gather_cap_marker", 0x2ce5ff, {0x3d, 0x70, 0x3e, 0, 0}, fixed_point),
        patch("gather_dutch_ceiling", 0x2ce706, {0xb8, 0x70, 0x3e, 0, 0}, fixed_point),
        patch("base_knowledge_ceiling", 0x2ce92c, {0xc7, 0x40, 0x3c, 0x66, 0x11, 0, 0}, encrypted),
        patch("commerce_limit_compare", 0x2cee2f, {0x3d, 0xe7, 0x03, 0, 0}, ceiling),
        patch("commerce_limit_value", 0x2cee34, {0xba, 0xe7, 0x03, 0, 0}, ceiling),
        patch("virtual_reality_ceiling", 0x2cee5e, {0xc7, 0x44, 0x98, 0x30, 0x66, 0x11, 0, 0}, encrypted),
        patch("dutch_tooltip_interest_ceiling", 0x32a802, {0xb9, 0x70, 0x3e, 0, 0}, fixed_point),
        patch("dutch_tooltip_rate_ceiling", 0x32a816, {0xb9, 0x70, 0x3e, 0, 0}, fixed_point),
        patch("resource_bar_cap_ceiling", 0x41938c, {0xbb, 0x70, 0x3e, 0, 0}, fixed_point),
    }};
}

}
