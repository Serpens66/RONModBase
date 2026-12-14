#pragma once

#include "hooks/manager.hpp"

#include <array>
#include <cstdint>

namespace rf::selection_build_capture {

struct Observer {
    void (*seal)(std::uintptr_t package) noexcept{};
    std::uint64_t (*begin)(std::uintptr_t package, const std::uint8_t* payload) noexcept{};
    void (*success)(std::uint64_t ticket, int slot, int owner, int queue) noexcept{};
    void (*end)(std::uint64_t ticket) noexcept{};
    void (*finish)(std::uintptr_t package) noexcept{};
};

// The observer runs synchronously on the game thread. The plans have one owner.
std::array<HookRequest, 5> plans(std::uintptr_t base, Observer observer);

}
