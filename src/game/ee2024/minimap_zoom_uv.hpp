#pragma once

#include <cstdint>

namespace rf::minimap_zoom {
// Call immediately before a native minimap layer draws, with the zoomed camera active.
// Dimensions are in tiles, and an invalid snapshot leaves the layer's native UVs in place.
void remap_uv(std::uintptr_t map, int world_width, int world_height) noexcept;
}
