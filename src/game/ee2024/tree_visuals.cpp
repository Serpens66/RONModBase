#include "game/ee2024/tree_visuals.hpp"

#include "game/ee2024/terrain_blends.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <intrin.h>
#include <limits>
#include <utility>

namespace rf::tree_visuals {
namespace {

constexpr char feature[] = "named_tree_visuals";
constexpr std::uintptr_t graphics_slot = 0x806214;
constexpr std::uintptr_t tileset_slot = 0xa885f0;
constexpr std::uintptr_t world_slot = 0x8061d0;
constexpr std::size_t high_slot = 0x60, low_slot = 0x64, map_slot = 0xa84;
constexpr std::uint32_t init_target = 0x4eeb30, sort_target = 0x256c70, discard_target = 0x522b90;
constexpr std::uint32_t clear_target = 0x5234f0, flush_target = 0x505e60, highlight_target = 0x5236f0;
std::atomic<Dispatch*> installed{};

template<class T>
T read(std::uintptr_t address, std::size_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof(value));
    return value;
}

struct RenderSlots {
    // These native drawing functions read only tree_data and tree_sprite_data from the receiver.
    std::array<std::byte, high_slot> unused{};
    tree_data::Pair pair{};
};
static_assert(offsetof(RenderSlots, pair) == high_slot);

thread_local RenderSlots* sort_slots{};

template<std::uint32_t Site>
__declspec(noinline) int __fastcall init_hook(void* graphics, void*) {
    const auto base = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - Site - 5;
    using Native = int(__thiscall*)(void*);
    const auto result = reinterpret_cast<Native>(base + init_target)(graphics);
    if (!result)
        if (auto* dispatch = installed.load(std::memory_order_acquire))
            dispatch->reload(reinterpret_cast<std::uintptr_t>(graphics));
    return result;
}

void close_hook(safetyhook::Context& context) noexcept {
    if (auto* dispatch = installed.load(std::memory_order_acquire)) dispatch->close(context.ecx);
}

__declspec(noinline) void __fastcall sort_hook(void* objects, void*, int argument, void* bitmap) {
    constexpr std::uint32_t site = 0x254a39;
    const auto base = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - site - 5;
    using Native = void(__thiscall*)(void*, int, void*);
    RenderSlots slots;
    struct Scope {
        RenderSlots* previous;
        ~Scope() { sort_slots = previous; }
    };
    const Scope scope{std::exchange(sort_slots, &slots)};
    reinterpret_cast<Native>(base + sort_target)(objects, argument, bitmap);
}

void pick_hook(safetyhook::Context& context) noexcept {
    if (!sort_slots) return;
    if (const auto* dispatch = installed.load(std::memory_order_acquire)) {
        const auto index = static_cast<std::size_t>(context.eax) * 4;
        sort_slots->pair = dispatch->pick(read<int>(context.esi, index), read<int>(context.edi, index));
    }
}

void route_cache(safetyhook::Context& context) noexcept {
    if (sort_slots && sort_slots->pair.high) context.ecx = sort_slots->pair.high;
}

void route_draw(safetyhook::Context& context) noexcept {
    if (sort_slots && sort_slots->pair.high) context.ecx = reinterpret_cast<std::uintptr_t>(sort_slots);
}

void clear_hook(safetyhook::Context&) noexcept {
    if (const auto* dispatch = installed.load(std::memory_order_acquire)) dispatch->clear();
}

void shadow_hook(safetyhook::Context& context) noexcept {
    if (const auto* dispatch = installed.load(std::memory_order_acquire)) {
        if (!context.eax) return;
        const auto settings = read<std::uintptr_t>(context.eax, 0x13c);
        if (settings) dispatch->shadows(context.edi, read<std::uint8_t>(settings, 10) != 0);
    }
}

__declspec(noinline) int __fastcall discard_hook(void* stock, void*, int x, int y) {
    const auto base = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - 0x4e8f83 - 5;
    using Native = int(__thiscall*)(void*, int, int);
    const auto result = reinterpret_cast<Native>(base + discard_target)(stock, x, y);
    if (const auto* dispatch = installed.load(std::memory_order_acquire)) dispatch->discard(x, y);
    return result;
}

__declspec(noinline) int __fastcall flush_hook(void* graphics, void*) {
    const auto base = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - 0x25634f - 5;
    using Native = int(__thiscall*)(void*);
    const auto result = reinterpret_cast<Native>(base + flush_target)(graphics);
    if (const auto* dispatch = installed.load(std::memory_order_acquire))
        dispatch->flush(reinterpret_cast<std::uintptr_t>(graphics));
    return result;
}

template<std::uint32_t Site>
__declspec(noinline) int __fastcall highlight_hook(void* stock, void*, void* coordinates, std::uint32_t color, int mode) {
    const auto base = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - Site - 5;
    using Native = int(__thiscall*)(void*, void*, std::uint32_t, int);
    const auto result = reinterpret_cast<Native>(base + highlight_target)(stock, coordinates, color, mode);
    if (const auto* dispatch = installed.load(std::memory_order_acquire))
        dispatch->highlight(reinterpret_cast<std::uintptr_t>(stock), coordinates, color, mode);
    return result;
}

std::vector<std::uint8_t> call_bytes(std::uintptr_t origin, std::uintptr_t target) {
    std::vector<std::uint8_t> bytes{0xe8, 0, 0, 0, 0};
    const auto relative = target - (origin + bytes.size());
    std::memcpy(bytes.data() + 1, &relative, sizeof(relative));
    return bytes;
}

HookRequest redirect(std::uintptr_t base, const char* name, std::uint32_t site, std::uint32_t original, void* wrapper) {
    return {name, site, call_bytes(site, original), HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
        call_bytes(base + site, reinterpret_cast<std::uintptr_t>(wrapper))};
}

HookRequest mid(const char* name, std::uint32_t site, std::vector<std::uint8_t> expected,
                void (*hook)(safetyhook::Context&) noexcept) {
    return {name, site, std::move(expected), HookKind::mid_hook, reinterpret_cast<void*>(hook), nullptr,
            feature, "ronmodbase"};
}

}

bool read_profile(Profile& profile, std::span<const RONModBaseTreeVariantV1> ranges) {
    if (ranges.empty() || ranges.size() > 32) return false;
    for (const auto& range : ranges) {
        if (!range.donor_name || !range.donor_length || range.donor_length > 63 ||
            !range.subtype_count || range.first_subtype >= profile.size() ||
            range.subtype_count > profile.size() - range.first_subtype) return false;
        const std::wstring_view donor(range.donor_name, range.donor_length);
        if (std::ranges::any_of(donor, [](wchar_t ch) { return ch < 0x20; })) return false;

        for (auto& entry : std::span{profile}.subspan(range.first_subtype, range.subtype_count)) {
            if (!entry.empty()) return false;
            entry = donor;
        }
    }
    return true;
}

Dispatch::~Dispatch() {
    auto* current = this;
    installed.compare_exchange_strong(current, nullptr, std::memory_order_release, std::memory_order_relaxed);
}

void Dispatch::attach(std::uintptr_t base) noexcept {
    image_ = base;
    installed.store(this, std::memory_order_release);
}

std::vector<HookRequest> Dispatch::plans(std::uintptr_t base) {
    std::vector<HookRequest> result{
        redirect(base, "load_tree_variants_for_tileset", 0x47b23e, init_target, reinterpret_cast<void*>(init_hook<0x47b23e>)),
        redirect(base, "reload_tree_variants", 0x50407c, init_target, reinterpret_cast<void*>(init_hook<0x50407c>)),
        mid("close_tree_variants", 0x4ef630, {0x56, 0x8b, 0xf1, 0x8b, 0x4e, 0x60}, close_hook),
        redirect(base, "sort_named_trees", 0x254a39, sort_target, reinterpret_cast<void*>(sort_hook)),
        mid("clear_named_tree_batches", 0x256ccd, {0x8d, 0x8d, 0x30, 0xff, 0xff, 0xff}, clear_hook),
        mid("pick_tree_variant_at_cell", 0x256d12, {0x8b, 0x34, 0x86, 0x8b, 0x3c, 0x87}, pick_hook),
        mid("check_named_tree_cache", 0x256d57, call_bytes(0x256d57, 0x522be0), route_cache),
        mid("route_named_tree_shadow", 0x256dee, call_bytes(0x256dee, 0x505910), route_draw),
        mid("route_named_tree_draw", 0x256e04, call_bytes(0x256e04, 0x505a10), route_draw),
        mid("save_named_tree_cache", 0x256e32, call_bytes(0x256e32, 0x522be0), route_cache),
        redirect(base, "invalidate_named_tree_cache", 0x4e8f83, discard_target, reinterpret_cast<void*>(discard_hook)),
        redirect(base, "flush_named_tree_batches", 0x25634f, flush_target, reinterpret_cast<void*>(flush_hook)),
        mid("flush_named_tree_shadows", 0x25491c, {0x8b, 0x77, 0x60, 0x8b, 0x80, 0x3c, 1, 0, 0}, shadow_hook),
        redirect(base, "highlight_named_trees", 0x256fb6, highlight_target, reinterpret_cast<void*>(highlight_hook<0x256fb6>)),
        redirect(base, "reset_named_tree_highlights", 0x257009, highlight_target, reinterpret_cast<void*>(highlight_hook<0x257009>)),
        redirect(base, "update_named_tree_fog_colors", 0x2571a7, highlight_target, reinterpret_cast<void*>(highlight_hook<0x2571a7>)),
    };
    for (auto& plan : tree_data::donor_load_plans(base)) result.push_back(std::move(plan));
    return result;
}

bool Dispatch::ready() const noexcept {
    return graphics_ && read<std::uintptr_t>(image_ + graphics_slot) == graphics_ &&
           read<std::uintptr_t>(image_ + tileset_slot) == tileset_ &&
           read<std::uintptr_t>(graphics_, map_slot) == render_map_;
}

void Dispatch::reload(std::uintptr_t graphics) noexcept {
    if (loading_ || !graphics || graphics != read<std::uintptr_t>(image_ + graphics_slot) ||
        (graphics_ && graphics_ != graphics)) return;
    close(graphics);
    const auto tileset = read<std::uintptr_t>(image_ + tileset_slot);
    const auto profile = profiles.find(terrain_blends::tileset_name(tileset));
    if (profile == profiles.end()) return;
    const auto render_map = read<std::uintptr_t>(graphics, map_slot);
    if (!render_map || !read<std::uintptr_t>(graphics, high_slot) || !read<std::uintptr_t>(graphics, low_slot)) return;

    const PreserveThreadState preserve;
    loading_ = true;
    std::vector<tree_data::Pair> staged;
    try {
        std::map<std::wstring_view, tree_data::Pair, std::less<>> donors;
        // Reserve storage before calling the native loader so every loaded pair has an owner.
        for (const auto& name : profile->second)
            if (!name.empty()) donors.try_emplace(name);
        staged.reserve(donors.size());
        for (auto& [name, pair] : donors) {
            const auto source = tree_data::find_tileset(image_, name);
            if (!source || source == tileset) continue;
            pair = tree_data::load_donor(image_, graphics, source);
            if (pair.high && pair.low) staged.push_back(pair);
        }
        if (!staged.empty() && read<std::uintptr_t>(image_ + graphics_slot) == graphics &&
            read<std::uintptr_t>(image_ + tileset_slot) == tileset &&
            read<std::uintptr_t>(graphics, map_slot) == render_map) {
            for (std::size_t i = 0; i < routes_.size(); ++i)
                if (const auto found = donors.find(profile->second[i]); found != donors.end()) routes_[i] = found->second;
            loaded_.swap(staged);
            graphics_ = graphics;
            tileset_ = tileset;
            render_map_ = render_map;
        }
    } catch (...) {
        routes_ = {};
    }
    for (auto& pair : staged) tree_data::close_donor(image_, pair);
    loading_ = false;
}

void Dispatch::close(std::uintptr_t graphics) noexcept {
    if (graphics != graphics_ || !graphics_) return;
    const PreserveThreadState preserve;
    graphics_ = tileset_ = render_map_ = 0;
    routes_ = {};
    auto retired = std::exchange(loaded_, {});
    for (auto& pair : retired) tree_data::close_donor(image_, pair);
}

tree_data::Pair Dispatch::pick(int x, int y) const noexcept {
    if (!ready()) return {};
    const auto world = read<std::uintptr_t>(image_ + world_slot);
    if (!world) return {};
    const auto width = read<int>(world), height = read<int>(world, 4);
    const auto tiles = read<std::uintptr_t>(world, 0x134);
    const auto count = static_cast<std::int64_t>(width) * height;
    if (!tiles || x < 0 || y < 0 || x >= width || y >= height || count != read<std::uint32_t>(world, 8) ||
        count > (std::numeric_limits<std::uintptr_t>::max() - tiles) / 28) return {};
    const auto tile = tiles + (static_cast<std::size_t>(y) * width + x) * 28;
    return read<std::uint8_t>(tile, 2) == 0 ? routes_[read<std::uint8_t>(tile, 3)] : tree_data::Pair{};
}

void Dispatch::clear() const noexcept {
    if (!ready()) return;
    const PreserveThreadState preserve;
    using Native = int(__thiscall*)(std::uintptr_t, int);
    const auto clear = reinterpret_cast<Native>(image_ + clear_target);
    for (const auto& pair : loaded_) {
        clear(pair.high, 0);
        clear(pair.low, 0);
    }
}

void Dispatch::discard(int x, int y) const noexcept {
    if (!ready()) return;
    const PreserveThreadState preserve;
    using Native = int(__thiscall*)(std::uintptr_t, int, int);
    const auto discard = reinterpret_cast<Native>(image_ + discard_target);
    for (const auto& pair : loaded_) discard(pair.high, x, y);
}

void Dispatch::flush(std::uintptr_t graphics) const noexcept {
    if (graphics != graphics_ || !ready()) return;
    const PreserveThreadState preserve;
    using Native = int(__thiscall*)(void*);
    const auto flush = reinterpret_cast<Native>(image_ + flush_target);
    RenderSlots slots;
    for (const auto& pair : loaded_) {
        slots.pair = pair;
        flush(&slots);
    }
}

void Dispatch::shadows(std::uintptr_t graphics, bool high) const noexcept {
    if (graphics != graphics_ || !ready()) return;
    const PreserveThreadState preserve;
    using Render = int(__thiscall*)(std::uintptr_t, int, int);
    for (const auto& pair : loaded_) {
        const auto tree = high ? pair.high : pair.low;
        const auto vtable = read<std::uintptr_t>(tree);
        reinterpret_cast<Render>(read<std::uintptr_t>(vtable, 4))(tree, 3, 0);
        *reinterpret_cast<std::uint32_t*>(tree + 0x6c) = 0;
    }
}

void Dispatch::highlight(std::uintptr_t stock, void* coordinates, std::uint32_t color, int mode) const noexcept {
    if (!stock || !ready()) return;
    const auto high = stock == read<std::uintptr_t>(graphics_, high_slot);
    if (!high && stock != read<std::uintptr_t>(graphics_, low_slot)) return;
    const PreserveThreadState preserve;
    using Native = int(__thiscall*)(std::uintptr_t, void*, std::uint32_t, int);
    const auto highlight = reinterpret_cast<Native>(image_ + highlight_target);
    for (const auto& pair : loaded_) highlight(high ? pair.high : pair.low, coordinates, color, mode);
}

}
