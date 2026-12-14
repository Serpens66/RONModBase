#pragma once
#include "hooks/manager.hpp"

#include <array>

namespace rf::minimap_zoom {
inline constexpr char feature[] = "minimap_zoom";
std::array<HookRequest, 7> plans(std::uintptr_t base, unsigned maximum_zoom);
}
