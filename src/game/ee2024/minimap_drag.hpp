#pragma once

#include "hooks/manager.hpp"

#include <array>

namespace rf::minimap_drag {
inline constexpr char feature[] = "minimap_drag_center";

std::array<HookRequest, 1> plans(std::uintptr_t base);
}
