#include "game/ee2024/terrain_surface.hpp"

#include <cstring>
#include <limits>

namespace rf::terrain_surface {
namespace {
constexpr std::uintptr_t world_rva = 0x8061d0;
constexpr std::uintptr_t terrain_rva = 0x806218;
constexpr std::uintptr_t row_size_rva = 0x8be570;
constexpr unsigned subdivisions = 4;
constexpr int cell_size = 192;
constexpr int tile_size = subdivisions * cell_size;
std::uintptr_t image;

struct WorldSize { unsigned width, height, columns, rows; };
struct PassArrays { std::size_t count, storage; };
constexpr PassArrays normals{0x3e8, 0x3f4};
constexpr PassArrays colors{0x404, 0x410};
constexpr PassArrays texture_uv{0x420, 0x42c};
constexpr PassArrays tangents{0x458, 0x464};

template <class T>
T read(std::uintptr_t address, std::ptrdiff_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof(value));
    return value;
}

void write_local(std::uintptr_t frame, std::ptrdiff_t offset, std::uint32_t value) noexcept {
    std::memcpy(reinterpret_cast<void*>(frame + offset), &value, sizeof(value));
}

WorldSize world_size() noexcept {
    const auto world = read<std::uintptr_t>(image, world_rva);
    if (!world) return {};
    return {read<unsigned>(world), read<unsigned>(world, 4), read<unsigned>(world, 0x18), read<unsigned>(world, 0x1c)};
}

unsigned grid_size(const WorldSize& world, std::uintptr_t terrain) noexcept {
    constexpr auto max_vertices = std::numeric_limits<int>::max() / 12u;
    const auto width = static_cast<std::uint64_t>(world.width) * subdivisions;
    const auto height = static_cast<std::uint64_t>(world.height) * subdivisions;
    if (!terrain || width == 0 || height == 0 || width >= max_vertices || height >= max_vertices ||
        width != world.columns || height != world.rows || read<unsigned>(terrain, 0x4b7c) != subdivisions ||
        read<unsigned>(image, row_size_rva) != width + 1) return 0;

    const auto vertices = (width + 1) * (height + 1);
    return vertices <= max_vertices ? static_cast<unsigned>(vertices) : 0;
}

bool has_array(std::uintptr_t array, unsigned required) noexcept {
    if (!array || !required || !read<std::uintptr_t>(array, 0x10)) return false;
    const auto size = read<int>(array, 4);
    return size >= static_cast<int>(required) && read<int>(array, 8) >= size;
}

bool has_pass_array(std::uintptr_t terrain, PassArrays fields, unsigned required, int pass) noexcept {
    if (!required || pass < 0 || pass >= read<int>(terrain, fields.count)) return false;
    const auto arrays = read<std::uintptr_t>(terrain, fields.storage);
    return arrays && has_array(read<std::uintptr_t>(arrays, pass * sizeof(std::uintptr_t)), required);
}

void build_normals(safetyhook::Context& context) noexcept {
    const auto world = world_size();
    if (world.width == world.height) return;
    const auto terrain = context.edi;
    const auto count = grid_size(world, terrain);
    const auto pass = terrain ? read<int>(terrain, 0x47c) : -1;
    // The full build clears one normal per vertex and lights every vertex from the height data.
    if (!has_pass_array(terrain, normals, count, pass) || !has_pass_array(terrain, colors, count, pass) ||
        !has_array(terrain + 0x494, count) || context.eax != world.columns + 1 || context.ecx != world.columns) {
        context.eip = image + 0x47178b;
        return;
    }
    context.ecx = world.rows;
}

void build_tangents(safetyhook::Context& context) noexcept {
    const auto world = world_size();
    if (world.width == world.height) return;
    const auto terrain = context.edi;
    const auto count = grid_size(world, terrain);
    const auto pass = terrain ? read<int>(terrain, 0x47c) : -1;
    if (!has_pass_array(terrain, tangents, count, pass) || !has_pass_array(terrain, normals, count, pass) ||
        !has_pass_array(terrain, texture_uv, count, pass) || !has_array(terrain + 0x494, count) ||
        context.eax != world.columns || context.ebx != world.columns) {
        context.eip = image + 0x4722a8;
        return;
    }
    context.eax = world.rows;
}

bool sample_in_bounds(const WorldSize& world, std::uintptr_t terrain, PassArrays fields, int x, int y) noexcept {
    if (x < 0 || y < 0 || static_cast<std::uint64_t>(x) >= static_cast<std::uint64_t>(world.width) * tile_size ||
        static_cast<std::uint64_t>(y) >= static_cast<std::uint64_t>(world.height) * tile_size) return false;
    const auto count = grid_size(world, terrain);
    return count && has_pass_array(terrain, fields, count, read<int>(terrain, 0x47c));
}

void sample_normal(safetyhook::Context& context) noexcept {
    const auto world = world_size();
    if (world.width == world.height) return;
    const auto x = static_cast<int>(context.esi);
    const auto y = static_cast<int>(context.edi);
    if (!sample_in_bounds(world, context.ecx, normals, x, y)) {
        context.eip = image + 0x45423c;
        return;
    }

    // Preserve the native interpolation with the correct row stride. Nonnegative
    // coordinates use the same quotient as the native division table.
    const auto tx = x / cell_size;
    write_local(context.ebp, -8, context.ecx);
    write_local(context.ebp, -0xc, tx);
    context.eax = tx;
    context.ebx = y / cell_size;
    context.ecx = world.columns;
    context.eip = image + 0x454260;
}

void sample_tangent(safetyhook::Context& context) noexcept {
    const auto world = world_size();
    if (world.width == world.height) return;
    const auto x = static_cast<int>(context.esi);
    const auto y = read<int>(context.ebp, 0xc);
    const auto terrain = read<std::uintptr_t>(image, terrain_rva);
    if (!sample_in_bounds(world, terrain, tangents, x, y)) {
        context.eip = image + 0x453f96;
        return;
    }
    const auto tx = x / cell_size;
    write_local(context.ebp, -0xc, tx);
    context.edi = y;
    context.edx = tx;
    context.ebx = y / cell_size;
    context.ecx = world.columns;
    context.eip = image + 0x453fba;
}
}

std::array<HookRequest, 14> plans(std::uintptr_t base) {
    image = base;
    std::vector<std::uint8_t> normal_continue{0x8b, 0x15, 0, 0, 0, 0, 0x41, 0x0f, 0xaf, 0xcb, 0x03, 0xc8};
    const auto row_size = base + row_size_rva;
    std::memcpy(normal_continue.data() + 2, &row_size, sizeof(row_size));
    return {{
        {"terrain_build_normals", 0x471117, {0x89,0x4d,0xec,0x8d,0x51,0x01},
         HookKind::mid_hook, reinterpret_cast<void*>(build_normals), nullptr, feature, "ronmodbase"},
        {"terrain_build_tangents", 0x471801, {0x89,0x45,0xe4,0x33,0xf6},
         HookKind::mid_hook, reinterpret_cast<void*>(build_tangents), nullptr, feature, "ronmodbase"},
        {"terrain_sample_normal", 0x45421a, {0x89,0x4d,0xf8,0x8b,0x04,0x82},
         HookKind::mid_hook, reinterpret_cast<void*>(sample_normal), nullptr, feature, "ronmodbase"},
        {"terrain_sample_tangent", 0x453f77, {0x8b,0x7d,0x0c,0x8b,0x14,0x81},
         HookKind::mid_hook, reinterpret_cast<void*>(sample_tangent), nullptr, feature, "ronmodbase"},
        // Reserve entries and the audited continuation and fallback paths used by the adapters.
        {"terrain_build_normals_entry", 0x4710b0, {0x53,0x8b,0xdc,0x83,0xec,0x08},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"terrain_build_tangents_entry", 0x4717a0, {0x55,0x8b,0xec,0x64,0xa1,0,0,0,0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"terrain_sample_normal_entry", 0x454200, {0x55,0x8b,0xec,0x83,0xec,0x38},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"terrain_sample_tangent_entry", 0x453f60, {0x55,0x8b,0xec,0x83,0xec,0x30},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"terrain_build_normals_exit", 0x47178b, {0x8b,0x4d,0xf4,0x5f},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"terrain_build_tangents_exit", 0x4722a8, {0x8b,0x4d,0xf4,0x5f,0x5e},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"terrain_default_normal", 0x45423c, {0x8b,0x45,0x10,0xc7,0x00,0x00,0x00,0x00,0x00},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"terrain_default_tangent", 0x453f96, {0x8b,0x45,0x10,0xc7,0x00,0x00,0x00,0x80,0x3f},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"terrain_interpolate_normal", 0x454260, std::move(normal_continue),
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"terrain_interpolate_tangent", 0x453fba, {0x41,0x0f,0xaf,0xcb,0x03,0xca},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}
}
