#pragma once

#include "hooks/manager.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace rf::boat_collision {
struct Rule {
    std::uint32_t type;
    std::uint32_t behavior;
    std::string_view owner{};
};

std::array<HookRequest, 2> plans(std::uintptr_t base);
void attach(std::span<const Rule> rules) noexcept;
}
