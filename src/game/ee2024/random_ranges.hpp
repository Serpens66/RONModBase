#pragma once

#include "hooks/manager.hpp"
#include <array>

namespace rf::random_ranges {
inline constexpr char feature[] = "integer_random_mapping";

inline std::array<HookRequest, 2> mixed_multiply_high_plans() {
    return {{
        // Skip the old wide-range diagnostic and keep native bound ordering and state advancement.
        {"integer_random_range_check", 0x639da3, {0x81, 0xfb, 0xff, 0xff, 0x00, 0x00},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase", {0xe9, 0xdb, 0x00, 0x00, 0x00, 0x90}},
        // ECX holds the advanced seed, EDI the width and EBX the lower bound.
        // Return through the other native epilogue at 0x639e89 to fit the multiply and add.
        {"integer_random_scale", 0x639eb5, {0x0f, 0xb7, 0xc1, 0x0f, 0xaf, 0xc7, 0xc1, 0xe8, 0x10,
                                          0x03, 0xc3, 0x8b, 0x4d, 0xf4},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0x8b, 0xc1, 0xc1, 0xe8, 0x10, 0x33, 0xc1, 0xf7, 0xe7, 0x8d, 0x04, 0x1a, 0xeb, 0xc6}},
    }};
}
}
