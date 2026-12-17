#pragma once

#include "hooks/manager.hpp"
#include "fixes/multiplayer_fingerprint/replay_lobby.hpp"
#include <RoNFixes/map_size_profiles.h>

#include <array>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace rf::map_size_profiles {

inline constexpr unsigned style_count = 23;
inline constexpr unsigned slot_count = 7;
inline constexpr unsigned maximum_axis = 495;
inline constexpr unsigned required_coordinate_capacity(unsigned axis) noexcept { return axis * 48 + 1; }

using Profile = RONModBaseMapSizeProfileV1;
constexpr unsigned map_size_label_limit = 48;
using MenuLabels = std::array<std::array<std::wstring_view, slot_count>, style_count>;
unsigned maximum_side(const Profile& profile) noexcept;

// Claims are made on the bootstrap thread. An unaccepted batch changes no rows.
class Claims {
public:
    std::uint32_t claim(std::string_view owner, std::span<const Profile> profiles,
                        RONModBaseMapSizeProfilesConflictV1* conflict,
                        const std::function<std::uint32_t(bool first)>& reserve_hooks);
    std::vector<Profile> profiles() const;
    std::uint32_t set_label(std::string_view owner, unsigned style, unsigned slot, std::wstring_view text,
                            RONModBaseMapSizeProfilesConflictV1* conflict);
    MenuLabels menu_labels() const noexcept;
    std::string fingerprint(std::string_view owner) const;
    bool empty() const noexcept { return claims_.empty(); }

private:
    struct Claim {
        Profile profile;
        std::string owner;
        std::wstring label;
    };
    std::map<unsigned, Claim> claims_;
};

struct RecordedStart {
    std::uint8_t style{};
    std::uint8_t slot{};
    std::uint16_t side{};

    constexpr bool valid() const noexcept {
        return style < style_count && slot < slot_count && side >= 3 && side <= maximum_axis;
    }
    bool operator==(const RecordedStart&) const = default;
};

struct ReplayStart {
    RecordedStart start;
    bool half_world{};
};

struct LiveStart {
    RecordedStart start;
    std::uint64_t revision{};
    bool half_world{};
    bool operator==(const LiveStart&) const = default;
};

struct RecordingObservation {
    bool consistent{true};
    std::optional<LiveStart> applied;
};

// A caller marks a normal fresh start at the shared Game::run boundary.
// Nested initialization can never inherit a different game's claim.
class FreshStartScope {
public:
    explicit FreshStartScope(const void* eligible_game) noexcept;
    ~FreshStartScope();
    FreshStartScope(const FreshStartScope&) = delete;
    FreshStartScope& operator=(const FreshStartScope&) = delete;
    void finish(std::uintptr_t base, bool initialized) noexcept;

private:
    FreshStartScope* previous_;
    const void* game_;
    void* world_{};
    RecordedStart start_{};
    bool half_world_{};
    std::optional<std::array<char, multiplayer_fingerprint::simulation_digest_size>> network_digest_;
    friend class Dispatch;
};

// Arm allocation checks only for callers that handle the native failure.
class WorldAllocationScope {
public:
    WorldAllocationScope(std::uintptr_t base, void* world) noexcept;
    ~WorldAllocationScope();
    WorldAllocationScope(const WorldAllocationScope&) = delete;
    WorldAllocationScope& operator=(const WorldAllocationScope&) = delete;
    bool failed() const noexcept { return failed_; }
    static std::array<HookRequest, 11> plans();
    static int initialize(std::uintptr_t base, void* world, int width, int height, bool guarded);

private:
    static bool current_world(const safetyhook::Context& context) noexcept;
    static void deny(safetyhook::Context& context) noexcept;
    static void check_world_cells(safetyhook::Context& context) noexcept;
    static void check_buffer(safetyhook::Context& context) noexcept;
    static void check_player_buffers(safetyhook::Context& context) noexcept;
    static void check_world_mask(safetyhook::Context& context) noexcept;
    static void check_border_buffer(safetyhook::Context& context) noexcept;

    WorldAllocationScope* previous_;
    std::uintptr_t base_;
    std::uintptr_t world_;
    bool failed_{};
};

class Dispatch {
public:
    ~Dispatch();
    Dispatch() = default;
    Dispatch(const Dispatch&) = delete;
    Dispatch& operator=(const Dispatch&) = delete;

    bool attach(std::uintptr_t base, std::span<const Profile> profiles, bool recording_ready = true,
                bool menu_labels = false, const MenuLabels& custom_labels = {}) noexcept;
    static void bind_network_simulation(multiplayer_fingerprint::ReadReplaySimulation reader) noexcept;
    static std::array<HookRequest, 8> plans(std::uintptr_t base);
    static std::array<HookRequest, 2> menu_plans();
    static std::array<HookRequest, 2> loading_label_plans();
    static std::array<HookRequest, 4> random_selector_plans(std::uintptr_t base);
    static bool permits_replay(std::uintptr_t base, ReplayStart replay) noexcept;
    static bool permits_saved_map(std::uintptr_t base, const void* game, unsigned width, unsigned height) noexcept;
    static bool permits_scenario_map(std::uintptr_t base, unsigned width, unsigned height) noexcept;
    static RecordingObservation observe_recording(std::uintptr_t base, const void* game) noexcept;

private:
    static void select(safetyhook::Context& context) noexcept;
    static void preserve_replay_half(safetyhook::Context& context) noexcept;
    static void label_loading_size(safetyhook::Context& context) noexcept;
    static void label_closed_size(safetyhook::Context& context) noexcept;
    static void label_size_list(safetyhook::Context& context) noexcept;
    const void* menu_label(std::uintptr_t setup, std::uintptr_t combo, unsigned slot) const noexcept;

    struct MenuText {
        std::array<wchar_t, map_size_label_limit + 1> text{};
        std::array<std::uint32_t, 5> native{};
    };
    void make_menu_text(MenuText& label, unsigned axis, std::wstring_view custom = {}) noexcept;
    static int __fastcall validate_world(void* world, void*, int width, int height);

    std::uintptr_t image_{};
    bool recording_ready_{};
    bool labels_ready_{};
    unsigned largest_profile_axis_{};
    std::array<std::array<std::array<MenuText, 2>, slot_count>, style_count> labels_{};
    std::array<std::array<Profile, slot_count>, style_count> profiles_{};
};

}
