#pragma once

#include "command_framing.hpp"

#include <array>

namespace rf::random_ranges {
inline constexpr char feature[] = "integer_random_mapping";

inline constexpr unsigned check_rva = 0x639da3;
inline constexpr unsigned scale_rva = 0x639eb5;
inline constexpr std::array<std::uint8_t, 6> stock_check{0x81, 0xfb, 0xff, 0xff, 0x00, 0x00};
inline constexpr std::array<std::uint8_t, 6> mixed_check{0xe9, 0xdb, 0x00, 0x00, 0x00, 0x90};
inline constexpr std::array<std::uint8_t, 14> stock_scale{
    0x0f, 0xb7, 0xc1, 0x0f, 0xaf, 0xc7, 0xc1, 0xe8, 0x10, 0x03, 0xc3, 0x8b, 0x4d, 0xf4
};
inline constexpr std::array<std::uint8_t, 14> mixed_scale{
    0x8b, 0xc1, 0xc1, 0xe8, 0x10, 0x33, 0xc1, 0xf7, 0xe7, 0x8d, 0x04, 0x1a, 0xeb, 0xc6
};

inline std::array<HookRequest, 2> mixed_multiply_high_plans() {
    return {{
        // Skip the old wide-range diagnostic and keep native bound ordering and state advancement.
        {"integer_random_range_check", check_rva, {stock_check.begin(), stock_check.end()},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase", {mixed_check.begin(), mixed_check.end()}},
        // ECX holds the advanced seed, EDI the width and EBX the lower bound.
        // Return through the other native epilogue at 0x639e89 to fit the multiply and add.
        {"integer_random_scale", scale_rva, {stock_scale.begin(), stock_scale.end()},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase", {mixed_scale.begin(), mixed_scale.end()}},
    }};
}

// Call only for the already validated EE 2024 image.
command_framing::Padding integer_mapping(std::uintptr_t image) noexcept;

// None means the live packet padding code matches neither supported rule.
command_framing::Padding network_padding(std::uintptr_t image) noexcept;

}
