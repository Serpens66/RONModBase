#pragma once

#include <cstdint>

namespace rf::multiplayer_fingerprint {

inline constexpr char bind_bhs_lobby_export[] = "RoNModBasePluginBindBhsLobbyV1";
enum class BhsLobbyOffer : std::uint32_t { ordinary, pending, refused, verified };

struct BhsLobbyQuery {
    const char* lobby;
    const char* owner;
    const char* local;
    const char* selection;
    // Non-null for an admitted replay. Its archived order takes precedence over the live profile.
    const char* replay_manifest;
    // The setup selection includes binary fields and embedded NULs.
    std::uint32_t selection_size;
    // A native start check may only use previously prepared lobby evidence.
    bool read_only;
};

// Strings are borrowed during the callback. Report verified only after the
// local peer pins the complete source bundle and checks its effective order.
// A verified digest is 64 lowercase hex characters, without a terminator.
using ReadBhsLobbyOffer = BhsLobbyOffer (__stdcall *)(const BhsLobbyQuery*, char* digest) noexcept;
// Called only for a matched current lobby round, immediately before native entry.
// Bind the admitted session to the game and return zero if it can no longer run.
using ConsumeBhsLobbyOffer = std::uint32_t (__stdcall *)(std::uintptr_t game, const char* digest,
                                                         std::uint32_t size) noexcept;
using BindBhsLobby = std::uint32_t (__stdcall *)(ReadBhsLobbyOffer, ConsumeBhsLobbyOffer) noexcept;

inline constexpr char bind_bhs_transfer_export[] = "RoNModBasePluginBindBhsTransferV1";
// Host only. Verified supplies a borrowed encoded source bundle, valid until the
// next provider invocation. Pending withdraws any earlier startup approval.
using ReadHostBhsBundle = BhsLobbyOffer (__stdcall *)(const BhsLobbyQuery*, const std::uint8_t**,
                                                    std::uint32_t*) noexcept;
// A null bundle means an ordinary network game. Never use a guest's local
// automatic-script profile for this game. The bytes are borrowed for this call.
using ConsumeWireBhsBundle = std::uint32_t (__stdcall *)(std::uintptr_t game, const std::uint8_t*,
                                                        std::uint32_t) noexcept;
using BindBhsTransfer = std::uint32_t (__stdcall *)(ReadHostBhsBundle, ConsumeWireBhsBundle) noexcept;

}
