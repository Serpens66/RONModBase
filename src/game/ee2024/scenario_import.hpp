#pragma once

#include "hooks/manager.hpp"

#include <array>

namespace rf::scenario_import {
std::array<HookRequest, 2> plans(std::uintptr_t base);
}
