#include "game/ee2024/minimap_projection.hpp"

#include <cmath>
#include <cstring>
#include <limits>

namespace rf::minimap_projection {
namespace {
constexpr std::uintptr_t active_camera_rva = 0xa335a8;
constexpr std::uintptr_t current_map_rva = 0xa399ac;
constexpr std::size_t camera_offset = 0x808;
std::uintptr_t image;

template <class T = std::uintptr_t>
T read(std::uintptr_t address, std::size_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof value);
    return value;
}

bool project(std::uintptr_t map, int px, int py, int& x, int& y) noexcept {
    if (!map || map != read(image + current_map_rva)) return false;
    const auto camera = map + camera_offset;
    if (camera != read(image + active_camera_rva)) return false;
    const auto level = read<unsigned>(camera, 0x294);
    if (level >= 7) return false;
    const auto stock_distance = read<float>(camera, 0x320 + level * sizeof(float));
    const auto distance = read<float>(camera, 0x2f0);
    if (!(distance > 0 && distance < stock_distance && std::isfinite(stock_distance))) return false;

    const auto width = read<int>(map, 0x274);
    const auto height = read<int>(map, 0x278);
    if (width <= 0 || height <= 0) return false;
    const auto matrix = read<std::array<float, 16>>(camera, 0x240);
    // Invert the rendered homogeneous transform on the world plane Z=0.
    const auto nx = 2.0 * px / width - 1.0;
    const auto ny = 1.0 - 2.0 * py / height;
    const auto a = matrix[0] - nx * matrix[3];
    const auto b = matrix[4] - nx * matrix[7];
    const auto c = matrix[1] - ny * matrix[3];
    const auto d = matrix[5] - ny * matrix[7];
    const auto e = nx * matrix[15] - matrix[12];
    const auto f = ny * matrix[15] - matrix[13];
    const auto determinant = a * d - b * c;
    if (!std::isfinite(determinant) || determinant == 0) return false;
    const auto world_x = (e * d - b * f) / determinant;
    const auto world_y = (a * f - e * c) / determinant;
    const auto w = world_x * matrix[3] + world_y * matrix[7] + matrix[15];
    const auto fits_coord = [](double value) {
        value = std::trunc(value);
        return value >= std::numeric_limits<int>::min() && value <= std::numeric_limits<int>::max();
    };
    if (!std::isfinite(w) || w == 0 || !fits_coord(world_x) || !fits_coord(world_y)) return false;
    x = static_cast<int>(world_x);
    y = static_cast<int>(world_y);
    return true;
}

void replace_xy(const safetyhook::Context& context, int* x, int* y) noexcept {
    int world_x, world_y;
    if (x && y && project(context.esi, read<int>(context.ebp - 8), read<int>(context.ebp - 4), world_x, world_y)) {
        *x = world_x;
        *y = world_y;
    }
}

void after_getter_projection(safetyhook::Context& context) noexcept {
    // Keep the native draw point and the subsequent pixel acceptance call.
    replace_xy(context, read<int*>(context.ebp, 8), read<int*>(context.ebp, 12));
}

void after_camera_projection(safetyhook::Context& context) noexcept {
    replace_xy(context, reinterpret_cast<int*>(context.ebp - 12), reinterpret_cast<int*>(context.ebp - 16));
}
}

std::array<HookRequest, 2> plans(std::uintptr_t base) {
    image = base;
    std::vector<std::uint8_t> expected{0xa1, 0, 0, 0, 0};
    const auto active_camera_slot = static_cast<std::uint32_t>(base + active_camera_rva);
    std::memcpy(expected.data() + 1, &active_camera_slot, sizeof active_camera_slot);
    return {{
        {"minimap_getter_projection", 0x4d2706, expected, HookKind::mid_hook,
         reinterpret_cast<void*>(after_getter_projection), nullptr, feature, "ronmodbase"},
        {"minimap_camera_projection", 0x4d2c15, std::move(expected), HookKind::mid_hook,
         reinterpret_cast<void*>(after_camera_projection), nullptr, feature, "ronmodbase"},
    }};
}
}
