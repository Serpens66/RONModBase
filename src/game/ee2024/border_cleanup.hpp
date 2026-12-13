#pragma once

#include "hooks/manager.hpp"

#include <array>

namespace rf::border_cleanup {
inline constexpr char feature[] = "territory_border_cleanup";

std::array<HookRequest, 4> plans();
}
