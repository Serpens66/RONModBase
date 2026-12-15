#pragma once

#include "hooks/manager.hpp"
#include "fixes/multiplayer_fingerprint/replay_lobby.hpp"
#include <RoNFixes/map_size_profiles.h>

#include <array>
#include <functional>
#include <map>
#include <optional>
#include <span>

namespace rf::map_size_profiles {

inline constexpr unsigned style_count = 23;
inline constexpr unsigned slot_count = 7;
inline constexpr unsigned maximum_axis = 495;
inline constexpr unsigned required_coordinate_capacity(unsigned axis) noexcept { return axis * 48 + 1; }

using Profile = RONModBaseMapSizeProfileV1;
unsigned maximum_side(const Profile& profile) noexcept;

// Claims are made on the bootstrap thread. An unaccepted batch changes no rows.
class Claims {
public:
    std::uint32_t claim(std::string_view owner, std::span<const Profile> profiles,
                        RONModBaseMapSizeProfilesConflictV1* conflict,
                        const std::function<std::uint32_t(bool first)>& reserve_hooks);
    std::vector<Profile> profiles() const;
    std::string fingerprint(std::string_view owner) const;
    bool empty() const noexcept { return claims_.empty(); }

private:
    struct Claim {
        Profile profile;
        std::string owner;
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

class Dispatch {
public:
    ~Dispatch();
    Dispatch() = default;
    Dispatch(const Dispatch&) = delete;
    Dispatch& operator=(const Dispatch&) = delete;

    bool attach(std::uintptr_t base, std::span<const Profile> profiles, bool recording_ready = true,
                bool menu_labels = false) noexcept;
    static void bind_network_simulation(multiplayer_fingerprint::ReadReplaySimulation reader) noexcept;
    static std::array<HookRequest, 8> plans(std::uintptr_t base);
    static std::array<HookRequest, 2> menu_plans();
    static bool permits_replay(std::uintptr_t base, ReplayStart replay) noexcept;
    static RecordingObservation observe_recording(std::uintptr_t base, const void* game) noexcept;

private:
    static void select(safetyhook::Context& context) noexcept;
    static void preserve_replay_half(safetyhook::Context& context) noexcept;
    static void label_closed_size(safetyhook::Context& context) noexcept;
    static void label_size_list(safetyhook::Context& context) noexcept;
    const void* menu_label(std::uintptr_t setup, std::uintptr_t combo, unsigned slot) const noexcept;

    struct MenuText {
        std::array<wchar_t, 9> text{};
        std::array<std::uint32_t, 5> native{};
    };
    void make_menu_text(MenuText& label, unsigned axis) noexcept;
    static int __fastcall validate_world(void* world, void*, int width, int height);

    std::uintptr_t image_{};
    bool recording_ready_{};
    bool labels_ready_{};
    std::array<std::array<std::array<MenuText, 2>, slot_count>, style_count> labels_{};
    std::array<std::array<Profile, slot_count>, style_count> profiles_{};
};

}
