#pragma once

#include "hooks/manager.hpp"

namespace rf::mining_cache {
inline constexpr char feature[] = "mining_nearest_geography";

inline std::vector<HookRequest> plans() {
    // Keep the serialized cache layout and use the original full-width search.
    return {
        {"find_gather_nearest", 0x23be5d, {0x0f, 0xbe, 0x50, 0x1c, 0x0f, 0xbe, 0x48, 0x1d},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase", {0x83, 0xca, 0xff, 0x90, 0x83, 0xc9, 0xff, 0x90}},
        {"calculate_gather_nearest", 0x23a5bc, {0x0f, 0xbe, 0x42, 0x1c, 0x85, 0xc0, 0x7d, 0x0b},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase", {0xe9, 0x3d, 0x00, 0x00, 0x00, 0x90, 0x90, 0x90}},
    };
}
}
