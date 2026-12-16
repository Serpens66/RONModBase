#pragma once

#include "hooks/manager.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace rf::group_append {

inline constexpr std::uintptr_t entry_rva = 0x54bb60;
inline constexpr std::uintptr_t command_entry_rva = 0x54bae0;
inline constexpr std::size_t cache_capacity = 128;

struct SentCache {
    std::array<std::int16_t, cache_capacity> slots;
    std::array<std::uint16_t, cache_capacity> uids;
    std::int32_t owner;
    std::uint8_t count;
    bool operator==(const SentCache&) const noexcept = default;
};

SentCache read_sent_cache(std::uintptr_t image) noexcept;
void write_sent_cache(std::uintptr_t image, const SentCache& cache) noexcept;

HookRequest plan();
HookRequest command_plan();
void bind(std::uintptr_t image) noexcept;
void bind_command(std::uintptr_t image) noexcept;
void unbind() noexcept;
void restore_sent_cache_on_failure() noexcept;

// Calls the original behind the host adapter. Isolated callers without a host binding
// must provide a validated unmodified image entry or their own trusted mapped stub.
int append_original(std::uintptr_t image, void* package, const void* group);
int append_command_original(std::uintptr_t image, void* package, const std::uint8_t* payload, std::int16_t size);

}
