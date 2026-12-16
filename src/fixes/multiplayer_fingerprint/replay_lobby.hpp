#pragma once

#include <cstdint>

namespace rf::multiplayer_fingerprint {

inline constexpr char bind_replay_lobby_export[] = "RoNModBasePluginBindReplayLobbyV1";
inline constexpr char consume_replay_lobby_export[] = "RoNModBasePluginConsumeReplayLobbyV1";
inline constexpr char read_replay_simulation_export[] = "RoNModBasePluginReadReplaySimulationV1";
inline constexpr char read_host_authority_export[] = "RoNModBasePluginReadHostAuthorityV1";
inline constexpr std::uint32_t simulation_digest_size = 64;

enum class ReplayOffer : std::uint32_t { ordinary, pending, refused, verified };

// The provider receives the effective, unbound simulation SHA-256. A verified
// offer supplies 64 lowercase hex characters for an independently admitted local
// replay manifest. It must not echo the owner's lobby property.
using ReadReplayOffer = ReplayOffer (__stdcall *)(const char* simulation, char* manifest) noexcept;
using BindReplayLobby = std::uint32_t (__stdcall *)(ReadReplayOffer provider) noexcept;
using ConsumeReplayLobby = std::uint32_t (__stdcall *)(const char* manifest, std::uint32_t size) noexcept;

// Copies the unbound SHA-256 for the matching Game while its approved native
// invocation is active on this thread. Output is exactly 64 bytes.
using ReadReplaySimulation = std::uint32_t (__stdcall *)(std::uintptr_t game, char* output, std::uint32_t size) noexcept;

struct HostAuthority {
    std::int32_t seat{-1};
    std::uint32_t can_publish{};
};

struct HostAuthorityGrant {
    std::int32_t seat{-1};
    bool can_publish{};

    HostAuthority observe(bool retained_original_owner, bool regular_local_seat) noexcept {
        can_publish = can_publish && retained_original_owner;
        return {seat, can_publish && regular_local_seat && seat >= 0 ? 1u : 0u};
    }
};

// Returns 1 throughout an admitted network run, including when its role is no
// longer available for publication. The original playing seat never migrates.
using ReadHostAuthority = std::uint32_t (__stdcall *)(std::uintptr_t game, HostAuthority* role) noexcept;

}
