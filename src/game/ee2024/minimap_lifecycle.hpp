#pragma once
#include "hooks/manager.hpp"

namespace rf::minimap_lifecycle {
inline constexpr std::uint32_t init_rva = 0x4d35f2;
HookRequest init_plan();
}
