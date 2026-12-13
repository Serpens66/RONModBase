#pragma once

#include "hooks/manager.hpp"

namespace rf::border_morph {
inline constexpr char feature[] = "territory_border_morph";

std::vector<HookRequest> plans(std::uintptr_t base);
bool world_ready_for_morph() noexcept;
}
