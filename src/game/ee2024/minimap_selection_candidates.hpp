#pragma once

#include <cstdint>

namespace rf::minimap_selection {
struct Point {
    int x, y;
};

// Called on the game UI thread with the WorldMap used by the completed gesture.
void select_units(std::uintptr_t base, std::uintptr_t map, Point from, Point to);
}
