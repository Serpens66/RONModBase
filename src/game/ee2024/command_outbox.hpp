#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace rf::command_outbox {

inline constexpr std::uintptr_t package_rva = 0xa8ff88;
inline constexpr std::uintptr_t stamp_rva = 0xa8ff84;
inline constexpr std::size_t count_offset = 0x10;
inline constexpr std::size_t data_offset = 0x12;
inline constexpr int data_capacity = 512;
inline constexpr std::size_t group_capacity = 128;
inline constexpr std::size_t group_size = 0x9f0;

enum class AppendResult { waiting, rejected, appended, closed, appended_before_close };

// For the normal game-thread outbox only. Callers authorize the action, validate the
// exact recipients/targets, call check_accept_issue and revalidate their live session.
template <class SessionStillOpen>
AppendResult append(std::uintptr_t image, int owner, std::span<const std::int16_t> slots,
                    std::span<const std::uint8_t> payload, SessionStillOpen session_still_open) noexcept {
    constexpr int turn_metadata_reserve = 92;
    constexpr int group_header_and_padding = 7;
    const auto package = image + package_rva;
    const auto read = [image]<class T>(std::uintptr_t rva) {
        T value;
        std::memcpy(&value, reinterpret_cast<const void*>(image + rva), sizeof value);
        return value;
    };

    if (!image || owner < 0 || owner >= 8 || slots.empty() || slots.size() > group_capacity || payload.empty() ||
        payload.size() > data_capacity - turn_metadata_reserve - group_header_and_padding - slots.size_bytes())
        return AppendResult::rejected;
    if (read.template operator()<std::int16_t>(package_rva + count_offset) != 0 || !session_still_open())
        return AppendResult::waiting;

    alignas(4) std::array<std::uint8_t, group_size> group{};
    const auto count = static_cast<int>(slots.size());
    std::memcpy(group.data() + 0x0c, &count, sizeof count);
    group[0x4a] = static_cast<std::uint8_t>(owner);
    std::memcpy(group.data() + 0x8cc, slots.data(), slots.size_bytes());

    const auto stamp = read.template operator()<std::uint32_t>(stamp_rva);
    const auto package_stamp = read.template operator()<std::uint32_t>(package_rva);
    const auto still_open = [&] {
        return session_still_open() && stamp == read.template operator()<std::uint32_t>(stamp_rva) &&
               package_stamp == read.template operator()<std::uint32_t>(package_rva);
    };

    // AddGroup publishes its compression state before every native capacity check.
    const auto packet = read.template operator()<std::array<std::uint8_t, 536>>(package_rva);
    const auto last_slots = read.template operator()<std::array<std::int16_t, group_capacity>>(0x8bfeb0);
    const auto last_uids = read.template operator()<std::array<std::uint16_t, group_capacity>>(0x8bffb0);
    const auto last_owner = read.template operator()<int>(0x806354);
    const auto last_count = read.template operator()<std::uint8_t>(0x8ae5fb);
    using AddGroup = int (__thiscall *)(std::uintptr_t, const void*);
    using AddCommand = int (__thiscall *)(std::uintptr_t, const std::uint8_t*, std::int16_t);
    bool appended = false;
    try {
        if (reinterpret_cast<AddGroup>(image + 0x54bb60)(package, group.data()) && still_open())
            appended = reinterpret_cast<AddCommand>(image + 0x54bae0)(package, payload.data(),
                static_cast<std::int16_t>(payload.size())) != 0;
    } catch (...) {
        // A failed call can restore only a package that has not been consumed.
    }
    if (!still_open()) return appended ? AppendResult::appended_before_close : AppendResult::closed;
    if (appended) return AppendResult::appended;

    std::memcpy(reinterpret_cast<void*>(package), packet.data(), packet.size());
    std::memcpy(reinterpret_cast<void*>(image + 0x8bfeb0), last_slots.data(), sizeof last_slots);
    std::memcpy(reinterpret_cast<void*>(image + 0x8bffb0), last_uids.data(), sizeof last_uids);
    std::memcpy(reinterpret_cast<void*>(image + 0x806354), &last_owner, sizeof last_owner);
    std::memcpy(reinterpret_cast<void*>(image + 0x8ae5fb), &last_count, sizeof last_count);
    return AppendResult::rejected;
}

}
