#pragma once
#include "hooks/manager.hpp"

#include <array>

namespace rf::selection_render {
using Membership = bool (*)(std::uintptr_t group, int object, int leader, int require_alive) noexcept;
std::array<HookRequest, 14> plans(std::uintptr_t base, Membership additional_member);
}
