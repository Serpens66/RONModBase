#pragma once

#include "hooks/manager.hpp"

namespace rf::mountain_placement {
std::vector<HookRequest> plans(std::uintptr_t base);
void check(safetyhook::Context& context, std::uintptr_t world, std::uintptr_t quick_check) noexcept;
}
