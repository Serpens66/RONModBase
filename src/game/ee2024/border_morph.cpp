#include "game/ee2024/border_morph.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <span>

namespace rf::border_morph {
namespace {
constexpr std::uintptr_t world_rva = 0x8061d0;
constexpr std::uintptr_t terrain_rva = 0x806218;
constexpr std::uintptr_t borders_rva = 0x80621c;
constexpr unsigned max_world_coordinate = 511;
constexpr int max_spline_points = 65535;
constexpr unsigned morph_vertices = 0xc;
using Point = std::uint32_t;
std::uintptr_t image;

template <class T>
T read(std::uintptr_t address, std::size_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof(value));
    return value;
}

template <class T>
void write(std::uintptr_t address, std::size_t offset, T value) noexcept {
    std::memcpy(reinterpret_cast<void*>(address + offset), &value, sizeof(value));
}

int x(Point point) noexcept { return static_cast<std::uint16_t>(point); }
int y(Point point) noexcept { return point >> 16; }

struct WorldSize { unsigned width, height; };
struct BorderCell { std::uint8_t owner, directions, blocked, padding; std::uint32_t links; };
static_assert(sizeof(BorderCell) == 8);

struct Raster {
    BorderCell* cells{};
    unsigned stride{};
    WorldSize world{};

    bool contains(Point point) const noexcept {
        return static_cast<unsigned>(x(point)) <= world.width && static_cast<unsigned>(y(point)) <= world.height;
    }

    BorderCell& cell(Point point) const noexcept { return cells[y(point) * stride + x(point)]; }
};

Raster active_raster() noexcept {
    const auto world = read<std::uintptr_t>(image, world_rva);
    const auto borders = read<std::uintptr_t>(image, borders_rva);
    if (!world || !borders) return {};
    const auto size = read<WorldSize>(world);
    const auto stride = read<unsigned>(borders, 0x224);
    const auto length = read<unsigned>(borders, 0x20);
    if (size.width == 0 || size.height == 0 || stride <= std::max(size.width, size.height) ||
        stride > max_world_coordinate + 1 || length < stride * stride) return {};
    return {read<BorderCell*>(borders, 0x2c), stride, size};
}

bool has_array(std::uintptr_t array, unsigned required) noexcept {
    if (!array || !read<std::uintptr_t>(array, 0x10)) return false;
    const auto size = read<int>(array, 4);
    return size >= static_cast<int>(required) && read<int>(array, 8) >= size;
}

bool has_height_and_normals(WorldSize world) noexcept {
    const unsigned row = 4 * world.width + 1;
    const unsigned vertices = row * (4 * world.height + 1);
    const auto terrain = read<std::uintptr_t>(image, terrain_rva);
    const auto first = read<std::uintptr_t>(image, 0x8ab3ac);
    const auto center = read<std::uintptr_t>(image, 0x8ae5fc);
    if (!terrain || read<unsigned>(terrain, 0x4b7c) != 4 || read<unsigned>(image, 0x8be570) != row ||
        !has_array(terrain + 0x494, vertices) || !first || center <= first ||
        12 * std::max(world.width, world.height) >= (center - first) / sizeof(int)) return false;

    const auto borders = read<std::uintptr_t>(image, borders_rva);
    if (!read<std::uint8_t>(borders, 0x160)) return true;
    const auto pass = read<int>(terrain, 0x47c);
    const auto arrays = read<std::uintptr_t>(terrain, 0x3f4);
    const auto active_world = read<std::uintptr_t>(image, world_rva);
    return arrays && pass >= 0 && pass < read<int>(terrain, 0x3e8) &&
        read<unsigned>(active_world, 0x18) == world.width * 4 && read<unsigned>(active_world, 0x1c) == world.height * 4 &&
        has_array(read<std::uintptr_t>(arrays, pass * sizeof(std::uintptr_t)), vertices);
}

std::span<Point> points(std::uintptr_t array) noexcept {
    if (!array) return {};
    const auto size = read<int>(array, 4);
    auto* data = read<Point*>(array, 0x10);
    if (size < 2 || size > max_spline_points || read<int>(array, 8) < size || !data) return {};
    return {data, static_cast<std::size_t>(size)};
}

std::uint8_t direction_bit(Point point, Point next) noexcept {
    const int dx = x(next) - x(point);
    const int dy = y(next) - y(point);
    return static_cast<std::uint8_t>(1u << ((std::abs(dx) - 2 * std::abs(dy) - dy - dx) & 3));
}

void set_masks(std::uintptr_t side, const Raster& raster, std::span<const Point> vertices, bool enable) noexcept {
    const auto marked = read<std::uint8_t>(side, 0xa);
    if (!enable && marked == 0) return;
    if (!raster.cells || vertices.empty() || (enable && vertices[0] == vertices[1]) ||
        !std::ranges::all_of(vertices, [&](Point point) { return raster.contains(point); })) return;

    auto& head = raster.cell(vertices.front()).directions;
    auto& tail = raster.cell(vertices.back()).directions;
    const auto who = read<std::uint8_t>(side, 9);
    if (enable) {
        const auto first = direction_bit(vertices[0], vertices[1]);
        const auto last = direction_bit(vertices.back(), vertices[vertices.size() - 2]);
        head |= first;
        tail |= last;
        for (const auto point : vertices) raster.cell(point).blocked |= who;
        write(side, 0xa, static_cast<std::uint8_t>(first | last << 4));
    } else {
        head &= static_cast<std::uint8_t>(~(marked & 0xf));
        tail &= static_cast<std::uint8_t>(~(marked >> 4));
        for (const auto point : vertices) raster.cell(point).blocked &= static_cast<std::uint8_t>(~who);
        write(side, 0xa, std::uint8_t{});
    }
}

void __stdcall update_masks_for_side(void* object, int enable) noexcept {
    const auto side = reinterpret_cast<std::uintptr_t>(object);
    set_masks(side, active_raster(), points(side + morph_vertices), enable != 0);
}

// MorphSideStrip::clear keeps its object in ECX across the native call.
__declspec(naked) void update_masks() {
    __asm {
        push ecx
        push dword ptr [esp+8]
        push ecx
        call update_masks_for_side
        pop ecx
        ret 4
    }
}

int squared_distance(Point a, Point b) noexcept {
    const auto dx = x(a) - x(b);
    const auto dy = y(a) - y(b);
    return dx * dx + dy * dy;
}

int approximate_distance(Point a, Point b) noexcept {
    const auto dx = std::abs(x(a) - x(b));
    const auto dy = std::abs(y(a) - y(b));
    const auto far = std::max(dx, dy);
    const auto near = std::min(dx, dy);
    return far ? far + near * near / (2 * far) : 0;
}

unsigned align_ring(std::span<Point> ring, std::span<const Point> other) noexcept {
    if (ring[0] == ring[1]) return 0;
    const auto closest = std::ranges::min_element(ring, {}, [&](Point point) {
        return squared_distance(point, other.front());
    });
    std::rotate(ring.begin(), closest, ring.end());
    return squared_distance(ring.back(), other[1]) < squared_distance(ring[1], other[1]) ? 2 : 1;
}

bool resample(std::span<const Point> from, std::span<const Point> to,
              std::span<Point> from_out, std::span<Point> to_out) {
    using InitLine = void (__thiscall *)(void*, int, int, int, int);
    using NextPoint = int (__thiscall *)(void*, int*, int*);
    const auto init = reinterpret_cast<InitLine>(image + 0x648000);
    const auto next = reinterpret_cast<NextPoint>(image + 0x648110);
    std::array<std::int32_t, 16> line{};
    init(line.data(), 0, 0, static_cast<int>(from.size()) - 1, static_cast<int>(to.size()) - 1);
    for (std::size_t i = 0; i < from_out.size(); ++i) {
        int a, b;
        if (!next(line.data(), &a, &b) || static_cast<unsigned>(a) >= from.size() ||
            static_cast<unsigned>(b) >= to.size()) return false;
        from_out[i] = from[a];
        to_out[i] = to[b];
    }
    int a, b;
    return !next(line.data(), &a, &b);
}

void reserve_points(std::uintptr_t array, std::size_t count) {
    const auto capacity = read<int>(array, 8);
    if (count <= static_cast<std::size_t>(capacity)) return;
    using Grow = int (__thiscall *)(void*, int);
    const auto grow = reinterpret_cast<Grow>(image + 0x22300);
    grow(reinterpret_cast<void*>(array), static_cast<int>(count) - capacity);
}

void publish_points(std::uintptr_t array, std::span<const Point> replacement) noexcept {
    std::memcpy(read<Point*>(array, 0x10), replacement.data(), replacement.size_bytes());
    write(array, 4, static_cast<int>(replacement.size()));
}

bool prepare_sides(std::uintptr_t render, std::uintptr_t from_side, std::uintptr_t to_side) {
    if (!from_side || !to_side) return false;
    const auto from_array = from_side + morph_vertices;
    const auto to_array = to_side + morph_vertices;
    auto from = points(from_array);
    auto to = points(to_array);
    const auto raster = active_raster();
    const auto in_world = [&](Point point) { return raster.contains(point); };
    if (from.empty() || to.empty() || !raster.cells || !has_height_and_normals(raster.world) ||
        !std::ranges::all_of(from, in_world) || !std::ranges::all_of(to, in_world)) return false;

    const bool different_lengths = from.size() != to.size();
    const auto count = different_lengths ? std::max(from.size(), to.size()) : 0;
    std::vector<Point> from_out(count), to_out(count);
    auto flip = read<std::uint8_t>(render, 0x4c);
    if (from.front() == from.back()) flip |= align_ring(from, to);
    else if (to.front() == to.back()) flip |= align_ring(to, from);

    if (different_lengths) {
        if (!resample(from, to, from_out, to_out)) return false;
        reserve_points(from_array, count);
        reserve_points(to_array, count);
        from = points(from_array);
        to = points(to_array);
    }
    set_masks(from_side, raster, from, true);
    set_masks(to_side, raster, to, true);
    if (different_lengths) {
        publish_points(from_array, from_out);
        publish_points(to_array, to_out);
        from = from_out;
        to = to_out;
    }

    if ((flip & 3) == 0 &&
        (from.front() == to.back() || from.back() == to.front() ||
         approximate_distance(from.front(), to.back()) + approximate_distance(from.back(), to.front()) <
         approximate_distance(from.front(), to.front()) + approximate_distance(from.back(), to.back()))) {
        flip |= 2;
    }
    write(render, 0x4c, flip);
    return true;
}

void initialize_morph(safetyhook::Context& context) noexcept {
    bool ready = false;
    try { ready = prepare_sides(context.edi, context.ecx, context.edx); }
    catch (...) {}
    if (!ready) {
        // Sides have no published masks until preparation succeeds. Empty sides
        // follow the native empty-spline path and are reclaimed by the recycler.
        if (context.ecx) write(context.ecx, morph_vertices + 4, 0);
        if (context.edx) write(context.edx, morph_vertices + 4, 0);
    }
    context.eip = image + 0x481697;
}

void interpolate_point(safetyhook::Context& context) noexcept {
    const auto from = points(context.eax);
    const auto to = points(read<std::uintptr_t>(context.ebp, 0xc));
    const auto i = context.ebx;
    const auto j = context.edi;
    const auto factor = context.xmm6.f32[0];
    if (i >= from.size() || j >= to.size() || from.size() != to.size() ||
        (i == 0 && (!(factor >= 0 && factor <= 1) || !world_ready_for_morph()))) {
        write(read<std::uintptr_t>(image, borders_rva), 0xa0, 0);
        context.eip = image + 0x481374;
        return;
    }
    const auto a = from[i];
    const auto b = to[j];
    context.xmm2 = context.xmm1;
    context.xmm3 = context.xmm5;
    context.xmm0 = {};
    context.xmm1 = {};
    context.xmm5 = {};
    context.xmm0.f32[0] = static_cast<float>(x(a));
    context.xmm1.f32[0] = static_cast<float>(x(b) - x(a));
    context.xmm5.u32[0] = static_cast<std::uint32_t>(y(b) - y(a));
    context.ecx = y(a);
    context.eax = context.xmm5.u32[0];
    context.esi = reinterpret_cast<std::uintptr_t>(from.data());
    context.edx = reinterpret_cast<std::uintptr_t>(to.data());
    context.eip = image + 0x48128a;
}
}

bool world_ready_for_morph() noexcept {
    if (!image) return false;
    const auto raster = active_raster();
    return raster.cells && has_height_and_normals(raster.world);
}

std::vector<HookRequest> plans(std::uintptr_t base) {
    image = base;
    std::vector<std::uint8_t> empty_interpolation{0x8b, 0x0d, 0, 0, 0, 0, 0x83, 0xc1, 0x38};
    const auto borders = base + borders_rva;
    std::memcpy(empty_interpolation.data() + 2, &borders, sizeof(borders));
    return {
        {"border_morph_init", 0x4813ce, {0x8b,0x41,0x10,0x8b,0x71,0x1c},
         HookKind::mid_hook, reinterpret_cast<void*>(initialize_morph), nullptr, feature, "ronmodbase"},
        {"border_morph_update_masks", 0x4818f0, {0x55,0x8b,0xec,0x83,0xec,0x0c},
         HookKind::inline_hook, reinterpret_cast<void*>(update_masks), nullptr, feature, "ronmodbase"},
        {"border_morph_interpolate", 0x481253, {0x8b,0x70,0x10,0x0f,0x28,0xd1},
         HookKind::mid_hook, reinterpret_cast<void*>(interpolate_point), nullptr, feature, "ronmodbase"},
        {"border_morph_walker_narrow_tail", 0x481bcf, {0x8b,0x4f,0x10,0x0f,0xb6,0x46,0x09,0x88,0x44,0x51,0x01},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_morph_init_entry", 0x481390, {0x53,0x8b,0xdc,0x83,0xec,0x08},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_morph_init_color", 0x481697, {0x69,0x4b,0x08,0xec,0x6e,0x00,0x00},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_morph_interpolate_entry", 0x4811e0, {0x55,0x8b,0xec,0x83,0xe4,0xf8},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_morph_interpolate_continue", 0x48128a, {0xf3,0x0f,0x59,0xce,0x0f,0x5b,0xed},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_morph_interpolate_empty", 0x481374, std::move(empty_interpolation),
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_morph_line_init", 0x648000, {0x55,0x8b,0xec,0x8b,0x45,0x08},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_morph_line_next", 0x648110, {0x55,0x8b,0xec,0x8b,0xd1,0x83,0x7a,0x14,0x00},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_morph_array_grow", 0x22300, {0x55,0x8b,0xec,0x56,0x57,0x8b,0x7d,0x08},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    };
}
}
