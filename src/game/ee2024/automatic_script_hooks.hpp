#pragma once

#include "hooks/manager.hpp"
#include <array>

namespace rf::automatic_script_hooks {

enum class Phase { simulation, solo_pause };
enum class Position { before_game_script, after_game_script };

struct Callbacks {
    void* owner{};
    void (*dispatch)(void* owner, Phase phase, Position position) noexcept{};
    bool (*exclude_from_unqualified_lookup)(void* owner, const void* script_file) noexcept{};
    bool (*fresh_setup)(void* owner) noexcept{};
    void (*closed)(void* owner) noexcept{};
};

// The owner must use the verified EE 2024 image and install these plans as a group.
std::array<HookRequest, 6> plans(std::uintptr_t base);
std::array<HookRequest, 3> lifecycle_plans(std::uintptr_t base);

// Bind only after group activation. Clear the callbacks during quiescent teardown
// before destroying their owner. Dispatch and invocation run on the game thread.
void bind(Callbacks callbacks) noexcept;

// Both arguments are live native String objects. Passing the ScriptFile's source
// String lets the VM find an already-compiled script without calling the compiler.
// An optional invoker can be supplied by SimulationDispatch to retain its script
// origin for built-in calls. Its signature is the native short wrapper's ABI.
using Invoke = int (__cdecl*)(void* runtime, const void* name, int argument_count);
int run_exact(const void* name, const void* source, Invoke invoke = nullptr);

}
