#include "module.hpp"
#include "core/platform.hpp"
#include <cstring>
#include <cwchar>
#include <stdexcept>
#include <utility>

namespace rf::game_restart {
namespace {
constexpr std::uint32_t spawn_call = 0x160c04;
constexpr std::uint32_t create_process_slot = 0x88dc04;
PendingRestart* handoff;
std::uintptr_t continuation;

// The displaced CreateProcessW is stdcall and would discard ten x86 arguments.
__declspec(naked) void finish_without_child() {
    __asm {
        add esp, 28h
        xor eax, eax
        jmp dword ptr [continuation]
    }
}

void request_restart(safetyhook::Context& context) {
    // At this one stdcall site the native raw UTF-16 command line is the
    // second argument. The launcher owns the same executable and its config.
    const auto* command = reinterpret_cast<const wchar_t* const*>(context.esp)[1];
    const auto length = command ? wcsnlen(command, restart_command_capacity) : 0;
    if (length && length < restart_command_capacity) {
        std::memcpy(handoff->command_line, command, (length + 1) * sizeof(wchar_t));
        InterlockedExchange(&handoff->length, static_cast<LONG>(length));
        runtime_event("game_restart: queued native restart for the owning launcher");
    } else {
        InterlockedExchange(&handoff->length, -1);
        runtime_event("game_restart: invalid native restart command line");
    }
    // Return through the game's no-child branch. It still frees its strings
    // and releases the restart mutex before the launcher starts the successor.
    context.eip = reinterpret_cast<std::uintptr_t>(finish_without_child);
}
}

Binding::~Binding() {
    if (handoff && !retained_) {
        UnmapViewOfFile(handoff);
        handoff = nullptr;
    }
}

std::vector<HookRequest> Binding::prepare(std::uintptr_t base, HANDLE mapping) {
    Handle remote_handle(mapping);
    if (!remote_handle) throw std::runtime_error("Restart channel was not supplied by RoNFixesLauncher");
    handoff = static_cast<PendingRestart*>(MapViewOfFile(remote_handle.get(), FILE_MAP_WRITE, 0, 0, sizeof(PendingRestart)));
    if (!handoff || handoff->length != 0) throw std::runtime_error("Restart channel was not initialized");
    continuation = base + spawn_call + 6;
    constexpr std::uint8_t failure_branch[] = {0x85,0xc0,0x74,0x15};
    if (std::memcmp(reinterpret_cast<const void*>(continuation), failure_branch, sizeof(failure_branch)))
        throw std::runtime_error("Native self-restart cleanup contract differs");
    std::vector<std::uint8_t> expected{0xff,0x15,0,0,0,0};
    const auto slot = static_cast<std::uint32_t>(base + create_process_slot);
    std::memcpy(expected.data() + 2, &slot, sizeof(slot));
    return {{"native_self_restart", spawn_call, std::move(expected), HookKind::mid_hook,
             reinterpret_cast<void*>(request_restart)}};
}
}
