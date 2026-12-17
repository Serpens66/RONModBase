#include "game/ee2024/map_size_profiles.hpp"

#include "core/platform.hpp"
#include "game/ee2024/replay_playback.hpp"
#include "game/ee2024/selection_call.hpp"
#include "game/ee2024/world_coordinates.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <algorithm>
#include <atomic>
#include <bitset>
#include <cstring>
#include <cwchar>
#include <intrin.h>
#include <utility>

namespace rf::map_size_profiles {
namespace {

constexpr char feature[] = "map_size_profiles";
constexpr std::uintptr_t game_rva = 0x8061ec;
constexpr std::uintptr_t world_rva = 0x806188;
constexpr std::uintptr_t borders_rva = 0x80621c;
constexpr std::uint32_t native_borders_error = 0x48353e;
constexpr std::uintptr_t sizes_rva = 0xa7fc98;
constexpr std::uint32_t world_call = 0x18cffc;
constexpr std::uintptr_t native_world_init = 0x2b76f0;
constexpr std::uintptr_t native_world_close = 0x2b7b50;
constexpr std::uint32_t native_world_error = 0x2b7a96;
constexpr std::uintptr_t computed_size = 0x18ce0b;
constexpr std::uintptr_t initialization_error = 0x18c70e;
constexpr std::uintptr_t replay_half_reset = 0x186f81;
constexpr std::uintptr_t replay_after_half_reset = 0x186f88;
constexpr std::uintptr_t setup_vtable = 0x73ab44;
constexpr std::uintptr_t setup_rules_vtable = 0x740628;
constexpr std::uintptr_t setup_rules = 0x2a6c;
constexpr std::uintptr_t setup_styles = 0x2180;
constexpr std::uintptr_t setup_sizes = 0x2184;
constexpr std::uintptr_t setup_mode = 0x2194;
constexpr std::uintptr_t combo_selected = 0x568;
constexpr std::uintptr_t combo_id = 0x0c;
constexpr std::uintptr_t combo_parent = 0x74;
constexpr std::uintptr_t combo_pulldown = 0x28c;

std::atomic<Dispatch*> active{};
multiplayer_fingerprint::ReadReplaySimulation network_simulation{};
thread_local FreshStartScope* fresh_start{};
thread_local WorldAllocationScope* allocating_world{};

struct AppliedWorld {
    std::uintptr_t image;
    const void* game;
    const void* world;
    std::uintptr_t tiles;
    LiveStart profile;
};
thread_local std::optional<AppliedWorld> applied_world;
thread_local std::uint64_t world_revision{};

template<class T>
T read(std::uintptr_t address) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

unsigned round_up_to_even(unsigned value) noexcept { return value + (value & 1); }

unsigned effective_size(const Profile& profile, bool half) noexcept {
    auto axis = profile.raw_size;
    if (profile.style == 16)
        axis = std::min(round_up_to_even(axis * 11 / 10), profile.style_16_cap);
    return half ? round_up_to_even(axis / 2) : axis;
}

bool coordinate_table_covers(std::uintptr_t image, unsigned axis) noexcept {
    return axis >= 3 && world_coordinates::live_capacity(image) >= required_coordinate_capacity(axis);
}

std::optional<std::array<char, multiplayer_fingerprint::simulation_digest_size>>
approved_network_session(std::uintptr_t game) noexcept {
    if (!network_simulation) return std::nullopt;
    const PreserveThreadState preserve;
    std::array<char, multiplayer_fingerprint::simulation_digest_size> digest{};
    if (network_simulation(game, digest.data(), digest.size()) != 1) return std::nullopt;
    return digest;
}

bool network_start(std::uint8_t flags) noexcept { return (flags & 0x14) == 4; }

}

unsigned maximum_side(const Profile& profile) noexcept {
    if (profile.style >= style_count || profile.slot >= slot_count ||
        profile.raw_size < 6 || profile.raw_size > maximum_axis ||
        (profile.style == 16 ? profile.style_16_cap < 6 || profile.style_16_cap > maximum_axis
                             : profile.style_16_cap != 0)) return 0;
    return effective_size(profile, false);
}

std::uint32_t Claims::claim(std::string_view owner, std::span<const Profile> profiles,
                            RONModBaseMapSizeProfilesConflictV1* conflict,
                            const std::function<std::uint32_t(bool first)>& reserve_hooks) {
    if (profiles.empty() || profiles.size() > style_count * slot_count) return RONMODBASE_HOOK_GROUP_REFUSED;
    decltype(claims_) pending;
    std::bitset<style_count * slot_count> seen;
    for (std::size_t index = 0; index < profiles.size(); ++index) {
        const auto& profile = profiles[index];
        if (!maximum_side(profile)) return RONMODBASE_HOOK_GROUP_REFUSED;
        const auto key = profile.style * slot_count + profile.slot;
        if (seen.test(key)) return RONMODBASE_HOOK_GROUP_REFUSED;
        seen.set(key);
        if (const auto earlier = claims_.find(key); earlier != claims_.end()) {
            const auto& value = earlier->second.profile;
            if (value.raw_size == profile.raw_size && value.style_16_cap == profile.style_16_cap) continue;
            if (conflict) {
                conflict->profile_index = static_cast<std::uint32_t>(index);
                earlier->second.owner.copy(conflict->owner, sizeof(conflict->owner) - 1);
            }
            return RONMODBASE_HOOK_GROUP_CONFLICT;
        }
        pending.emplace(key, Claim{profile, std::string(owner), {}});
    }
    for (const auto& entry : pending) {
        const auto& profile = entry.second.profile;
        const auto candidates = RONModBaseMapSizeRandomCandidatesV1(profile.style);
        if (!candidates) continue;
        for (unsigned style = 6; style < style_count; ++style) {
            if (!(candidates & (1u << style))) continue;
            const auto key = style * slot_count + profile.slot;
            const auto existing = claims_.find(key);
            const auto proposed = pending.find(key);
            const Profile* candidate = existing != claims_.end() ? &existing->second.profile :
                proposed != pending.end() ? &proposed->second.profile : nullptr;
            if (!candidate || candidate->raw_size != profile.raw_size || maximum_side(*candidate) < profile.raw_size)
                return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
        }
    }
    const auto result = reserve_hooks(claims_.empty());
    if (result != RONMODBASE_HOOK_GROUP_OK) return result;
    claims_.merge(pending);
    return RONMODBASE_HOOK_GROUP_OK;
}

std::vector<Profile> Claims::profiles() const {
    std::vector<Profile> result;
    result.reserve(claims_.size());
    for (const auto& entry : claims_) result.push_back(entry.second.profile);
    return result;
}

std::uint32_t Claims::set_label(std::string_view owner, unsigned style, unsigned slot, std::wstring_view text,
                                RONModBaseMapSizeProfilesConflictV1* conflict) {
    if (style >= style_count || slot >= slot_count || text.empty() || text.size() > map_size_label_limit ||
        std::ranges::any_of(text, [](wchar_t character) { return character < L' ' || character == 0x7f; }))
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto found = claims_.find(style * slot_count + slot);
    if (found == claims_.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    auto& claim = found->second;
    if (claim.owner != owner || (!claim.label.empty() && claim.label != text)) {
        if (conflict) claim.owner.copy(conflict->owner, sizeof(conflict->owner) - 1);
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    if (claim.label.empty()) claim.label.assign(text);
    return RONMODBASE_HOOK_GROUP_OK;
}

MenuLabels Claims::menu_labels() const noexcept {
    MenuLabels result{};
    for (const auto& entry : claims_) {
        const auto& claim = entry.second;
        result[claim.profile.style][claim.profile.slot] = claim.label;
    }
    return result;
}

std::string Claims::fingerprint(std::string_view owner) const {
    std::string result;
    for (const auto& entry : claims_) {
        const auto& claim = entry.second;
        if (claim.owner != owner) continue;
        const auto& row = claim.profile;
        result += "engine:map_size_profile=v1/" + std::to_string(row.style) + "/" + std::to_string(row.slot) +
                  "/" + std::to_string(row.raw_size) + "/" + std::to_string(row.style_16_cap) + "\n";
    }
    return result;
}

FreshStartScope::FreshStartScope(const void* eligible_game) noexcept
    : previous_(std::exchange(fresh_start, this)), game_(eligible_game) {}

FreshStartScope::~FreshStartScope() { fresh_start = previous_; }

void FreshStartScope::finish(std::uintptr_t base, bool initialized) noexcept {
    applied_world.reset();
    if (!initialized || !game_ || !start_.valid()) return;
    const auto world = reinterpret_cast<std::uintptr_t>(world_);
    const auto tiles = world && read<const void*>(base + world_rva) == world_
        ? read<std::uintptr_t>(world + 0x134) : 0;
    applied_world = AppliedWorld{base, game_, world_, tiles, {start_, ++world_revision, half_world_}};
}

Dispatch::~Dispatch() {
    auto* current = this;
    if (active.compare_exchange_strong(current, nullptr, std::memory_order_release)) applied_world.reset();
}

bool Dispatch::attach(std::uintptr_t base, std::span<const Profile> profiles, bool recording_ready,
                      bool menu_labels, const MenuLabels& custom_labels) noexcept {
    if (image_ || !base || profiles.empty()) return false;
    decltype(profiles_) pending{};
    unsigned largest{};
    for (const auto& profile : profiles) {
        const auto axis = maximum_side(profile);
        if (!axis) return false;
        largest = std::max(largest, axis);
        auto& existing = pending[profile.style][profile.slot];
        if (existing.raw_size) return false;
        existing = profile;
    }
    profiles_ = pending;
    image_ = base;
    recording_ready_ = recording_ready;
    labels_ready_ = menu_labels;
    largest_profile_axis_ = largest;
    if (labels_ready_) {
        for (const auto& profile : profiles) {
            auto& label = labels_[profile.style][profile.slot];
            make_menu_text(label[0], effective_size(profile, false), custom_labels[profile.style][profile.slot]);
            make_menu_text(label[1], effective_size(profile, true));
        }
    }
    Dispatch* previous{};
    if (active.compare_exchange_strong(previous, this, std::memory_order_release)) return true;
    image_ = 0;
    return false;
}

void Dispatch::make_menu_text(MenuText& label, unsigned axis, std::wstring_view custom) noexcept {
    // The native String borrows this immutable storage for the process lifetime.
    if (!custom.empty() && custom.size() <= map_size_label_limit) {
        std::ranges::copy(custom, label.text.begin());
        label.text[custom.size()] = L'\0';
    } else if (swprintf_s(label.text.data(), label.text.size(), L"%ux%u", axis, axis) < 0) return;
    using Construct = void* (__thiscall *)(void*, const wchar_t*);
    reinterpret_cast<Construct>(image_ + 0x61edd0)(label.native.data(), label.text.data());
}

const void* Dispatch::menu_label(std::uintptr_t setup, std::uintptr_t combo, unsigned slot) const noexcept {
    if (!recording_ready_ || !labels_ready_ || !setup || !combo || slot >= slot_count ||
        read<std::uintptr_t>(setup) != image_ + setup_vtable || read<std::uintptr_t>(setup + setup_sizes) != combo ||
        read<unsigned>(combo + combo_id) != 0x32) return nullptr;
    const auto styles = read<std::uintptr_t>(setup + setup_styles);
    const auto mode = read<std::uintptr_t>(setup + setup_mode);
    if (!styles || !mode || read<unsigned>(styles + combo_id) != 0x31 ||
        read<unsigned>(mode + combo_id) != 0x36 || read<unsigned>(mode + combo_selected) == 10)
        return nullptr;
    const auto style = read<unsigned>(styles + combo_selected);
    if (style >= style_count || !profiles_[style][slot].raw_size) return nullptr;
    const auto game = read<std::uintptr_t>(image_ + game_rva);
    if (!game) return nullptr;
    const auto& text = labels_[style][slot][(read<std::uint8_t>(game + 0x821) & 2) != 0];
    return text.native[0] ? text.native.data() : nullptr;
}

void Dispatch::label_loading_size(safetyhook::Context& context) noexcept {
    const auto* dispatch = active.load(std::memory_order_acquire);
    if (!dispatch || !dispatch->recording_ready_ || !dispatch->labels_ready_) return;
    const auto image = dispatch->image_;
    // Game::list_rules also serves the objectives dialog. Only LoadingWin requests
    // this preview, before Game::init has selected or allocated a fresh world.
    if (context.ecx != context.ebp - 0x24 || read<std::uintptr_t>(context.ebp + 4) != image + 0x434222) return;
    const auto game = read<std::uintptr_t>(image + game_rva);
    if (!game || (read<std::uint8_t>(game + 0x820) & 0x10) ||
        (read<std::uint8_t>(game + 0x821) & 0x18) || (read<std::uint8_t>(game + 0x822) & 0x8a)) return;
    const auto style = read<std::uint8_t>(game + 0x25);
    const auto slot = read<std::uint8_t>(game + 0x26);
    if (style >= style_count || slot >= slot_count || !dispatch->profiles_[style][slot].raw_size) return;
    const auto rows = read<std::uintptr_t>(image + sizes_rva + 0x10);
    if (!rows || read<unsigned>(image + sizes_rva + 4) != slot_count ||
        read<std::uintptr_t>(context.esp) != rows + 0x58u * slot) return;
    const auto& text = dispatch->labels_[style][slot][(read<std::uint8_t>(game + 0x821) & 2) != 0];
    if (text.native[0]) *reinterpret_cast<const void**>(context.esp) = text.native.data();
}

std::array<HookRequest, 2> Dispatch::loading_label_plans() {
    constexpr char loading_feature[] = "map_size_loading_label";
    return {{
        {"loading_size_label", 0x1935f7, {0xe8,0xb4,0xb8,0x48,0}, HookKind::mid_hook,
         reinterpret_cast<void*>(label_loading_size), nullptr, loading_feature, "ronmodbase"},
        {"loading_rules_caller", 0x43421d, {0xe8,0xce,0xf0,0xd5,0xff}, HookKind::guard,
         nullptr, nullptr, loading_feature, "ronmodbase"},
    }};
}

void Dispatch::label_closed_size(safetyhook::Context& context) noexcept {
    const auto* dispatch = active.load(std::memory_order_acquire);
    if (!dispatch || !context.ebx || context.ecx != context.ebp - 0x4c) return;
    const auto setup = read<std::uintptr_t>(context.ebp - 0x10);
    if (const auto label = dispatch->menu_label(setup, context.ebx, read<unsigned>(context.ebx + combo_selected)))
        *reinterpret_cast<const void**>(context.esp) = label;
}

void Dispatch::label_size_list(safetyhook::Context& context) noexcept {
    const auto* dispatch = active.load(std::memory_order_acquire);
    if (!dispatch || !context.esi || context.ecx != context.esi + combo_pulldown ||
        !context.edx || read<std::uintptr_t>(context.esp + 4) != context.edx + 0x24 ||
        read<unsigned>(context.esp) != read<unsigned>(context.edx + 0x18)) return;
    if (read<unsigned>(context.esi + combo_id) != 0x32) return;
    auto setup = read<std::uintptr_t>(context.esi + combo_parent);
    // Closed-field redraw is forwarded by SetupWinRules. The list is built
    // directly by its child combo, so resolve that one embedded parent here.
    if (setup && read<std::uintptr_t>(setup) == dispatch->image_ + setup_rules_vtable) {
        const auto parent = read<std::uintptr_t>(setup + combo_parent);
        if (!parent || parent + setup_rules != setup) return;
        setup = parent;
    }
    if (const auto label = dispatch->menu_label(setup, context.esi, read<unsigned>(context.esp)))
        *reinterpret_cast<const void**>(context.esp + 4) = label;
}

std::array<HookRequest, 2> Dispatch::menu_plans() {
    constexpr char menu_feature[] = "map_size_menu_labels";
    return {{
        {"setup_size_field_label", 0x1c4f85, {0xe8,0x26,0x9f,0x45,0}, HookKind::mid_hook,
         reinterpret_cast<void*>(label_closed_size), nullptr, menu_feature, "ronmodbase"},
        {"setup_size_dropdown_label", 0x127d3b, {0xe8,0xb0,0x06,0,0}, HookKind::mid_hook,
         reinterpret_cast<void*>(label_size_list), nullptr, menu_feature, "ronmodbase"},
    }};
}

void Dispatch::bind_network_simulation(multiplayer_fingerprint::ReadReplaySimulation reader) noexcept {
    network_simulation = reader;
}

void Dispatch::select(safetyhook::Context& context) noexcept {
    const auto* dispatch = active.load(std::memory_order_acquire);
    if (!dispatch) return;
    const auto image = dispatch->image_;
    if (!context.edi) {
        context.eip = image + initialization_error;
        return;
    }
    const auto slot = read<std::uint8_t>(context.edi + 0x26);
    if (slot >= slot_count || read<std::uint32_t>(image + sizes_rva + 4) != slot_count ||
        !read<std::uintptr_t>(image + sizes_rva + 0x10)) {
        context.eip = image + initialization_error;
        return;
    }
    if (!fresh_start || reinterpret_cast<std::uintptr_t>(fresh_start->game_) != context.edi) return;
    const auto style = read<std::uint8_t>(context.edi + 0x25);
    const auto flags = read<std::uint8_t>(context.edi + 0x820);
    const bool playback = (flags & 0x10) != 0;
    const auto replay = playback ? replay_playback::map_start_for_world(image, fresh_start->game_) : std::nullopt;
    if (playback && !replay) return;
    const bool half_world = (read<std::uint8_t>(context.edi + 0x821) & 2) != 0;
    if (replay && (!permits_replay(image, *replay) || replay->start.style != style || replay->start.slot != slot ||
                   replay->half_world != half_world)) {
        context.eip = image + initialization_error;
        return;
    }
    if (style >= style_count) return;
    const auto& profile = dispatch->profiles_[style][slot];
    if (!profile.raw_size) return;
    const auto axis = effective_size(profile, half_world);
    if (!dispatch->recording_ready_ || read<std::uintptr_t>(image + game_rva) != context.edi ||
        !coordinate_table_covers(image, axis)) {
        context.eip = image + initialization_error;
        return;
    }
    if (network_start(flags)) {
        fresh_start->network_digest_ = approved_network_session(context.edi);
        if (!fresh_start->network_digest_) {
            context.eip = image + initialization_error;
            return;
        }
    } else {
        fresh_start->network_digest_.reset();
    }
    fresh_start->start_ = {style, slot, static_cast<std::uint16_t>(axis)};
    fresh_start->half_world_ = half_world;
    fresh_start->world_ = nullptr;
    context.ebx = axis;
    context.eip = image + computed_size;
}

WorldAllocationScope::WorldAllocationScope(std::uintptr_t base, void* world) noexcept
    : previous_(std::exchange(allocating_world, this)), base_(base), world_(reinterpret_cast<std::uintptr_t>(world)) {}

WorldAllocationScope::~WorldAllocationScope() { allocating_world = previous_; }

bool WorldAllocationScope::current_world(const safetyhook::Context& context) noexcept {
    const auto* scope = allocating_world;
    return scope && scope->base_ && scope->world_ && scope->world_ == context.esi &&
           read<std::uintptr_t>(scope->base_ + world_rva) == scope->world_;
}

void WorldAllocationScope::deny(safetyhook::Context& context) noexcept {
    allocating_world->failed_ = true;
    context.eip = allocating_world->base_ + native_world_error;
}

void WorldAllocationScope::check_world_cells(safetyhook::Context& context) noexcept {
    // Cleanup frees the other buffers only if the WData array exists.
    if (!context.edi && current_world(context)) deny(context);
}

void WorldAllocationScope::check_buffer(safetyhook::Context& context) noexcept {
    if (!context.eax && current_world(context)) deny(context);
}

void WorldAllocationScope::check_player_buffers(safetyhook::Context& context) noexcept {
    if (!current_world(context)) return;
    for (unsigned player = 0; player < 8; ++player) {
        if (!read<std::uintptr_t>(context.esi + 0x13c + sizeof(std::uintptr_t) * player)) {
            deny(context);
            return;
        }
    }
}

void WorldAllocationScope::check_world_mask(safetyhook::Context& context) noexcept {
    if (current_world(context) && !read<std::uintptr_t>(context.esi + 0xf8)) deny(context);
}

void WorldAllocationScope::check_border_buffer(safetyhook::Context& context) noexcept {
    auto* scope = allocating_world;
    if (!scope || !scope->base_ || !scope->world_ || !context.edi ||
        read<std::uintptr_t>(scope->base_ + world_rva) != scope->world_ ||
        read<std::uintptr_t>(scope->base_ + borders_rva) != context.edi) return;
    const auto stride = read<unsigned>(scope->world_) + 1;
    auto* const length = reinterpret_cast<int*>(context.edi + 0x20);
    const auto buffer = read<std::uintptr_t>(context.edi + 0x2c);
    if (!buffer) {
        // Borders::close retains this array. Clear the unusable capacity so a later start can allocate again.
        *length = 0;
        *reinterpret_cast<unsigned*>(context.edi + 0x24) = 0;
    }
    if (!buffer || *length < static_cast<int>(stride * stride)) {
        scope->failed_ = true;
        context.eip = scope->base_ + native_borders_error;
    }
}

std::array<HookRequest, 11> WorldAllocationScope::plans() {
    return {{
        {"world_cells_allocation", 0x2b7860, {0x89,0xbe,0x34,0x01,0,0}, HookKind::mid_hook,
         reinterpret_cast<void*>(check_world_cells), nullptr, feature, "ronmodbase"},
        {"world_terrain_allocation", 0x2b7876, {0x03,0xc9,0x89,0x86,0x38,0x01,0,0}, HookKind::mid_hook,
         reinterpret_cast<void*>(check_buffer), nullptr, feature, "ronmodbase"},
        {"world_fog_allocation", 0x2b7892, {0x89,0x86,0x5c,0x01,0,0}, HookKind::mid_hook,
         reinterpret_cast<void*>(check_buffer), nullptr, feature, "ronmodbase"},
        {"world_sight_allocation", 0x2b78ae, {0x89,0x86,0x60,0x01,0,0}, HookKind::mid_hook,
         reinterpret_cast<void*>(check_buffer), nullptr, feature, "ronmodbase"},
        {"world_territory_allocation", 0x2b78ca, {0x89,0x86,0x64,0x01,0,0}, HookKind::mid_hook,
         reinterpret_cast<void*>(check_buffer), nullptr, feature, "ronmodbase"},
        {"world_auxiliary_allocation", 0x2b78e6, {0x89,0x86,0x68,0x01,0,0}, HookKind::mid_hook,
         reinterpret_cast<void*>(check_buffer), nullptr, feature, "ronmodbase"},
        {"world_player_allocations", 0x2b7a8d, {0x83,0xbe,0x34,0x01,0,0,0}, HookKind::mid_hook,
         reinterpret_cast<void*>(check_player_buffers), nullptr, feature, "ronmodbase"},
        {"world_mask_allocation", 0x2b7acf, {0x8b,0x4d,0xf4,0x33,0xc0}, HookKind::mid_hook,
         reinterpret_cast<void*>(check_world_mask), nullptr, feature, "ronmodbase"},
        {"world_allocation_error_epilogue", native_world_error,
         {0xb8,0x01,0,0,0,0x8b,0x4d,0xf4,0x64,0x89,0x0d,0,0,0,0,0x5f,0x5e,0x5b,0x8b,0xe5,0x5d,0xc2,0x08,0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"world_border_buffer_allocation", 0x48345b, {0x33,0xc0,0x39,0x47,0x20}, HookKind::mid_hook,
         reinterpret_cast<void*>(check_border_buffer), nullptr, feature, "ronmodbase"},
        {"world_border_buffer_error", native_borders_error,
         {0xbe,0x01,0,0,0,0xeb,0x02,0x33,0xf6,0xc7,0x45,0xfc,0xff,0xff,0xff,0xff,0x8d,0x4d,0xc8,
          0xe8,0xea,0x99,0x19,0,0x8b,0x4d,0xf4,0x8b,0xc6,0x5f,0x64,0x89,0x0d,0,0,0,0,0x5e,0x8b,0xe5,0x5d,0xc3},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}

int WorldAllocationScope::initialize(std::uintptr_t base, void* world, int width, int height, bool guarded) {
    using Native = int (__thiscall *)(void*, std::uint16_t, std::uint16_t);
    int result;
    bool allocation_failed;
    {
        WorldAllocationScope allocation(guarded ? base : 0, world);
        result = reinterpret_cast<Native>(base + native_world_init)(
            world, static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height));
        allocation_failed = allocation.failed();
    }
    if (allocation_failed) {
        using Close = void (__thiscall *)(void*);
        reinterpret_cast<Close>(base + native_world_close)(world);
        runtime_event("Map size profile: native world allocation failed");
        return 1;
    }
    return result;
}

__declspec(noinline) int __fastcall Dispatch::validate_world(void* world, void*, int width, int height) {
    const auto base = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - world_call - 5;
    const auto side = fresh_start ? fresh_start->start_.side : 0;
    if (side) {
        const auto axis = static_cast<unsigned>(side);
        const auto game = reinterpret_cast<std::uintptr_t>(fresh_start->game_);
        if (read<std::uintptr_t>(base + game_rva) != game || !world ||
            read<void*>(base + world_rva) != world || width != static_cast<int>(axis) ||
            height != static_cast<int>(axis) || !coordinate_table_covers(base, axis) ||
            read<std::uint8_t>(game + 0x25) != fresh_start->start_.style ||
            read<std::uint8_t>(game + 0x26) != fresh_start->start_.slot ||
            ((read<std::uint8_t>(game + 0x821) & 2) != 0) != fresh_start->half_world_) return 1;
        const auto network = network_start(read<std::uint8_t>(game + 0x820));
        if (network != fresh_start->network_digest_.has_value() ||
            (network && approved_network_session(game) != fresh_start->network_digest_)) return 1;
    }
    const auto result = WorldAllocationScope::initialize(base, world, width, height, side != 0);
    if (side && !result) fresh_start->world_ = world;
    return result;
}

bool Dispatch::permits_scenario_map(std::uintptr_t base, unsigned width, unsigned height) noexcept {
    const auto axis = std::max(width, height);
    if (width < 3 || height < 3 || axis > maximum_axis || !coordinate_table_covers(base, axis)) return false;
    if (axis <= 140) return true;
    const auto* dispatch = active.load(std::memory_order_acquire);
    return dispatch && dispatch->image_ == base && axis <= dispatch->largest_profile_axis_;
}

bool Dispatch::permits_saved_map(std::uintptr_t base, const void* game, unsigned width, unsigned height) noexcept {
    if (!game || read<const void*>(base + game_rva) != game || width < 3 || height < 3 ||
        width > maximum_axis || height > maximum_axis || !coordinate_table_covers(base, std::max(width, height)))
        return false;
    if (std::max(width, height) <= 140) return true;
    const auto* dispatch = active.load(std::memory_order_acquire);
    if (!dispatch || dispatch->image_ != base || width != height) return false;
    const auto address = reinterpret_cast<std::uintptr_t>(game);
    const auto style = read<std::uint8_t>(address + 0x25);
    const auto slot = read<std::uint8_t>(address + 0x26);
    if (style >= style_count || slot >= slot_count) return false;
    const auto& profile = dispatch->profiles_[style][slot];
    const auto half = (read<std::uint8_t>(address + 0x821) & 2) != 0;
    return profile.raw_size && effective_size(profile, half) == width;
}

bool Dispatch::permits_replay(std::uintptr_t base, ReplayStart replay) noexcept {
    const auto* dispatch = active.load(std::memory_order_acquire);
    if (!dispatch || dispatch->image_ != base || !dispatch->recording_ready_ || !replay.start.valid()) return false;
    const auto& profile = dispatch->profiles_[replay.start.style][replay.start.slot];
    return profile.raw_size && effective_size(profile, replay.half_world) == replay.start.side;
}

RecordingObservation Dispatch::observe_recording(std::uintptr_t base, const void* game) noexcept {
    const auto* dispatch = active.load(std::memory_order_acquire);
    if (!dispatch || dispatch->image_ != base || !applied_world) return {};
    const auto& applied = *applied_world;
    const auto world = reinterpret_cast<std::uintptr_t>(applied.world);
    const auto game_address = reinterpret_cast<std::uintptr_t>(game);
    const auto& profile = applied.profile.start;
    if (applied.image != base || !game || !world || !applied.tiles || applied.game != game ||
        read<const void*>(base + game_rva) != game || read<const void*>(base + world_rva) != applied.world ||
        read<std::uintptr_t>(world + 0x134) != applied.tiles ||
        read<int>(world) != profile.side || read<int>(world + 4) != profile.side ||
        read<std::uint8_t>(game_address + 0x25) != profile.style ||
        read<std::uint8_t>(game_address + 0x26) != profile.slot ||
        ((read<std::uint8_t>(game_address + 0x821) & 2) != 0) != applied.profile.half_world)
        return {false, {}};
    return {true, applied.profile};
}

void Dispatch::preserve_replay_half(safetyhook::Context& context) noexcept {
    const auto* dispatch = active.load(std::memory_order_acquire);
    if (!dispatch) return;
    const auto start = replay_playback::map_start_for_world(dispatch->image_, reinterpret_cast<const void*>(context.esi));
    if (start && start->half_world) context.eip = dispatch->image_ + replay_after_half_reset;
}

std::array<HookRequest, 4> Dispatch::random_selector_plans(std::uintptr_t base) {
    constexpr std::uint32_t selector_rva = 0x2a1340;
    constexpr std::uint8_t original[]{
#include "map_size_random_selector.inc"
    };
    constexpr std::array relocations{0x2a13aa, 0x2a13af, 0x2a13c2, 0x2a1402, 0x2a1430,
        0x2a1442, 0x2a1472, 0x2a1497, 0x2a14b2, 0x2a14e2, 0x2a150c, 0x2a1510, 0x2a1514, 0x2a1518, 0x2a151c, 0x2a1520};
    const auto rebase = [base](std::uint8_t* operand_location) {
        std::uint32_t operand{};
        std::memcpy(&operand, operand_location, sizeof(operand));
        operand += static_cast<std::uint32_t>(base) - 0x400000;
        std::memcpy(operand_location, &operand, sizeof(operand));
    };
    std::vector<std::uint8_t> selector(std::begin(original), std::end(original));
    for (const auto rva : relocations) rebase(selector.data() + (rva - selector_rva));

    std::vector<std::uint8_t> game_args{0x0f,0xb6,0x4a,0x25,0xe8,0x56,0x76,0x11,0,0x8b,0x0d,
        0x88,0x61,0xc0,0,0x89,0x41,0x30};
    std::vector<std::uint8_t> setup_args{0x8b,0x0d,0x88,0x61,0xc0,0,0x8b,0x49,0x30,0xe8,0x1d,0x43,0x0f,0,
        0x8b,0x0d,0x88,0x61,0xc0,0,0x56,0x6a,0xff,0x8b,0x50,0x10,0x89,0x51,0x30};
    rebase(game_args.data() + 11);
    rebase(setup_args.data() + 2);
    rebase(setup_args.data() + 16);
    return {{
        {"map_size_random_selector", selector_rva, std::move(selector), HookKind::guard,
         nullptr, nullptr, feature, "ronmodbase"},
        {"map_size_random_args", 0x189ce1, std::move(game_args), HookKind::guard,
         nullptr, nullptr, feature, "ronmodbase"},
        {"map_size_random_setup", 0x1ac625, std::move(setup_args), HookKind::guard,
         nullptr, nullptr, feature, "ronmodbase"},
        {"map_size_random_factory", 0x2a096e, {0x83,0xf8,0x06,0x7d,0x05,0xe8,0xc8,0x09,0,0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}

std::array<HookRequest, 8> Dispatch::plans(std::uintptr_t base) {
    return {{
        {"map_size_rule_slot", 0x18cdb4, {0x0f,0xb6,0x47,0x26,0x6b,0xc8,0x58}, HookKind::mid_hook,
         reinterpret_cast<void*>(select), nullptr, feature, "ronmodbase"},
        {"map_size_world_init", world_call, {0xe8,0xef,0xa6,0x12,0x00}, HookKind::bytes, nullptr, nullptr,
         feature, "ronmodbase", selection_call::bytes(base + world_call, reinterpret_cast<std::uintptr_t>(validate_world))},
        {"map_size_ready", computed_size, {0x85,0xf6,0x75,0x2e}, HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"map_size_error", initialization_error, {0xb8,0x01,0,0,0}, HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"map_size_world_arguments", 0x18cffa, {0x53,0x53}, HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"map_size_world_result", 0x18d001, {0x85,0xc0,0x0f,0x85,0x05,0xf7,0xff,0xff},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"replay_map_size_half_reset", static_cast<std::uint32_t>(replay_half_reset), {0x80,0xa6,0x21,0x08,0,0,0xfd},
         HookKind::mid_hook, reinterpret_cast<void*>(preserve_replay_half), nullptr, feature, "ronmodbase"},
        {"replay_map_size_half_continuation", static_cast<std::uint32_t>(replay_after_half_reset),
         {0x83,0xbe,0x1c,0x08,0,0,0}, HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}

}
