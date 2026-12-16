#pragma once

#include "hooks/manager.hpp"
#include "fixes/multiplayer_fingerprint/replay_lobby.hpp"
#include <RoNFixes/replay_commands.h>
#include <RoNFixes/simulation.h>
#include <RoNFixes/virtual_address_space.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace rf::host_commands {

inline constexpr std::uint8_t opcode = 0x52;
inline constexpr int header_size = 5;

struct Context {
    std::uint32_t stamp;
    int seat;
    std::int32_t simulation_frame{-1};
};

// Execution runs synchronously in the native game or replay. Return false for a malformed body.
// A valid command with an obsolete target returns true without applying an effect.
using Handler = bool (*)(const Context&, std::span<const std::uint8_t>) noexcept;
using BodyValidator = bool (*)(std::span<const std::uint8_t>) noexcept;

struct Schema {
    std::uint8_t kind;
    std::uint8_t version;
};

struct Registration {
    std::uint8_t kind;
    std::uint8_t version;
    Handler handler;
    BodyValidator validate_body{};
    RONModBaseReplayCommandV1 replay{};
    bool simulation_scope{}; // Explicit opt-in for trusted internal handlers.
    RONModBaseSimulationCommandV1 simulation{};
    bool sender_claimed{};

    bool uses_simulation_scope() const noexcept { return simulation_scope || simulation.execute; }

    bool has_handler() const noexcept;
    bool has_validator() const noexcept;
    bool validates(std::span<const std::uint8_t> body) const noexcept;
    bool execute(const Context& context, std::span<const std::uint8_t> body) const noexcept;
};

std::size_t encode(std::uint8_t kind, std::uint8_t version, std::span<const std::uint8_t> body,
                   std::span<std::uint8_t> output) noexcept;

// Set on the simulation thread after opening a replay. An empty list denotes a
// stock replay, which can run stock commands but has no host command schemas.
void begin_replay(std::span<const Schema> required, bool verified_archive = false) noexcept;
// Bound to the host-selected fingerprint provider before the game starts.
void bind_network_simulation(multiplayer_fingerprint::ReadReplaySimulation reader) noexcept;
void enable_live_plugin_commands(bool enabled) noexcept;
void end_replay() noexcept;
std::uint32_t __stdcall queue_from_plugin(std::uintptr_t token, const std::uint8_t* body, std::uint32_t length) noexcept;
// One FIFO entry, sent in order over multiple eligible turns. All parts are
// copied and validated on submission. A failed append drops its unsent tail.
using CommandBody = std::span<const std::uint8_t>;
inline constexpr std::size_t maximum_batch_records = 160;
std::uint32_t queue_batch_from_plugin(std::uintptr_t token, std::span<const CommandBody> bodies) noexcept;
bool sender_ready(Schema schema) noexcept;
void drain_outbox() noexcept;
void bind_host_authority(multiplayer_fingerprint::ReadHostAuthority reader) noexcept;
const RONModBaseSimulationCommandV1& host_virtual_address_space_command() noexcept;
const RONModBaseSimulationStateV1& host_virtual_address_space_checkpoint() noexcept;
void enable_host_virtual_address_space() noexcept;
std::uint32_t read_host_virtual_address_space(RONModBaseHostVirtualAddressSpaceV1* sample) noexcept;
void drain_host_virtual_address_space() noexcept;
using NativeOrderAgreement = std::array<char, multiplayer_fingerprint::simulation_digest_size>;
std::optional<NativeOrderAgreement> native_order_agreement(std::uintptr_t base, std::uintptr_t game) noexcept;

// Prepare once through the host with all registered versions. Activation requires
// multiplayer and replay agreement for any command that can be emitted.
void configure(std::span<const Registration> handlers);
// Feedback-only consumers share the decoder while keeping the stock dispatch policy.
void require_extended_decoder(bool required) noexcept;
std::array<HookRequest, 4> plans(std::uintptr_t base, std::span<const Registration> handlers);

}
