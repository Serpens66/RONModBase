#pragma once

#include "hooks/manager.hpp"

#include <array>
#include <span>

namespace rf::world_layout {

struct Position {
    int x;
    int y;
};

struct Layout {
    int width;
    int height;
    std::span<const Position> starts;
    // Row-major region IDs. Zero retains the native cleared tile.
    std::span<const std::uint8_t> regions;
};

// Install with the map-generator adapter. This bypass is scoped to the
// publisher's Map::point calls on the current thread and map object.
std::array<HookRequest, 3> plans(std::uintptr_t base);

// Call at the generator's cleared-world boundary. A refusal leaves the native
// world unchanged. Seed selection and the generator continuation belong to the caller.
bool publish(std::uintptr_t base, void* map, void* world, const Layout& layout);

}
