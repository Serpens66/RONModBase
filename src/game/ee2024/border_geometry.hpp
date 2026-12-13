#pragma once

#include "hooks/manager.hpp"

#include <array>

namespace rf::border_geometry {
inline constexpr char feature[] = "territory_border_geometry";

std::array<HookRequest, 18> plans(std::uintptr_t base);
void enable_wide_morph() noexcept;
}
