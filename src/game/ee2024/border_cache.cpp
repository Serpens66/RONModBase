#include "game/ee2024/border_cache.hpp"
#include "game/ee2024/border_morph.hpp"

#include <cstring>

namespace rf::border_cache {
namespace {
constexpr std::uintptr_t world_rva = 0x8061d0;
constexpr unsigned max_byte_corner = 255;
using AppendWord = int (__thiscall *)(void*, const std::uint16_t*);
std::uintptr_t image;
bool wide_morph;
AppendWord append_word;

template <class T>
T read(std::uintptr_t address) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

void cover_world_height(safetyhook::Context& context) noexcept {
    const auto world = read<std::uintptr_t>(image + world_rva);
    if (!world) return;
    const auto height = read<std::uint32_t>(world + 4);
    if (height >= context.eax) context.eax = height + 1;
}

void guard_morph_coordinates(safetyhook::Context& context) noexcept {
    const auto stride = read<unsigned>(context.ebx + 0x224);
    const auto index = read<unsigned>(context.ebp + 8);
    const auto y = read<unsigned>(context.ebp + 0xc);
    if (stride && index % stride < max_byte_corner && y < max_byte_corner) return;
    if (wide_morph && border_morph::world_ready_for_morph()) return;

    // This tile can emit a corner above 255. Zeroing the local border ID
    // follows the native skip branch before it sets any transition bits.
    const std::uint32_t no_border{};
    std::memcpy(reinterpret_cast<void*>(context.ebp + 0x14), &no_border, sizeof(no_border));
}

void __fastcall append_index(void* queue, void*, const std::uint32_t* index_address) {
    const auto index = read<std::uint32_t>(reinterpret_cast<std::uintptr_t>(index_address));
    const auto low = static_cast<std::uint16_t>(index);
    const auto high = static_cast<std::uint16_t>(index >> 16);
    append_word(queue, &low);
    append_word(queue, &high);
}
}

void enable_wide_morph() noexcept { wide_morph = true; }

std::array<HookRequest, 14> plans(std::uintptr_t base) {
    image = base;
    append_word = reinterpret_cast<AppendWord>(base + 0xa0cb0);
    constexpr std::uint32_t append_site = 0x4836bc;
    std::vector<std::uint8_t> append_call{0xe8, 0, 0, 0, 0};
    const auto rel32 = reinterpret_cast<std::uintptr_t>(append_index) - (base + append_site + append_call.size());
    std::memcpy(append_call.data() + 1, &rel32, sizeof(rel32));
    return {{
        {"border_cache_dimensions", 0x4833f7, {0x89, 0x87, 0x24, 0x02, 0, 0},
         HookKind::mid_hook, reinterpret_cast<void*>(cover_world_height), nullptr, feature, "ronmodbase"},
        // Preserve the established registers and perform both cache clears with the full index.
        {"border_cache_clear_inlined", 0x2b118c,
         {0x0f,0xb7,0xc1, 0x8d,0x0c,0x8d,0x02,0,0,0, 0x89,0x4d,0xf8, 0x0f,0xb7,0x92,0x24,0x02,0,0,
          0x0f,0xaf,0xd0, 0x8b,0x45,0xe4, 0x0f,0xb6,0xc0, 0x66,0x03,0xd7, 0x0f,0xb7,0xf2},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0x8b,0xc1,0x90, 0x8d,0x0c,0x8d,0x02,0,0,0, 0x89,0x4d,0xf8, 0x8b,0x92,0x24,0x02,0,0,0x90,
          0x0f,0xaf,0xd0, 0x8b,0x45,0xe4, 0x0f,0xb6,0xc0, 0x03,0xd7, 0x8b,0xf2,0x90,0x90}},
        {"border_cache_clear", 0x4835a4,
         {0x0f,0xb7,0x8e,0x24,0x02,0,0, 0x0f,0xaf,0xc8, 0x0f,0xb6,0xc3, 0x66,0x03,0x4d,0x08, 0x0f,0xb7,0xd1},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0x8b,0x8e,0x24,0x02,0,0, 0x0f,0xaf,0x4d,0x0c, 0x0f,0xb6,0xc3, 0x03,0x4d,0x08, 0x8b,0xd1,0x90,0x90}},
        {"border_cache_save_index", 0x4835f9,
         {0x0f,0xb7,0x8b,0x24,0x02,0,0, 0x0f,0xb7,0xc7, 0x0f,0xaf,0xc8, 0x66,0x03,0xca, 0x0f,0xb7,0xc1},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         {0x8b,0x8b,0x24,0x02,0,0, 0x0f,0xaf,0xcf, 0x03,0xca, 0x8b,0xc1,0x90,0x90,0x90,0x90,0x90,0x90}},
        {"border_cache_save_cell", 0x48365b, {0x0f, 0xb7, 0xc8},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase", {0x8b, 0xc8, 0x90}},
        {"border_cache_byte_morph_guard", 0x483673, {0x81,0xe2,0xc0,0x00,0x00,0x00},
         HookKind::mid_hook, reinterpret_cast<void*>(guard_morph_coordinates), nullptr, feature, "ronmodbase"},
        // Two native slots carry each index. Grow, release and reset the original array as before.
        {"border_cache_append_index", append_site, {0xe8,0xef,0xd5,0xc1,0xff},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase", std::move(append_call)},
        {"border_cache_read_index", 0x4804f3, {0x0f,0xb7,0x34,0x58,0x8b,0xc6},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase", {0x8b,0x34,0x58,0x8b,0xc6,0x90}},
        {"border_cache_advance_index", 0x480902, {0x8b,0x5d,0xc4,0x43,0x89,0x5d,0xc4,0x3b,0x5a,0x5c},
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase", {0x83,0x45,0xc4,0x02,0x8b,0x5d,0xc4,0x3b,0x5a,0x5c}},
        {"border_cache_init_entry", 0x4833a0, {0x55,0x8b,0xec,0x6a,0xff},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_cache_clear_entry", 0x483570, {0x55,0x8b,0xec,0x51},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_cache_save_entry", 0x4835e0, {0x55,0x8b,0xec,0x51,0x8b,0x55,0x08},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_cache_morph_entry", 0x4804a0, {0x55,0x8b,0xec,0x6a,0xff},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"border_cache_append_word_entry", 0xa0cb0, {0x55,0x8b,0xec,0x56,0x8b,0xf1},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}
}
