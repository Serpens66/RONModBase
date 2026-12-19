#pragma once

#include <RoNFixes/mod_events.h>
#include <cstdint>

namespace rf::mods {

inline constexpr char replay_observation_feature[] = "gameplay_replay_observation";
inline constexpr char bind_gameplay_input_export[] = "RoNModBasePluginBindGameplayInputV1";

// Buffers belong to the native reader and are only valid during the callback.
// A null buffer reports a failed or incomplete read. Empty BHS input is ignored.
using ObserveGameplayInput = void (__stdcall *)(RoNFixesModFileSource source, const std::uint8_t* bytes,
                                                 std::uint32_t count) noexcept;
using BindGameplayInput = void (__stdcall *)(ObserveGameplayInput observe) noexcept;

inline constexpr char bind_gameplay_input_v2_export[] = "RoNModBasePluginBindGameplayInputV2";

// The path is borrowed from the native string for the duration of the callback.
// The length counts wchar_t elements. A failed read has no path or byte buffer.
using ObserveGameplayInputV2 = void (__stdcall *)(RoNFixesModFileSource source, const wchar_t* path,
                                                   std::uint32_t path_length, const std::uint8_t* bytes,
                                                   std::uint32_t count) noexcept;
using BindGameplayInputV2 = void (__stdcall *)(ObserveGameplayInputV2 observe) noexcept;

// Internal service. The observer retains the native frame and lends only complete
// reads to the host. A null buffer reports a failed read, false declines import.
inline constexpr char bind_scenario_guard_export[] = "RoNModBasePluginBindScenarioGuardV1";
using ScenarioGuard = bool (__stdcall *)(const std::uint8_t* bytes, std::uint32_t count) noexcept;
using BindScenarioGuard = bool (__stdcall *)(ScenarioGuard guard) noexcept;

}
