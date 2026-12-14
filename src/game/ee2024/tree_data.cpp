#include "game/ee2024/tree_data.hpp"

#include "game/ee2024/terrain_blends.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <cstring>
#include <utility>

namespace rf::tree_data {
namespace {

constexpr char feature[] = "named_tree_data";
constexpr std::uintptr_t active_tileset = 0xa885f0;
constexpr std::uintptr_t tileset_count = 0xa885d8;
constexpr std::uintptr_t tileset_table = 0xa885e4;
constexpr std::uintptr_t text_reader = 0xad73f0;
constexpr std::uint32_t initialize_trees = 0x4eeb30;
constexpr std::uint32_t close_trees = 0x4ef630;
constexpr std::uint32_t close_text = 0x643500;
constexpr std::size_t high_trees = 0x60;
constexpr std::size_t low_trees = 0x64;
constexpr std::size_t tree_render_map = 0xa84;
constexpr std::size_t tint = 0xf54;
constexpr std::size_t graphics_size = 4172;

using ShadowGraphics = std::array<std::byte, graphics_size>;

template<class T>
T read(std::uintptr_t address, std::size_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof(value));
    return value;
}

template<class T>
void write(ShadowGraphics& graphics, std::size_t offset, T value) noexcept {
    std::memcpy(graphics.data() + offset, &value, sizeof(value));
}

struct DonorLoad {
    std::uintptr_t base;
    void* shadow;
    std::uintptr_t tileset;
};

thread_local const DonorLoad* donor_load{};

struct DonorScope {
    explicit DonorScope(const DonorLoad& load) noexcept { donor_load = &load; }
    ~DonorScope() { donor_load = nullptr; }
};

template<std::uint32_t Site>
void choose_donor(safetyhook::Context& context) noexcept {
    if (!donor_load || context.ebx != reinterpret_cast<std::uintptr_t>(donor_load->shadow)) return;
    // The displaced instruction is a single MOV to EAX. Leave native flags alone.
    context.eax = donor_load->tileset;
    context.eip = donor_load->base + Site + 5;
}


template<std::uint32_t Site>
void skip_donor_refresh(safetyhook::Context& context) noexcept {
    // Additional loads must not pump network or modal idle dispatch with a live render-map borrow.
    if (donor_load && context.ebx == reinterpret_cast<std::uintptr_t>(donor_load->shadow))
        context.eip = donor_load->base + Site + 5;
}

template<std::uint32_t Site>
HookRequest donor_read(std::uintptr_t base, const char* name) {
    std::vector<std::uint8_t> expected{0xa1, 0, 0, 0, 0};
    const auto slot = base + active_tileset;
    std::memcpy(expected.data() + 1, &slot, sizeof(slot));
    return {name, Site, std::move(expected), HookKind::mid_hook,
            reinterpret_cast<void*>(choose_donor<Site>), nullptr, feature, "ronmodbase"};
}

void release(std::uintptr_t base, ShadowGraphics& shadow) noexcept {
    using Close = void(__thiscall*)(void*);
    reinterpret_cast<Close>(base + close_trees)(shadow.data());
}

}

std::array<HookRequest, 6> donor_load_plans(std::uintptr_t base) {
    return {{
        donor_read<0x4eec7b>(base, "tree_data_base_directory"),
        donor_read<0x4eec95>(base, "tree_data_texture_section"),
        donor_read<0x4eede8>(base, "tree_data_model_section"),
        donor_read<0x4ef359>(base, "tree_data_sprite_section"),
        {"tree_donor_model_refresh", 0x4eeff3, {0xe8, 0xe8, 0x9c, 0xf4, 0xff}, HookKind::mid_hook,
         reinterpret_cast<void*>(skip_donor_refresh<0x4eeff3>), nullptr, feature, "ronmodbase"},
        {"tree_donor_sprite_refresh", 0x4ef430, {0xe8, 0xab, 0x98, 0xf4, 0xff}, HookKind::mid_hook,
         reinterpret_cast<void*>(skip_donor_refresh<0x4ef430>), nullptr, feature, "ronmodbase"},
    }};
}

std::uintptr_t find_tileset(std::uintptr_t base, std::wstring_view name) noexcept {
    if (!base || name.empty()) return 0;
    const auto count = read<int>(base + tileset_count);
    const auto capacity = read<int>(base + tileset_count, 4);
    const auto* table = read<const std::uintptr_t*>(base + tileset_table);
    if (!table || count <= 0 || count > capacity) return 0;

    std::uintptr_t match{};
    for (int i = 0; i < count; ++i) {
        const auto candidate = table[i];
        if (terrain_blends::tileset_name(candidate) != name) continue;
        if (match) return 0;
        match = candidate;
    }
    return match;
}

Pair load_donor(std::uintptr_t base, std::uintptr_t graphics, std::uintptr_t tileset) {
    if (!base || !graphics || !tileset || donor_load || read<std::uintptr_t>(base + text_reader)) return {};
    const auto render_map = read<std::uintptr_t>(graphics, tree_render_map);
    if (!render_map) return {};

    alignas(16) ShadowGraphics shadow{};
    // Only the two inputs used by the loader are copied. The tree slots start empty.
    write(shadow, tree_render_map, render_map);
    write(shadow, tint, read<std::uint32_t>(graphics, tint));

    const PreserveThreadState preserve;
    const DonorLoad load{base, shadow.data(), tileset};
    int result = -1;
    {
        const DonorScope scope(load);
        using Initialize = int(__thiscall*)(void*);
        try {
            result = reinterpret_cast<Initialize>(base + initialize_trees)(shadow.data());
        } catch (...) {
            // The common failure path closes the cursor and any partially loaded data.
        }
    }
    if (read<std::uintptr_t>(base + text_reader)) {
        using Close = void(__thiscall*)(void*);
        reinterpret_cast<Close>(base + close_text)(reinterpret_cast<void*>(base + text_reader));
    }
    const auto temporary = reinterpret_cast<std::uintptr_t>(shadow.data());
    const Pair pair{read<std::uintptr_t>(temporary, high_trees), read<std::uintptr_t>(temporary, low_trees)};
    if (!result && pair.high && pair.low) return pair;
    if (pair.high || pair.low) release(base, shadow);
    return {};
}

void close_donor(std::uintptr_t base, Pair& pair) noexcept {
    if (!pair.high && !pair.low) return;
    const auto retained = std::exchange(pair, {});
    alignas(16) ShadowGraphics shadow{};
    write(shadow, high_trees, retained.high);
    write(shadow, low_trees, retained.low);
    const PreserveThreadState preserve;
    release(base, shadow);
}

}
