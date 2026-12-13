#include "game/ee2024/border_geometry.hpp"
#include "game/ee2024/border_morph_producers.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

namespace rf::border_geometry {
namespace {
constexpr unsigned coordinate_period = 256;
constexpr unsigned coordinate_limit = 2 * coordinate_period;
constexpr unsigned tile_size = 768;
constexpr std::uint8_t vertex_tag = 0x80;
constexpr std::uintptr_t world_rva = 0x8061d0;
constexpr std::uintptr_t terrain_rva = 0x806218;
constexpr std::uintptr_t borders_rva = 0x80621c;
constexpr std::uintptr_t border_points_rva = 0x88bfd0;
std::uintptr_t image;
bool wide_morph;

struct WorldSize { unsigned width, height; };
struct BorderPoint { int x, y; };
struct Strip {
    std::uintptr_t caller_frame{};
    std::uintptr_t generate_return{};
    bool height_sample_failed{};
    std::vector<std::uint8_t> vertex_high_bits;
};
thread_local Strip strip;

template <class T>
T read(std::uintptr_t base, std::ptrdiff_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(base + offset), sizeof(value));
    return value;
}

void write_local(std::uintptr_t frame, std::ptrdiff_t offset, std::int32_t value) noexcept {
    std::memcpy(reinterpret_cast<void*>(frame + offset), &value, sizeof(value));
}

WorldSize world_size() noexcept {
    const auto world = read<std::uintptr_t>(image, world_rva);
    return world ? read<WorldSize>(world) : WorldSize{};
}

void save_vertex_bits(safetyhook::Context& context) noexcept {
    const auto x = context.ecx;
    const auto y = read<unsigned>(context.ebp, -8);
    auto& padding = *reinterpret_cast<std::uint8_t*>(context.eax + 0xb);
    padding = 0;
    if (x < coordinate_limit && y < coordinate_limit) {
        padding = static_cast<std::uint8_t>(vertex_tag | (x / coordinate_period) | (y / coordinate_period << 1));
    }
}

void record_strip_vertex(safetyhook::Context& context) noexcept {
    const auto return_rva = read<std::uintptr_t>(context.ebp, 4) - image;
    if (wide_morph && border_morph_producers::is_morph_walker_return(return_rva)) {
        const auto high = read<std::uint8_t>(context.esi, 0xb);
        std::uint32_t point = UINT32_MAX;
        if (high & vertex_tag) {
            const auto low = read<std::uint16_t>(context.esi, 8);
            // Low Y moves from byte 1 to byte 2. The two high bits become bits 8 and 24.
            point = (low & 0xffu) | ((high & 1u) << 8) | ((low & 0xff00u) << 8) | ((high & 2u) << 23);
        }
        std::memcpy(reinterpret_cast<void*>(context.ecx + context.edx * sizeof(point)), &point, sizeof(point));
        context.eip = image + 0x481bda;
        return;
    }
    if (return_rva != 0x47fc05 && return_rva != 0x47fc83) return;
    if (context.edx == 0) {
        strip.caller_frame = 0;
        strip.height_sample_failed = false;
        strip.vertex_high_bits.clear();
        const auto [width, height] = world_size();
        if (width == 0 || height == 0 || std::max(width, height) >= coordinate_limit ||
            std::max(width, height) < coordinate_period || context.edi != image + border_points_rva) return;
        strip.caller_frame = read<std::uintptr_t>(context.ebp);
        // Both regular walks are immediately followed by their matching generate_strip call.
        strip.generate_return = image + return_rva + 8;
    }
    if (!strip.caller_frame) return;
    const auto bits = read<std::uint8_t>(context.esi, 0xb);
    if ((bits & vertex_tag) == 0 || context.edx != strip.vertex_high_bits.size()) {
        strip.caller_frame = 0;
        return;
    }
    try { strip.vertex_high_bits.push_back(bits & 3); }
    catch (...) { strip.caller_frame = 0; }
}

bool sample_height(unsigned x, unsigned y, int& height) noexcept {
    const auto [width, height_tiles] = world_size();
    const auto terrain = read<std::uintptr_t>(image, terrain_rva);
    if (!terrain || width == 0 || height_tiles == 0 || std::max(width, height_tiles) >= coordinate_limit ||
        x > width || y > height_tiles) return false;

    const auto row = 4 * width + 1;
    const auto count = row * (4 * height_tiles + 1);
    if (read<unsigned>(terrain, 0x498) != count || read<unsigned>(terrain, 0x49c) < count ||
        !read<std::uintptr_t>(terrain, 0x4a4) || read<unsigned>(terrain, 0x4b7c) != 4 ||
        read<unsigned>(image, 0x8be570) != row) return false;

    // find_data_z looks up both coordinates before clamping them to the height grid.
    const auto first = read<std::uintptr_t>(image, 0x8ab3ac);
    const auto center = read<std::uintptr_t>(image, 0x8ae5fc);
    const auto lookup_index = std::max(x, y) * (tile_size / 64);
    if (!first || center <= first || lookup_index >= (center - first) / sizeof(int)) return false;

    using FindDataZ = int* (__thiscall *)(void*, int*, int, int, int);
    const auto find_data_z = reinterpret_cast<FindDataZ>(image + 0x466560);
    find_data_z(reinterpret_cast<void*>(terrain), &height, x * tile_size, y * tile_size, 0);
    return true;
}

bool matches_strip(std::uintptr_t generate_frame) noexcept {
    return strip.caller_frame && read<std::uintptr_t>(generate_frame) == strip.caller_frame &&
        read<std::uintptr_t>(generate_frame, 4) == strip.generate_return &&
        strip.vertex_high_bits.size() == read<unsigned>(image, border_points_rva + 4);
}

void restore_spline_point(safetyhook::Context& context) noexcept {
    if (!matches_strip(context.ebp) || context.esi == 0 || context.esi > strip.vertex_high_bits.size()) return;
    const auto source = context.esi - 1;
    const auto bits = strip.vertex_high_bits[source];
    if (bits == 0) return;
    const auto x = context.eax / tile_size + (bits & 1) * coordinate_period;
    const auto y = read<std::uint8_t>(context.edi, 2 * source + 1) + (bits >> 1) * coordinate_period;
    int height;
    if (!sample_height(x, y, height)) {
        strip.height_sample_failed = true;
        return;
    }

    // EDX is the destination triple index times three. Y/Z have just been stored,
    // while the displaced instructions still convert EAX and store X.
    auto* point = reinterpret_cast<float*>(context.ecx) + context.edx;
    point[1] = static_cast<float>(y * tile_size);
    point[2] = static_cast<float>(height);
    context.eax = x * tile_size;
}

bool read_endpoint_pair(std::uintptr_t frame, std::size_t first, BorderPoint& a, BorderPoint& b) noexcept {
    // A strip that kept a truncated point after a failed height lookup retains its native masks.
    if (strip.height_sample_failed || first + 1 >= strip.vertex_high_bits.size() ||
        read<std::uintptr_t>(frame, 4) != image + 0x47faaf ||
        !matches_strip(read<std::uintptr_t>(frame))) return false;
    const auto high_a = strip.vertex_high_bits[first];
    const auto high_b = strip.vertex_high_bits[first + 1];
    if ((high_a | high_b) == 0) return false;

    const auto [width, height] = world_size();
    const auto borders = read<std::uintptr_t>(image, borders_rva);
    if (!borders || width == 0 || height == 0) return false;
    const auto stride = read<unsigned>(borders, 0x224);
    // check_border_blocked indexes its two corners without a bounds check.
    if (stride <= std::max(width, height) || stride > coordinate_limit ||
        read<unsigned>(borders, 0x20) < stride * stride || !read<std::uintptr_t>(borders, 0x2c)) return false;

    const auto raw = read<std::uintptr_t>(image, border_points_rva + 0x10);
    if (!raw) return false;
    const auto decode = [raw](std::size_t i, int bits) noexcept {
        return BorderPoint{read<std::uint8_t>(raw, 2 * i) + (bits & 1) * static_cast<int>(coordinate_period),
                           read<std::uint8_t>(raw, 2 * i + 1) + (bits >> 1) * static_cast<int>(coordinate_period)};
    };
    a = decode(first, high_a);
    b = decode(first + 1, high_b);
    return a.x <= static_cast<int>(width) && b.x <= static_cast<int>(width) &&
        a.y <= static_cast<int>(height) && b.y <= static_cast<int>(height);
}

void restore_first_border_end(safetyhook::Context& context) noexcept {
    BorderPoint a, b;
    if (!read_endpoint_pair(context.ebp, 0, a, b)) return;

    write_local(context.ebp, -0x10, a.x);
    write_local(context.ebp, -0x1c, a.y);
    context.eax = a.y;
    context.esi = b.x;
    context.ecx = b.y;
    context.edi = static_cast<std::uintptr_t>(b.x - a.x);
}

void restore_last_border_end(safetyhook::Context& context) noexcept {
    const auto size = strip.vertex_high_bits.size();
    BorderPoint a, b;
    if (size < 2 || !read_endpoint_pair(context.ebp, size - 2, a, b)) return;

    write_local(context.ebp, -0x24, b.x);
    write_local(context.ebp, -0x20, b.y);
    context.esi = static_cast<std::uintptr_t>(a.x - b.x);
    context.ecx = static_cast<std::uintptr_t>(a.y - b.y);
}
}

void enable_wide_morph() noexcept { wide_morph = true; }

std::array<HookRequest, 18> plans(std::uintptr_t base) {
    image = base;
    return {{
        {"border_save_vertex_bits", 0x4822d8, {0x88, 0x48, 0x08, 0x8b, 0x4d, 0xf8},
         HookKind::mid_hook, reinterpret_cast<void*>(save_vertex_bits), nullptr, feature, "ronmodbase"},
        {"border_record_strip_vertex", 0x481bc8, {0x0f, 0xb6, 0x46, 0x08, 0x88, 0x04, 0x51},
         HookKind::mid_hook, reinterpret_cast<void*>(record_strip_vertex), nullptr, feature, "ronmodbase"},
        {"border_restore_spline_point", 0x47fa85, {0x66, 0x0f, 0x6e, 0xc0, 0x0f, 0x5b, 0xc0},
         HookKind::mid_hook, reinterpret_cast<void*>(restore_spline_point), nullptr, feature, "ronmodbase"},
        {"border_restore_first_end", 0x47f5e2, {0x89, 0x75, 0xdc, 0x8b, 0xf1},
         HookKind::mid_hook, reinterpret_cast<void*>(restore_first_border_end), nullptr, feature, "ronmodbase"},
        {"border_restore_last_end", 0x47f804, {0x8b, 0xc1, 0x99, 0x33, 0xc2},
         HookKind::mid_hook, reinterpret_cast<void*>(restore_last_border_end), nullptr, feature, "ronmodbase"},
        // Preserve the audited paths to the producer, consumer and native height lookup.
        {"border_vertex_init_entry", 0x4822c0, {0x55, 0x8b, 0xec, 0x83, 0xec, 0x08},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_init_first_vertex", 0x481e9c, {0xe8, 0x1f, 0x04, 0x00, 0x00},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_init_second_vertex", 0x481ecb, {0xe8, 0xf0, 0x03, 0x00, 0x00},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_init_linked_vertex", 0x481ffb, {0xe8, 0xc0, 0x02, 0x00, 0x00},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_walk_entry", 0x481b30, {0x55, 0x8b, 0xec, 0x6a, 0xff},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_open_walk", 0x47fc00, {0xe8, 0x2b, 0x1f, 0x00, 0x00},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_closed_walk", 0x47fc7e, {0xe8, 0xad, 0x1e, 0x00, 0x00},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_open_generate", 0x47fc08, {0xe8, 0xb3, 0xfc, 0xff, 0xff},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_closed_generate", 0x47fc86, {0xe8, 0x35, 0xfc, 0xff, 0xff},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_generate_entry", 0x47f8c0, {0x55, 0x8b, 0xec, 0x83, 0xec, 0x24},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_check_ends_call", 0x47faaa, {0xe8, 0x01, 0xfb, 0xff, 0xff},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_check_ends_entry", 0x47f5b0, {0x55, 0x8b, 0xec, 0x83, 0xec, 0x24},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_height_entry", 0x466560, {0x55, 0x8b, 0xec, 0x83, 0xec, 0x0c},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}
}
