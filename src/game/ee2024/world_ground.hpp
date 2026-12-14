#pragma once

#include "hooks/manager.hpp"

#include <array>

namespace rf::world_ground {

std::array<HookRequest, 4> coast_plans(std::uintptr_t base);
HookRequest river_plan(std::uintptr_t base);
HookRequest beach_plan(std::uintptr_t base);
HookRequest footprint_plan(std::uintptr_t base);

}
