#pragma once

#include "mods/replay_archive.hpp"
#include "mods/gameplay_inventory.hpp"
#include "mods/gameplay_input_observation.hpp"
#include <array>
#include <memory>
#include "replay_header.hpp"
#include "fixes/multiplayer_fingerprint/replay_lobby.hpp"

namespace rf::replay_playback {

// The provider returns the authoritative current session digests. Returned views
// must remain valid while the replay opener runs on the game thread.
using CurrentSession = replay_archive::Session (*)() noexcept;
// For network forwarding, require the current agreement for this exact recording
// manifest, which binds the payload, packet format and required command schemas.
using NetworkAgreement = bool (*)(std::string_view manifest_sha256,
                                   std::span<const host_commands::Schema> required) noexcept;

// Bind after the hook group and fingerprint plugin have both started.
bool bind_network_lobby(multiplayer_fingerprint::BindReplayLobby bind,
                        multiplayer_fingerprint::ConsumeReplayLobby consume) noexcept;

// The file-consumption owner must deliver exact buffers on the game thread.
void enable_gameplay_input_observation(bool enabled) noexcept;
void enable_setup_script_restore(bool enabled) noexcept;
void enable_bhs_restore(bool enabled) noexcept;
std::array<HookRequest, 3> setup_script_plans(std::uintptr_t base);
void observe_gameplay_input(RoNFixesModFileSource source, const std::uint8_t* bytes, std::uint32_t count) noexcept;

// The base replay reader reserves this dependency for setup and recording.
inline constexpr unsigned wide_string_assign_rva = 0x61dc60;
HookRequest wide_string_assign_guard();

// The active archive can supply its limits only to its own game and save stream.
std::optional<object_capacity::Layout> object_layout_for_world(std::uintptr_t base, const void* game) noexcept;
bool is_playback_stream(std::uintptr_t base, const void* stream) noexcept;
std::optional<map_size_profiles::ReplayStart> map_start_for_world(std::uintptr_t base, const void* game) noexcept;
std::optional<object_capacity::Layout> object_layout_for_load(std::uintptr_t base, const void* stream) noexcept;

struct BhsReplayStart {
    bool starts_from_save;
    std::shared_ptr<const replay_archive::BhsBundle> bundle;
};

// Fresh recordings can supply verified sources. Embedded saves restore the native
// registry and the RONModBase execution state through the save loader.
std::optional<BhsReplayStart> bhs_start_for_game(std::uintptr_t base, const void* game) noexcept;
// The execution owner confirms successful compilation before packets may run.
void confirm_bhs_start(std::uintptr_t base, const void* game) noexcept;

struct PackageEnvironment {
    std::filesystem::path game_exe;
    bool additive_mods{};
    bool xml_patches{};
    std::shared_ptr<const mods::GameplayInventory> gameplay_inventory;
};

// Resolve on the game thread using the same installed roots and XML-loader
// configuration on both the recording and playback paths.
std::string selected_packages_fingerprint(std::uintptr_t base, const PackageEnvironment& packages,
                                          const replay_header::Selection& selection,
                                          bool measure = true);

// Measure the native package stack after the game has activated its selections.
std::string current_gameplay_fingerprint(std::uintptr_t base, const PackageEnvironment& packages);

void configure(std::span<const host_commands::Registration> installed, PackageEnvironment packages);

std::vector<HookRequest> plans(std::uintptr_t base, CurrentSession session,
                               std::span<const host_commands::Registration> installed,
                               NetworkAgreement network_agreement = nullptr, PackageEnvironment packages = {});

}
