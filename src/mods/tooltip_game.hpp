#pragma once

#include "core/module.hpp"

namespace rf {
class TooltipValues;

namespace tooltip_game {
std::vector<HookRequest> hooks(std::uintptr_t image);
void publish(const TooltipValues& values) noexcept;
void reload_bindings(const char* language) noexcept;
}
}
