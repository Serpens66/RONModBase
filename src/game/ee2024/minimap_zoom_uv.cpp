#include "game/ee2024/minimap_zoom_uv.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>

namespace rf::minimap_zoom {
namespace {
constexpr int world_units_per_tile = 768;

struct ScreenVertex {
    float x, y, z, w;
};

struct TexCoord {
    float u, v;
    bool operator==(const TexCoord&) const = default;
};

constexpr std::array<int, 6> corner_indices{0, 1, 2, 0, 2, 3};

template <class T = std::uintptr_t>
T read(std::uintptr_t address, std::size_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof value);
    return value;
}

double turn(const ScreenVertex& start, const ScreenVertex& middle, const ScreenVertex& end) noexcept {
    const auto first_x = static_cast<double>(middle.x) - start.x;
    const auto first_y = static_cast<double>(middle.y) - start.y;
    const auto second_x = static_cast<double>(end.x) - middle.x;
    const auto second_y = static_cast<double>(end.y) - middle.y;
    return first_x * second_y - first_y * second_x;
}
}

void remap_uv(std::uintptr_t map, int world_width, int world_height) noexcept {
    if (!map || world_width <= 0 || world_height <= 0) return;

    const auto width = read<int>(map, 0x274);
    const auto height = read<int>(map, 0x278);
    if (width <= 0 || height <= 0) return;

    const auto camera = map + 0x808;
    if (!read<int>(camera, 0x280)) return;
    const auto matrix = read<std::array<float, 16>>(camera, 0x240);
    const double w = matrix[15];
    // The existing screen-space triangles interpolate UVs affinely.
    if (matrix[3] != 0 || matrix[7] != 0 || !std::isfinite(w) || w == 0) return;
    const auto diagonal = static_cast<double>(matrix[0]) * matrix[5];
    const auto opposite_diagonal = static_cast<double>(matrix[4]) * matrix[1];
    const auto determinant = diagonal - opposite_diagonal;
    const auto roundoff = std::numeric_limits<float>::epsilon() *
        (std::abs(diagonal) + std::abs(opposite_diagonal));
    if (!std::isfinite(determinant) || std::abs(determinant) <= roundoff) return;

    // These are the local quad and the six UVs that the current native layer just wrote.
    if (read<int>(map, 0xba0) != 4 || read<int>(map, 0xba4) < 4 ||
        read<int>(map, 0xbe0) != 6 || read<int>(map, 0xbe4) < 6) return;
    const auto vertices = read(map, 0xbac);
    const auto texture = read(map, 0xbec);
    if (!vertices || !texture) return;

    const auto native_uv = read<std::array<TexCoord, 6>>(texture);
    const auto u_max = native_uv[1].u;
    const auto v_max = native_uv[2].v;
    if (!(u_max > 0 && u_max <= 1 && v_max > 0 && v_max <= 1)) return;
    const std::array<TexCoord, 6> native_rectangle{{
        {0, 0}, {u_max, 0}, {u_max, v_max}, {0, 0}, {u_max, v_max}, {0, v_max},
    }};
    if (native_uv != native_rectangle) return;

    const auto quad = read<std::array<ScreenVertex, 4>>(vertices);
    const auto first_turn = turn(quad[0], quad[1], quad[2]);
    const double world_x_extent = static_cast<double>(world_width) * world_units_per_tile;
    const double world_y_extent = static_cast<double>(world_height) * world_units_per_tile;
    // Keep an exact endpoint away from a wrapping sampler. Focus normally keeps the crop inside.
    const auto u_edge = std::nextafter(u_max, 0.0f);
    const auto v_edge = std::nextafter(v_max, 0.0f);
    std::array<TexCoord, 4> corners;
    for (std::size_t i = 0; i < quad.size(); ++i) {
        const auto corner_turn = turn(quad[i], quad[(i + 1) % quad.size()], quad[(i + 2) % quad.size()]);
        if (!(corner_turn * first_turn > 0) || !std::isfinite(corner_turn)) return;

        const auto nx = 2.0 * quad[i].x / width - 1.0;
        const auto ny = 1.0 - 2.0 * quad[i].y / height;
        const auto rx = nx * w - matrix[12];
        const auto ry = ny * w - matrix[13];
        const auto x = (rx * matrix[5] - matrix[4] * ry) / determinant / world_x_extent;
        const auto y = (matrix[0] * ry - rx * matrix[1]) / determinant / world_y_extent;
        if (!std::isfinite(x) || !std::isfinite(y)) return;

        corners[i] = {
            std::clamp(static_cast<float>(std::clamp(x, 0.0, 1.0) * u_max), 0.0f, u_edge),
            std::clamp(static_cast<float>(std::clamp(y, 0.0, 1.0) * v_max), 0.0f, v_edge),
        };
    }

    std::array<TexCoord, 6> result;
    for (std::size_t i = 0; i < result.size(); ++i) result[i] = corners[corner_indices[i]];
    std::memcpy(reinterpret_cast<void*>(texture), result.data(), sizeof result);
}
}
