#pragma once
#include <windows.h>
#include <cstddef>
#include <cstdint>

namespace rf {
inline constexpr std::uint32_t bootstrap_magic = 0x524f4e46;
inline constexpr std::uint32_t abi_version = 5;
inline constexpr std::uint32_t abi_without_workshop = 3;
inline constexpr std::uint32_t abi_without_artifact_outbox = 2;
inline constexpr std::size_t restart_command_capacity = 32767;
struct PendingRestart {
    volatile LONG length; // Zero until publication. Negative means a rejected native command.
    wchar_t command_line[restart_command_capacity];
};
enum class Status : DWORD { ok = 0, invalid_request = 10, unsupported_build = 11,
    configuration_error = 12, audit_incomplete = 13, hook_error = 14, internal_error = 15, plugin_error = 16 };
// Fixed-size POD only: no STL object or pointer crosses the remote-process boundary.
struct BootstrapRequest {
    std::uint32_t magic = bootstrap_magic;
    std::uint32_t version = abi_version;
    std::uint32_t size = sizeof(BootstrapRequest);
    wchar_t config_path[1024]{};
    wchar_t log_path[1024]{};
    std::uint32_t restart_mapping{}; // Duplicate in the owned game process, or zero.
    std::uint32_t artifact_mapping{}; // Optional observation outbox in the owned process.
    std::uint32_t workshop_mapping{}; // Read-only approved plugin plan in the owned process.
    std::uint32_t status_mapping{}; // Private, versioned confirmation channel for this launch.
};
using InitializeFn = DWORD (WINAPI*)(void*);
}
