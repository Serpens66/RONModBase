#pragma once

#include "hooks/manager.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace rf::selection_orders_service {

// Game-thread service. The host must accept and publish this native group atomically.
std::vector<HookRequest> plans(std::uintptr_t base, unsigned maximum_extra, bool reserve_turn_sites = true);
// Reserve once for every consumer of the same two native calls.
std::array<HookRequest, 2> turn_plans(std::uintptr_t base);

}
