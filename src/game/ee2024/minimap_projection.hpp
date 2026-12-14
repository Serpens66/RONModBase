#pragma once
#include "hooks/manager.hpp"

#include <array>

namespace rf::minimap_projection {
inline constexpr char feature[] = "minimap_zoom_projection";
std::array<HookRequest, 2> plans(std::uintptr_t base);
}
