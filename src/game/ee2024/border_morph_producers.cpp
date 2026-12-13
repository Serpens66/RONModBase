#include "game/ee2024/border_morph_producers.hpp"

#include <cstring>

namespace rf::border_morph_producers {
namespace {
constexpr char feature[] = "territory_border_morph";
constexpr std::uintptr_t grow_dword_array_rva = 0x22300;
std::uintptr_t image;

template <class T>
T read(std::uintptr_t address) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

void append_clump_neighbor(safetyhook::Context& context) noexcept {
    // The widened neighbor x survives growth in a separate frame slot. EBX still holds y.
    const auto x = read<std::uint32_t>(context.ebp - 0x48);
    const auto y = static_cast<std::uint32_t>(context.ebx);
    auto* points = reinterpret_cast<std::uint32_t*>(context.ecx);
    points[context.edx] = x | (y << 16);
    context.edi = read<std::uintptr_t>(context.ebp - 0x24);
    context.eip = image + 0x4806e9;
}

void grow_morph_walker(safetyhook::Context& context) noexcept {
    const auto return_rva = read<std::uintptr_t>(context.ebp + 4) - image;
    if (!is_morph_walker_return(return_rva)) return;

    using Grow = int (__thiscall *)(void*, int);
    const auto grow = reinterpret_cast<Grow>(image + grow_dword_array_rva);
    const auto increment = read<std::int16_t>(context.edi + 0xc);
    context.eax = static_cast<std::uint32_t>(grow(reinterpret_cast<void*>(context.edi), increment));
    // The native continuation reloads EDX, increments length and loads the new data pointer.
    context.eip = image + 0x481bbf;
}
}

bool is_morph_walker_return(std::uintptr_t return_rva) noexcept {
    return return_rva == 0x48007a || return_rva == 0x4800fa || return_rva == 0x4801bc;
}

std::vector<HookRequest> plans(std::uintptr_t base) {
    image = base;
    return {
        {"morph_centroid_pair_start", 0x47ff63, {0x83, 0xc1, 0x02},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0x83, 0xc1, 0x04}},
        {"morph_centroid_pair_read", 0x47ff70, {0x0f, 0xb6, 0x41, 0xfe, 0x8d, 0x49, 0x04, 0x03, 0xf8, 0x0f, 0xb6,
          0x41, 0xfb, 0x01, 0x45, 0xfc, 0x0f, 0xb6, 0x41, 0xfc, 0x03, 0xd8,
          0x0f, 0xb6, 0x41, 0xfd, 0x01, 0x45, 0xf4},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0x0f, 0xb7, 0x41, 0xfc, 0x8d, 0x49, 0x08, 0x03, 0xf8, 0x0f, 0xb7,
          0x41, 0xf6, 0x01, 0x45, 0xfc, 0x0f, 0xb7, 0x41, 0xf8, 0x03, 0xd8,
          0x0f, 0xb7, 0x41, 0xfa, 0x01, 0x45, 0xf4}},
        {"morph_centroid_tail_read", 0x47ffa5, {0x0f, 0xb6, 0x0c, 0x50, 0x0f, 0xb6, 0x44, 0x50, 0x01},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0x0f, 0xb7, 0x0c, 0x90, 0x0f, 0xb7, 0x44, 0x90, 0x02}},
        {"morph_centroid_store_x", 0x47ffc1, {0x88, 0x45, 0xfc},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0x89, 0x45, 0xfc}},
        {"morph_centroid_store_y", 0x47ffd0, {0x88, 0x45, 0xfd},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0x89, 0x45, 0xf8}},
        {"morph_centroid_pack", 0x47ffe7, {0x66, 0x8b, 0x75, 0xfc, 0x0f, 0x1f, 0x44, 0x00, 0x00},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0x8b, 0x75, 0xf8, 0xc1, 0xe6, 0x10, 0x0b, 0x75, 0xfc}},
        {"morph_centroid_grow", 0x480000, {0xe8, 0x0b, 0x1e, 0xc2, 0xff},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0xe8, 0xfb, 0x22, 0xba, 0xff}},
        {"morph_centroid_append", 0x48000c, {0x66, 0x89, 0x34, 0x48},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0x89, 0x34, 0x88, 0x90}},
        {"morph_ring_load_start", 0x480216, {0x66, 0x8b, 0x30},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0x8b, 0x30, 0x90}},
        {"morph_ring_grow", 0x480228, {0xe8, 0xe3, 0x1b, 0xc2, 0xff},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0xe8, 0xd3, 0x20, 0xba, 0xff}},
        {"morph_ring_append_end", 0x480236, {0x66, 0x89, 0x34, 0x48},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0x89, 0x34, 0x88, 0x90}},
        {"morph_sort_clump_point", 0x4802c6, {0x0f, 0xb6, 0x3c, 0x48, 0x0f, 0xb6, 0x44, 0x48, 0x01},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0x0f, 0xb7, 0x3c, 0x88, 0x0f, 0xb7, 0x44, 0x88, 0x02}},
        {"morph_clump_pack_seed", 0x4805a1, {0x88, 0x45, 0xf1, 0x8b, 0x46, 0x04, 0x88, 0x5d, 0xf0},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0xc1, 0xe0, 0x10, 0x0b, 0xd8, 0x8b, 0x46, 0x04, 0x90}},
        {"morph_clump_grow_seed", 0x4805b6, {0xe8, 0x55, 0x18, 0xc2, 0xff},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0xe8, 0x45, 0x1d, 0xba, 0xff}},
        {"morph_clump_store_seed", 0x4805c1, {0x66, 0x8b, 0x45, 0xf0, 0x66, 0x89, 0x04, 0x51},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0x89, 0x1c, 0x91, 0x90, 0x90, 0x90, 0x90, 0x90}},
        {"morph_clump_start_offset", 0x4805e9, {0x8d, 0x0c, 0x00},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0x6b, 0xc8, 0x04}},
        {"morph_clump_read_current", 0x4805f6, {0x0f, 0xb6, 0x3c, 0x08, 0x0f, 0xb6, 0x5c, 0x08, 0x01},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0x0f, 0xb7, 0x3c, 0x08, 0x0f, 0xb7, 0x5c, 0x08, 0x02}},
        {"morph_clump_save_neighbor_x", 0x4806b9, {0x88, 0x55, 0xee},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0x89, 0x55, 0xb8}},
        {"morph_clump_grow_neighbor", 0x4806d3, {0xe8, 0x38, 0x17, 0xc2, 0xff},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0xe8, 0x28, 0x1c, 0xba, 0xff}},
        {"morph_clump_append_neighbor", 0x4806de, {0x66, 0x8b, 0x45, 0xee, 0x8b, 0x7d, 0xdc, 0x66, 0x89, 0x04, 0x51},
         HookKind::mid_hook, reinterpret_cast<void*>(append_clump_neighbor), nullptr, feature, "ronmodbase"},
        {"morph_clump_next_offset", 0x48072b, {0x83, 0xc1, 0x02},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0x83, 0xc1, 0x04}},
        // Both regular walkers retain their native two-byte storage and growth.
        {"morph_walk_grow", 0x481bb3,
         {0x0f, 0xbf, 0x47, 0x0c, 0x8b, 0xcf, 0x50, 0xe8, 0x51, 0x02, 0xc2, 0xff},
         HookKind::mid_hook, reinterpret_cast<void*>(grow_morph_walker), nullptr, feature, "ronmodbase"},
        {"morph_generate_side_walk", 0x480075, {0xe8, 0xb6, 0x1a, 0x00, 0x00},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"morph_open_side_walk", 0x4800f5, {0xe8, 0x36, 0x1a, 0x00, 0x00},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"morph_closed_side_walk", 0x4801b7, {0xe8, 0x74, 0x19, 0x00, 0x00},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    };
}
}

