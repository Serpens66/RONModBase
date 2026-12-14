#pragma once

#include "hooks/manager.hpp"

#include <cstdint>
#include <cstring>

namespace rf::gather_edge_refresh {
inline constexpr char feature[] = "gather_edge_refresh";
inline constexpr std::uintptr_t native_refresh = 0x2b0240;

inline HookRequest plan() {
    return {"read_native_gather_edge_refresh", static_cast<std::uint32_t>(native_refresh),
            {0x55,0x8b,0xec,0x83,0xec,0x18}, HookKind::guard, nullptr, nullptr, feature, "ronmodbase"};
}

template<class T>
T read(const void* ptr, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(ptr) + offset, sizeof(value));
    return value;
}

inline void on_frame(std::uintptr_t base, const void* world, int width, int height,
                     std::int32_t frame, std::uint32_t interval) noexcept {
    if (!interval || frame < 0 || static_cast<std::uint32_t>(frame) % interval || !world) return;
    if (*reinterpret_cast<const void* const*>(base + 0x8061d0) != world ||
        !*reinterpret_cast<const void* const*>(base + 0xa85f64)) return;

    const auto tile_width = read<int>(world, 0x18);
    const auto tile_height = read<int>(world, 0x1c);
    const auto tile_count = read<int>(world, 0x20);
    if (tile_width != 4LL * width || tile_height != 4LL * height ||
        tile_count != static_cast<std::int64_t>(tile_width) * tile_height ||
        !read<const void*>(world, 0x138)) return;

    // The native routine ORs existing tile flags. Both the flags and the
    // simulation frame are part of the native save, so there is no timer state.
    reinterpret_cast<void(__thiscall*)(void*)>(base + native_refresh)(const_cast<void*>(world));
}
}
