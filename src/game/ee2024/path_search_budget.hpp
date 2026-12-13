#pragma once

#include "hooks/manager.hpp"

#include <array>

namespace rf::path_search_budget {
inline constexpr char feature[] = "path_search_budget";

std::array<HookRequest, 6> plans(std::uintptr_t base);
void attach(unsigned block_multiplier, unsigned tile_multiplier) noexcept;
}
