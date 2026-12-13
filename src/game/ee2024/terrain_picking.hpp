#pragma once

#include "hooks/manager.hpp"

#include <array>

namespace rf::terrain_picking {
inline constexpr char feature[] = "terrain_picking";

std::array<HookRequest, 11> plans(std::uintptr_t base);
}
