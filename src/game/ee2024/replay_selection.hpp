#pragma once

#include "hooks/manager.hpp"

namespace rf::replay_selection {
std::vector<HookRequest> plans(std::uintptr_t base);
}
