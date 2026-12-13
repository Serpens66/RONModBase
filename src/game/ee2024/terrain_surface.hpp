#pragma once

#include "hooks/manager.hpp"

#include <array>

namespace rf::terrain_surface {
inline constexpr char feature[] = "rectangular_terrain_surface";

std::array<HookRequest, 14> plans(std::uintptr_t base);
}
