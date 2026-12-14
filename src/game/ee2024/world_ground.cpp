#include "game/ee2024/world_ground.hpp"

#include "game/ee2024/world_generation.hpp"

#include <cstring>
#include <intrin.h>

namespace rf::world_ground {
namespace {

constexpr char coast_feature[] = "generated_coast_ground";
constexpr char river_feature[] = "generated_river_ground";
constexpr char beach_feature[] = "preserve_generated_beach";
constexpr char footprint_feature[] = "preserve_generated_footprint";
constexpr std::uint32_t beach_call = 0x44b9a6;
constexpr std::uint32_t footprint_call = 0x450ce5;
constexpr std::uint32_t spot_update_land = 0x44fa50;
constexpr std::uintptr_t world_slot = 0x806188;
constexpr std::uint32_t coast_from_sea = 0x44d9cc;
constexpr std::uint32_t coast_neighbor_yx = 0x44daa1;
constexpr std::uint32_t coast_neighbor_xy = 0x44dbb3;
constexpr std::uint32_t coast_halfland = 0x44e185;
std::uintptr_t image;

template<class T>
T read(std::uintptr_t address, std::size_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof(value));
    return value;
}

template <std::uint32_t Site>
void coast_texture(safetyhook::Context& context) noexcept {
    const auto world = read<std::uintptr_t>(image + world_slot);
    int texture;
    if constexpr (Site == coast_halfland) {
        texture = world_generation::planned_ground(world, static_cast<int>(context.edi));
    } else {
        const auto x = Site == coast_neighbor_yx ? context.esi : context.edi;
        const auto y = Site == coast_neighbor_yx ? context.edi : context.esi;
        texture = world_generation::planned_ground(world, static_cast<int>(x), static_cast<int>(y));
    }
    if (texture < 0) return;

    if constexpr (Site == coast_halfland) context.eax = texture;
    else context.edx = texture;
    // Replace just the original six-byte load. Native flags and the following store remain in place.
    context.eip = image + Site + 6;
}

void river_texture(safetyhook::Context& context) noexcept {
    if (read<int>(context.esp, 0x0c) != 0) return; // Fertile land only.
    const auto world = read<std::uintptr_t>(image + world_slot);
    const auto x = read<int>(context.esp, 0x14);
    const auto y = read<int>(context.esp, 0x10);
    const auto texture = world_generation::planned_ground(world, x, y);
    // EBX carries the previous iteration's subtype. Read the original request when this tile has no biome.
    context.ebx = texture >= 0 ? texture : read<int>(context.ebp, 0x10);
    // The trampoline still loads the category and compares it to the old tile's category.
}

template <std::uint32_t Site>
__declspec(noinline) void __fastcall preserve_ground(void* terrain, void*, int x, int y, int category, int subtype,
                                                     std::uint32_t scratch1, std::uint32_t scratch2) {
    const auto base = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - Site - 5;
    const auto world = read<std::uintptr_t>(base + world_slot);
    // The caller still clears the beach flag or invalidates visibility after this call.
    if (world_generation::planned_ground(world, x, y) >= 0) return;

    using Native = void(__thiscall*)(void*, int, int, int, int, std::uint32_t, std::uint32_t);
    reinterpret_cast<Native>(base + spot_update_land)(terrain, x, y, category, subtype, scratch1, scratch2);
}

template <std::uint32_t Site>
HookRequest preserve_plan(std::uintptr_t base, const char* name, const char* feature,
                          std::vector<std::uint8_t> expected) {
    std::vector<std::uint8_t> replacement{0xe8, 0, 0, 0, 0};
    const auto relative = reinterpret_cast<std::uintptr_t>(preserve_ground<Site>) - (base + Site + replacement.size());
    std::memcpy(replacement.data() + 1, &relative, sizeof(relative));
    return {name, Site, std::move(expected), HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
            std::move(replacement)};
}

}

std::array<HookRequest, 4> coast_plans(std::uintptr_t base) {
    image = base;
    return {{
        {"generated_ground_for_converted_coast", coast_from_sea, {0x8b, 0x90, 0x2c, 6, 0, 0},
         HookKind::mid_hook, reinterpret_cast<void*>(coast_texture<coast_from_sea>), nullptr, coast_feature, "ronmodbase"},
        {"generated_ground_for_coast_neighbor_yx", coast_neighbor_yx, {0x8b, 0x90, 0x2c, 6, 0, 0},
         HookKind::mid_hook, reinterpret_cast<void*>(coast_texture<coast_neighbor_yx>), nullptr, coast_feature, "ronmodbase"},
        {"generated_ground_for_coast_neighbor_xy", coast_neighbor_xy, {0x8b, 0x90, 0x2c, 6, 0, 0},
         HookKind::mid_hook, reinterpret_cast<void*>(coast_texture<coast_neighbor_xy>), nullptr, coast_feature, "ronmodbase"},
        {"generated_ground_for_halfland", coast_halfland, {0x8b, 0x80, 0x2c, 6, 0, 0},
         HookKind::mid_hook, reinterpret_cast<void*>(coast_texture<coast_halfland>), nullptr, coast_feature, "ronmodbase"},
    }};
}

HookRequest river_plan(std::uintptr_t base) {
    image = base;
    return {"generated_ground_for_river_bank", 0x44d5aa, {0x8b, 0x44, 0x24, 0x0c, 0x3b, 0xd0},
            HookKind::mid_hook, reinterpret_cast<void*>(river_texture), nullptr, river_feature, "ronmodbase"};
}

HookRequest beach_plan(std::uintptr_t base) {
    return preserve_plan<beach_call>(base, "preserve_ground_during_beach_conversion", beach_feature,
                                    {0xe8, 0xa5, 0x40, 0, 0});
}

HookRequest footprint_plan(std::uintptr_t base) {
    return preserve_plan<footprint_call>(base, "preserve_ground_during_object_placement", footprint_feature,
                                        {0xe8, 0x66, 0xed, 0xff, 0xff});
}

}
