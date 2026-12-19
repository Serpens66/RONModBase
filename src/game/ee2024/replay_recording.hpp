#pragma once

#include "replay_playback.hpp"
#include "mods/replay_artifact.hpp"
#include "mods/gameplay_input_observation.hpp"
#include <memory>

namespace rf::replay_recording {

struct Capture {
    std::string executable_sha256;
    std::string simulation_sha256;
    std::string selected_packages_sha256;
    command_framing::PacketFormat format;
    std::vector<host_commands::Schema> schemas;
    std::filesystem::path private_path;
    std::filesystem::path original_path;
    std::vector<replay_archive::ObservedInput> observed_inputs;
    std::optional<object_capacity::Layout> object_layout;
    std::optional<map_size_profiles::RecordedStart> map_start;
    std::shared_ptr<const replay_archive::BhsBundle> bhs_bundle;

    replay_archive::Session session() const noexcept {
        return {executable_sha256, simulation_sha256, selected_packages_sha256, observed_inputs, object_layout,
                map_start, bhs_bundle.get()};
    }
};

// The caller must additionally prove that this native output closed and was
// successfully promoted. The gzip trailer carries the verified raw byte count.
std::optional<Capture> take_verified_capture(std::uintptr_t output, std::uint32_t raw_size) noexcept;
std::uint32_t __stdcall wants_promotion(std::uintptr_t output) noexcept;
void __stdcall finish_promotion(const mods::ReplayArtifactCompletion* completion) noexcept;

void __stdcall observe_gameplay_input(RoNFixesModFileSource source, const std::uint8_t* bytes,
                                      std::uint32_t count) noexcept;

void bind_network_simulation(multiplayer_fingerprint::ReadReplaySimulation reader) noexcept;
// After native initialization, supply the session's immutable source bundle.
// Success with an empty pointer means the native recording needs no separate
// BHS sources. Failure prevents promotion of an incomplete recording.
using ReadBhsBundle = bool (*)(std::uintptr_t game, std::shared_ptr<const replay_archive::BhsBundle>& bundle) noexcept;
void bind_bhs_sources(ReadBhsBundle reader) noexcept;

// Reserve alongside the base replay reader, which owns the wide string guard.
// Keep the native path until startup has an effective inventory and promotion provider.
std::vector<HookRequest> reserve_plans(std::uintptr_t base, replay_playback::CurrentSession session);
void configure(std::span<const host_commands::Registration> installed, replay_playback::PackageEnvironment packages);

std::vector<HookRequest> plans(std::uintptr_t base, replay_playback::CurrentSession session,
                              std::span<const host_commands::Registration> installed,
                              replay_playback::PackageEnvironment packages = {});

}
