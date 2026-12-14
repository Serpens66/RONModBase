#pragma once
#include "hooks/manager.hpp"

#include <array>

namespace rf::minimap_selection {
inline constexpr char feature[] = "minimap_box_selection";
std::array<HookRequest, 6> plans(std::uintptr_t base);
bool box_active(std::uintptr_t map) noexcept;
void cancel(std::uintptr_t map) noexcept;
}
