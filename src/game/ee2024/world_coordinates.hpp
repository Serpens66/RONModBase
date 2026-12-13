#pragma once

#include "hooks/manager.hpp"

#include <array>

namespace rf::world_coordinates {
inline constexpr char feature[] = "world_coordinate_capacity";

std::array<HookRequest, 2> plans(std::uintptr_t base);
void attach(unsigned minimum_entries_per_side) noexcept;
unsigned live_capacity(std::uintptr_t base) noexcept;
}
