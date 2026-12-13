#include "game/ee2024/terrain_picking.hpp"

#include "game/ee2024/world_coordinates.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

namespace rf::terrain_picking {
namespace {
constexpr std::uintptr_t world_rva = 0x8061d0;
constexpr std::uintptr_t divider_rva = 0x8ae5fc;
constexpr std::uintptr_t ray_scale_rva = 0x721764;
constexpr unsigned subdivisions = 4;
constexpr auto tile_size = 768;
constexpr auto projection_min = -40 * tile_size;
constexpr auto stock_projection_max = 140 * tile_size;
// The 495-tile release profile still returns the z38 bound of 512 tiles.
constexpr auto projection_margin = 17;
std::uintptr_t image;

struct WorldSize { unsigned width, height; };

template <class T>
T read(std::uintptr_t address, std::ptrdiff_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof(value));
    return value;
}

void write_local(std::uintptr_t frame, std::ptrdiff_t offset, int value) noexcept {
    std::memcpy(reinterpret_cast<void*>(frame + offset), &value, sizeof(value));
}

WorldSize world_size(std::uintptr_t world) noexcept {
    if (!world) return {};
    const auto width = read<unsigned>(world);
    const auto height = read<unsigned>(world, 4);
    constexpr auto max_axis = (std::numeric_limits<int>::max() / tile_size) - projection_margin;
    if (!width || !height || width > max_axis || height > max_axis ||
        width * subdivisions != read<unsigned>(world, 0x18) ||
        height * subdivisions != read<unsigned>(world, 0x1c)) return {};
    return {width, height};
}

bool divider_contains(int x, int y, unsigned shift) noexcept {
    const auto size = static_cast<std::int64_t>(world_coordinates::live_capacity(image));
    const auto tx = x >> shift;
    const auto ty = y >> shift;
    return size && tx >= -size && tx < size && ty >= -size && ty < size;
}

void check_water_projection(safetyhook::Context& context) noexcept {
    const auto world = context.edi;
    const auto size = world_size(world);
    const auto x = static_cast<int>(context.ecx);
    const auto y = static_cast<int>(context.eax);
    // The native water test indexes WData and the divider before the land search.
    if (!size.width || !read<std::uintptr_t>(world, 0x134) || !divider_contains(x, y, 8))
        context.eip = image + 0x474944;
}

int bound_projection(int coord, unsigned axis) noexcept {
    const auto upper = std::max(stock_projection_max, (static_cast<int>(axis) + projection_margin) * tile_size);
    return std::clamp(coord, projection_min, upper);
}

void bound_land_projection(safetyhook::Context& context) noexcept {
    const auto size = world_size(context.edi);
    const auto x = bound_projection(static_cast<int>(context.edx), size.width);
    const auto y = bound_projection(static_cast<int>(context.ecx), size.height);
    write_local(context.ebp, -0x10, x);
    write_local(context.ebp, -0x14, y);
    context.edx = x;
    context.ecx = y;
    // Retain the native no-hit return if the table cannot serve either probe.
    context.eip = image + (size.width && divider_contains(x, y, 6) ? 0x4749d7 : 0x474b26);
}

void check_ray_height(safetyhook::Context& context) noexcept {
    const auto world = read<std::uintptr_t>(image, world_rva);
    const auto size = world_size(world);
    const auto terrain = read<std::uintptr_t>(context.ebp, -4);
    const auto y = context.eax;
    context.eip = image + 0x4672e6;
    if (!terrain || y >= size.height * subdivisions || !read<std::uintptr_t>(terrain, 0x4a4)) return;

    // X is already checked by the original code. EBX indexes the next row,
    // so the last vertex the native triangles read is EBX + 1.
    const auto count = read<int>(terrain, 0x498);
    const auto next_row = static_cast<std::uint64_t>(size.width * subdivisions + 1) * (y + 1) + context.ecx;
    if (count > 0 && read<int>(terrain, 0x49c) >= count &&
        next_row == context.ebx && next_row + 1 < static_cast<unsigned>(count)) {
        context.eip = image + 0x467102;
    }
}
}

std::array<HookRequest, 11> plans(std::uintptr_t base) {
    image = base;
    std::vector<std::uint8_t> land_entry{0x8b,0x35,0,0,0,0};
    const auto divider = base + divider_rva;
    std::memcpy(land_entry.data() + 2, &divider, sizeof divider);
    std::vector<std::uint8_t> ray_resume{0xf3,0x0f,0x10,0x05,0,0,0,0};
    const auto scale = base + ray_scale_rva;
    std::memcpy(ray_resume.data() + 4, &scale, sizeof scale);
    return {{
        {"terrain_pick_water_projection", 0x4748a1, {0x85,0xc9,0x0f,0x88,0x9b,0,0,0},
         HookKind::mid_hook, reinterpret_cast<void*>(check_water_projection), nullptr, feature, "ronmodbase"},
        {"terrain_pick_land_projection", 0x474976,
         {0x89,0x55,0xf0,0x8d,0x82,0x00,0x78,0x00,0x00,0x89,0x4d,0xec,0x3d,0x00,0x1c,0x02,0x00,
          0x77,0x10,0x81,0xf9,0x00,0x88,0xff,0xff,0x7c,0x08,0x81,0xf9,0x00,0xa4,0x01,0x00,0x7e,0x3e,
          0x81,0xfa,0x00,0x88,0xff,0xff,0x7e,0x0f,0x81,0xfa,0x00,0xa4,0x01,0x00,0x7c,0x0c,0xba,
          0x00,0xa4,0x01,0x00,0xeb,0x05,0xba,0x00,0x88,0xff,0xff,0x89,0x55,0xf0,0x81,0xf9,0x00,0x88,
          0xff,0xff,0x7e,0x0f,0x81,0xf9,0x00,0xa4,0x01,0x00,0x7c,0x0c,0xb9,0x00,0xa4,0x01,0x00,
          0xeb,0x05,0xb9,0x00,0x88,0xff,0xff,0x89,0x4d,0xec},
         HookKind::mid_hook, reinterpret_cast<void*>(bound_land_projection), nullptr, feature, "ronmodbase"},
        {"terrain_pick_ray_height", 0x4670fa, {0x3b,0xc6,0x0f,0x8f,0xe4,0x01,0,0},
         HookKind::mid_hook, reinterpret_cast<void*>(check_ray_height), nullptr, feature, "ronmodbase"},
        {"terrain_pick_entry", 0x474840, {0x55,0x8b,0xec,0x83,0xec,0x1c},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"terrain_pick_land_entry", 0x474944, std::move(land_entry),
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"terrain_pick_land_search", 0x4749d7, {0x8b,0xc1,0xc7,0x45,0xf4,0xff,0xff,0xff,0xff},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"terrain_pick_ray_first_call", 0x474a72, {0xe8,0x39,0x26,0xff,0xff},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"terrain_pick_ray_second_call", 0x474b0a, {0xe8,0xa1,0x25,0xff,0xff},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"terrain_pick_projection_fallback", 0x474b26, {0x8b,0x45,0x10,0x8b,0x4d,0xf0,0x89,0x08,0x8b,0x45,0x14,0x8b,0x4d,0xec,0x89,0x08},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"terrain_pick_ray_resume", 0x467102, std::move(ray_resume),
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"terrain_pick_ray_outside", 0x4672e6, {0x8b,0x45,0x18,0xc7,0x00,0xff,0xff,0xff,0xff},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}
}
