#pragma once

#include "selection_overflow.hpp"

#include <array>
#include <span>

namespace rf::selection_spell {

std::uintptr_t loaded_rule(std::uintptr_t base, int type) noexcept;
bool independent_ability(std::uintptr_t base, int type) noexcept;

// Both callers use the sign of the native object index. The fallback runs on the game thread.
using Snapshot = std::size_t (*)(std::uintptr_t group, std::span<selection_overflow::Member>) noexcept;
std::array<HookRequest, 2> plans(std::uintptr_t base, Snapshot snapshot = selection_overflow::snapshot);

}
