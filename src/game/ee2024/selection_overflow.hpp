#pragma once

#include <RoNFixes/selection_orders.h>

#include "hooks/manager.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace rf::selection_overflow {
inline constexpr char feature[] = "selection_overflow";
inline constexpr unsigned maximum_supported_extra = RONMODBASE_SELECTION_OVERFLOW_MAX_EXTRA;

struct Member {
    int index{}, owner{};
    std::uint16_t uid{};
    std::uintptr_t object{};
    std::uint64_t generation{}, world_generation{};
};

// Storage is used on the game thread. Install it with an order adapter as one group.
std::vector<HookRequest> plans(std::uintptr_t base, unsigned maximum_extra = maximum_supported_extra);
void reset() noexcept;
std::uint64_t world_generation() noexcept;

bool contains(std::uintptr_t group, int index, int owner, int require_alive) noexcept;
// Copies live extra recipients in selection order and returns the number written.
std::size_t snapshot(std::uintptr_t group, std::span<Member> output) noexcept;
// Captures a live object in a tracked owner table even if it is outside the selection.
std::optional<Member> capture_identity(int owner, int index) noexcept;
bool is_live(const Member& member) noexcept;
}
