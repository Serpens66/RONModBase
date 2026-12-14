#pragma once

#include "hooks/manager.hpp"

#include <array>

namespace rf::smoke_underlay {

std::array<HookRequest, 3> plans(std::uintptr_t base);

}
