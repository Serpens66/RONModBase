#pragma once

#include <RoNFixes/mod_events.h>
#include <cstdint>

namespace rf::mods {

inline constexpr char bind_gameplay_input_export[] = "RoNModBasePluginBindGameplayInputV1";

// Buffers belong to the native reader and are only valid during the callback.
// A null buffer reports a failed or incomplete read. Empty BHS input is ignored.
using ObserveGameplayInput = void (__stdcall *)(RoNFixesModFileSource source, const std::uint8_t* bytes,
                                                 std::uint32_t count) noexcept;
using BindGameplayInput = void (__stdcall *)(ObserveGameplayInput observe) noexcept;

}
