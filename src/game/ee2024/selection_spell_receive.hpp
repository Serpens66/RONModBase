#pragma once

#include "host_commands.hpp"
#include "object_lifetimes.hpp"
#include "selection_spell_command.hpp"
#include "selection_group_spell.hpp"

namespace rf::selection_spell_receive {

// Admission comes from the synchronized spell policy for the negotiated schema.
using AdmitSpell = bool (*)(std::uintptr_t base, const selection_spell_command::NamedCast&) noexcept;

// Reserve with the command decoder before registering this handler. These guards write no bytes.
std::array<HookRequest, 4> guards();

inline constexpr std::size_t single_group_size = 0x9d4;
using SingleGroup = std::array<std::uint8_t, single_group_size>;
std::optional<selection_spell_command::ObjectIdentity> identify(std::uintptr_t base, int owner, int slot) noexcept;
std::uintptr_t initialize_group(std::uintptr_t base, SingleGroup& scratch,
    const selection_spell_command::ObjectIdentity& caster) noexcept;
std::uintptr_t initialize_group(std::uintptr_t base, SingleGroup& scratch, int owner,
    std::span<const selection_spell_command::ObjectIdentity> casters) noexcept;

// A stale, denied or unusable command is consumed without an effect. Only bad framing returns false.
// Call on the simulation thread after framing, padding and schema admission.
bool receive(std::uintptr_t base, const host_commands::Context& context,
             std::span<const std::uint8_t> body, AdmitSpell admits,
             const object_lifetimes::State& lifetimes = object_lifetimes::live_state()) noexcept;

using ScoreCaster = int (*)(std::uintptr_t object, const selection_spell_command::ObjectIdentity&, int spell) noexcept;
void apply_group(std::uintptr_t base, const host_commands::Context& context, const selection_group_spell::Complete& cast,
                 ScoreCaster score, const object_lifetimes::State& lifetimes = object_lifetimes::live_state()) noexcept;

}
