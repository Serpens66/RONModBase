#pragma once

#include "hooks/manager.hpp"

#include <array>

namespace rf::scenario_import {
std::array<HookRequest, 1> plans(std::uintptr_t base);
bool __stdcall check_read(const std::uint8_t* bytes, std::uint32_t count) noexcept;
}
