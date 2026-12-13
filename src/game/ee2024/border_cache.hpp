#pragma once

#include "hooks/manager.hpp"

#include <array>

namespace rf::border_cache {
inline constexpr char feature[] = "territory_border_cache";

std::array<HookRequest, 14> plans(std::uintptr_t base);
void enable_wide_morph() noexcept;
}
