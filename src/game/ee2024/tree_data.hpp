#pragma once

#include "hooks/manager.hpp"

#include <array>

namespace rf::tree_data {

struct Pair {
    std::uintptr_t high{};
    std::uintptr_t low{};
};

// Install this group together with the caller that owns detached sets.
std::array<HookRequest, 6> donor_load_plans(std::uintptr_t base);

// Exact name in the parsed tileset table. Missing or ambiguous names return zero.
std::uintptr_t find_tileset(std::uintptr_t base, std::wstring_view name) noexcept;

// Use only at the native graphics loading boundary, with the live tree render map initialized.
// A complete pair is returned to its caller, who must close it before the render map is retired.
Pair load_donor(std::uintptr_t base, std::uintptr_t graphics, std::uintptr_t tileset);
void close_donor(std::uintptr_t base, Pair& pair) noexcept;

}
