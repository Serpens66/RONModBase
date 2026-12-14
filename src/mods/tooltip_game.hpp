#pragma once

#include "core/module.hpp"
#include <string_view>

namespace rf {
class TooltipValues;

namespace tooltip_game {
std::vector<HookRequest> hooks(std::uintptr_t image);
void publish(const TooltipValues& values) noexcept;
void reload_bindings(const char* language) noexcept;
bool has_values(std::wstring_view key) noexcept;
void with_values(std::wstring_view key, bool native_parse, void* context, void (*parse)(void*));
}
}
