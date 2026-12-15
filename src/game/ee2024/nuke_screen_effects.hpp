#pragma once

#include "hooks/manager.hpp"

#include <array>

namespace rf::nuke_screen_effects {

std::array<HookRequest, 3> plans(std::uintptr_t base, bool visible_only);

}
