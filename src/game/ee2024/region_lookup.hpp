#pragma once

#include "core/platform.hpp"
#include "hooks/manager.hpp"
#include <RoNFixes/world_region.h>

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace rf::region_lookup {
inline constexpr char feature[] = "clamped_region_lookup";
inline void* original{};
inline SRWLOCK diagnostics_lock = SRWLOCK_INIT;
inline RONModBaseRegionClampDiagnosticsV1 diagnostics{};

inline void read_diagnostics(RONModBaseRegionClampDiagnosticsV1& snapshot) noexcept {
    AcquireSRWLockShared(&diagnostics_lock);
    snapshot = diagnostics;
    ReleaseSRWLockShared(&diagnostics_lock);
}

template<class T>
T field(const void* world, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(world) + offset, sizeof(value));
    return value;
}

inline int __fastcall lookup(const void* world, void*, const int* x, const int* y) noexcept {
    // Closed worlds have no region grid. Zero is the game's unassigned region value.
    if (!world || !x || !y) return 0;
    const auto width = field<int>(world, 0x18);
    const auto height = field<int>(world, 0x1c);
    if (width <= 0 || height <= 0 || !field<const void*>(world, 0x134) || !field<const void*>(world, 0x138))
        return 0;

    const auto requested_x = *x;
    const auto requested_y = *y;
    const auto tile_x = std::clamp(requested_x, 0, width - 1);
    const auto tile_y = std::clamp(requested_y, 0, height - 1);
    using NativeLookup = int(__thiscall*)(const void*, const int*, const int*);
    const auto region = reinterpret_cast<NativeLookup>(original)(world, &tile_x, &tile_y);
    if (tile_x != requested_x || tile_y != requested_y) {
        AcquireSRWLockExclusive(&diagnostics_lock);
        diagnostics = {diagnostics.count + 1, requested_x, requested_y, tile_x, tile_y, width, height, region, 0};
        ReleaseSRWLockExclusive(&diagnostics_lock);
    }
    return region;
}

inline HookRequest plan() {
    return {"world_tile_region", 0x2b52e0, {0x55, 0x8b, 0xec, 0x8b, 0x45, 0x0c},
            HookKind::inline_hook, reinterpret_cast<void*>(lookup), &original, feature, "ronmodbase"};
}
}
