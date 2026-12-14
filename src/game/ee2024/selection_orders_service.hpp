#pragma once

#include "hooks/manager.hpp"

#include <cstdint>
#include <vector>

namespace rf::selection_orders_service {

// Game-thread service. The host must accept and publish this native group atomically.
std::vector<HookRequest> plans(std::uintptr_t base, unsigned maximum_extra);

}
