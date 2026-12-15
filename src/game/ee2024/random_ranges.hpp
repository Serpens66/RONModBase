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

inline constexpr unsigned cbp_integer_rva = 0x639ea5;
inline constexpr unsigned float_rva = 0x639cf4;
inline constexpr unsigned script_float_rva = 0x5e18ba;
inline constexpr std::array<std::uint8_t, 49> stock_integer_tail{
    0x69,0x08,0x0d,0x66,0x19,0,0x2b,0xfb,0x81,0xc1,0x5f,0xf3,0x6e,0x3c,0x89,0x08,
    0x0f,0xb7,0xc1,0x0f,0xaf,0xc7,0xc1,0xe8,0x10,0x03,0xc3,0x8b,0x4d,0xf4,
    0x64,0x89,0x0d,0,0,0,0,0x59,0x5f,0x5e,0x5b,0x8b,0xe5,0x5d,0xc2,0x08,0,0xcc,0xcc
};
inline constexpr std::array<std::uint8_t, 49> cbp_integer_tail{
    0x69,0x08,0xcd,0x0d,0x01,0,0x2b,0xfb,0x81,0xc1,0x01,0,0,0,0x89,0x08,
    0x89,0xc8,0xc1,0xe8,0x10,0x0f,0xaf,0xc7,0xc1,0xe8,0x10,0x03,0xc3,0x8b,0x4d,0xf4,
    0x64,0x89,0x0d,0,0,0,0,0x59,0x5f,0x5e,0x5b,0x8b,0xe5,0x5d,0xc2,0x08,0
};
inline constexpr std::array<std::uint8_t, 11> stock_float{
    0x69,0x01,0x0d,0x66,0x19,0,0x05,0x5f,0xf3,0x6e,0x3c
};
inline constexpr std::array<std::uint8_t, 11> cbp_float{
    0x69,0x01,0xcd,0x0d,0x01,0,0x05,0x01,0,0,0
};

inline std::array<HookRequest, 3> cbp_alpha11_plans() {
    return {{
        // Upper-word scaling takes two more bytes than MOVZX AX. Keep the
        // full SEH epilogue in the span and use its two trailing padding bytes.
        {"cbp_integer_random", cbp_integer_rva, {stock_integer_tail.begin(), stock_integer_tail.end()},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase", {cbp_integer_tail.begin(), cbp_integer_tail.end()}},
        // These paths can draw from the same state as the integer method.
        {"cbp_float_random", float_rva, {stock_float.begin(), stock_float.end()},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase", {cbp_float.begin(), cbp_float.end()}},
        {"cbp_script_float_random", script_float_rva, {stock_float.begin(), stock_float.end()},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase", {cbp_float.begin(), cbp_float.end()}},
    }};
}

std::array<HookRequest, 2> weighted_region_choice_plans(std::uintptr_t image);
inline constexpr char wide_region_candidates_feature[] = "wide_region_candidates";
std::array<HookRequest, 4> wide_region_candidate_plans(std::uintptr_t image);

// Call only for the already validated EE 2024 image.
command_framing::Padding integer_mapping(std::uintptr_t image) noexcept;

// None means the live packet padding code does not match a supported rule.
command_framing::Padding network_padding(std::uintptr_t image) noexcept;

}
