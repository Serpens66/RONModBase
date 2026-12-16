#pragma once

#include <RoNFixes/minimap_terrain.h>
#include "hooks/manager.hpp"

#include <array>
#include <span>

namespace rf::local_colored_pings {
std::array<HookRequest, 6> plans(std::uintptr_t base);
void attach(std::uintptr_t base) noexcept;
bool native_add_ready(std::uintptr_t base) noexcept;
bool colored_add_ready(std::uintptr_t base) noexcept;

// World close and accepted load reset the local epoch without adding state to saves.
std::uint64_t revision() noexcept;
void reset_transients() noexcept;
bool append(std::uintptr_t base, int owner, std::uint64_t expected_revision,
    const RONModBaseLocalColoredPingV1& point) noexcept;

// The caller supplies the verified local world, owner and in-bounds points.
bool replace(std::uintptr_t base, int owner, std::uint64_t revision,
    std::span<const RONModBaseLocalColoredPingV1> points) noexcept;
}
