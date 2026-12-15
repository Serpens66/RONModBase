#include "game/ee2024/map_size_profiles.hpp"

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
constexpr std::uintptr_t sizes_rva = 0xa7fc98;
constexpr std::uint32_t world_call = 0x18cffc;
constexpr std::uintptr_t native_world_init = 0x2b76f0;
constexpr std::uintptr_t computed_size = 0x18ce0b;
constexpr std::uintptr_t initialization_error = 0x18c70e;
constexpr std::uintptr_t replay_half_reset = 0x186f81;
constexpr std::uintptr_t replay_after_half_reset = 0x186f88;
constexpr std::uintptr_t setup_vtable = 0x73ab44;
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
        pending.emplace(key, Claim{profile, std::string(owner)});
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
                      bool menu_labels) noexcept {
    if (image_ || !base || profiles.empty()) return false;
    decltype(profiles_) pending{};
    for (const auto& profile : profiles) {
        if (!maximum_side(profile)) return false;
        auto& existing = pending[profile.style][profile.slot];
        if (existing.raw_size) return false;
        existing = profile;
    }
    profiles_ = pending;
    image_ = base;
    recording_ready_ = recording_ready;
    labels_ready_ = menu_labels;
    if (labels_ready_) {
        for (const auto& profile : profiles) {
            auto& label = labels_[profile.style][profile.slot];
            make_menu_text(label[0], effective_size(profile, false));
            make_menu_text(label[1], effective_size(profile, true));
        }
    }
    Dispatch* previous{};
    if (active.compare_exchange_strong(previous, this, std::memory_order_release)) return true;
    image_ = 0;
    return false;
}

void Dispatch::make_menu_text(MenuText& label, unsigned axis) noexcept {
    // At most "495x495" plus a terminator. The native String borrows the
    // immutable storage from the host registry, which is pinned for the process.
    if (swprintf_s(label.text.data(), label.text.size(), L"%ux%u", axis, axis) < 0) return;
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
    const auto setup = read<std::uintptr_t>(context.esi + combo_parent);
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
    using Native = int (__thiscall *)(void*, std::uint16_t, std::uint16_t);
    const auto result = reinterpret_cast<Native>(base + native_world_init)(
        world, static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height));
    if (side && !result) fresh_start->world_ = world;
    return result;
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
