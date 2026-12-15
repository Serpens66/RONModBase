#pragma once

#include "command_framing.hpp"
#include "command_feedback.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

namespace rf::command_outbox {

inline constexpr std::uintptr_t package_rva = 0xa8ff88;
inline constexpr std::uintptr_t stamp_rva = 0xa8ff84;
inline constexpr std::size_t count_offset = 0x10;
inline constexpr std::size_t data_offset = 0x12;
inline constexpr int data_capacity = 512;
inline constexpr std::size_t group_capacity = 128;
inline constexpr std::size_t group_size = 0x9f0;

inline constexpr std::uintptr_t manager_rva = 0xa8ff60;
inline constexpr std::uintptr_t check_accept_issue_rva = 0x540a70;
inline constexpr std::size_t maximum_host_record = data_capacity - 92 - 2;

struct LocalSession {
    std::uintptr_t game{};
    std::uintptr_t world{};
    int seat{-1};
    int owner{-1};
    bool operator==(const LocalSession&) const noexcept = default;
};

inline int playing_owner(std::uintptr_t game, int seat) noexcept {
    if (!game || seat < 0 || seat >= 8) return -1;
    const auto* row = reinterpret_cast<const std::uint8_t*>(game + 0x44 + seat * 0x8c);
    std::uint16_t flags{};
    std::memcpy(&flags, row + 0x30, sizeof flags);
    const auto owner = row[0x33];
    return (flags & 1) && !(flags & 0x1d0) && owner < 8 ? owner : -1;
}

inline LocalSession local_session(std::uintptr_t image) noexcept {
    const auto read = []<class T>(std::uintptr_t address) {
        T value;
        std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof value);
        return value;
    };
    if (!image) return {};
    const auto game = read.template operator()<std::uintptr_t>(image + 0x8061ec);
    const auto world = read.template operator()<std::uintptr_t>(image + 0x806188);
    const auto console = read.template operator()<std::uintptr_t>(image + 0x806210);
    if (!game || !world || !console || !read.template operator()<std::uintptr_t>(image + 0x806180) ||
        !read.template operator()<int>(game + 0x558) ||
        (read.template operator()<std::uint8_t>(game + 0x820) & 0x10) ||
        (read.template operator()<std::uint8_t>(game + 0x821) & 8) ||
        read.template operator()<std::uint8_t>(image + manager_rva + 0x15264)) return {};

    const auto seat = read.template operator()<int>(console + 0x2a0);
    const auto owner = playing_owner(game, seat);
    if (owner < 0 || read.template operator()<int>(console + 0x298) != owner) return {};
    return {game, world, seat, owner};
}

inline bool check_accept_issue(std::uintptr_t image) noexcept {
    using CheckIssue = int (__thiscall *)(std::uintptr_t);
    return reinterpret_cast<CheckIssue>(image + check_accept_issue_rva)(image + manager_rva) != 0;
}

enum class AppendResult { waiting, rejected, appended, closed, appended_before_close };

namespace detail {

struct GroupCache {
    std::array<std::int16_t, group_capacity> slots;
    std::array<std::uint16_t, group_capacity> uids;
    int owner;
    std::uint8_t count;
};


template <class SessionStillOpen>
AppendResult append(std::uintptr_t image, int owner, std::span<const std::int16_t> slots,
                    std::span<const std::uint8_t> payload, SessionStillOpen session_still_open) noexcept {
    constexpr int turn_metadata_reserve = 92;
    constexpr int maximum_command_padding = 2;
    constexpr int maximum_group_header_and_padding = 5;
    const auto package = image + package_rva;
    const auto read = [image]<class T>(std::uintptr_t rva) {
        T value;
        std::memcpy(&value, reinterpret_cast<const void*>(image + rva), sizeof value);
        return value;
    };

    const auto group_room = slots.empty() ? 0 : maximum_group_header_and_padding + slots.size_bytes();
    if (!image || payload.empty() ||
        payload.size() > data_capacity - turn_metadata_reserve - maximum_command_padding - group_room)
        return AppendResult::rejected;
    if (read.template operator()<std::int16_t>(package_rva + count_offset) != 0 || !session_still_open())
        return AppendResult::waiting;

    const auto stamp = read.template operator()<std::uint32_t>(stamp_rva);
    const auto package_stamp = read.template operator()<std::uint32_t>(package_rva);
    const auto still_open = [&] {
        return session_still_open() && stamp == read.template operator()<std::uint32_t>(stamp_rva) &&
               package_stamp == read.template operator()<std::uint32_t>(package_rva);
    };

    const auto packet = read.template operator()<std::array<std::uint8_t, 536>>(package_rva);
    std::optional<GroupCache> cache;
    if (!slots.empty()) {
        // AddGroup publishes compression state before its capacity check.
        cache.emplace(GroupCache{
            read.template operator()<std::array<std::int16_t, group_capacity>>(0x8bfeb0),
            read.template operator()<std::array<std::uint16_t, group_capacity>>(0x8bffb0),
            read.template operator()<int>(0x806354),
            read.template operator()<std::uint8_t>(0x8ae5fb)});
    }
    using AddGroup = int (__thiscall *)(std::uintptr_t, const void*);
    using AddCommand = int (__thiscall *)(std::uintptr_t, const std::uint8_t*, std::int16_t);
    bool appended = false;
    std::uint64_t feedback_ticket = 0;
    try {
        bool ready = true;
        if (cache) {
            alignas(4) std::array<std::uint8_t, group_size> group{};
            const auto count = static_cast<int>(slots.size());
            std::memcpy(group.data() + 0x0c, &count, sizeof count);
            group[0x4a] = static_cast<std::uint8_t>(owner);
            std::memcpy(group.data() + 0x8cc, slots.data(), slots.size_bytes());
            ready = reinterpret_cast<AddGroup>(image + 0x54bb60)(package, group.data()) && still_open();
        }
        if (ready) {
            feedback_ticket = command_feedback::before_append(image, package, payload);
            appended = reinterpret_cast<AddCommand>(image + 0x54bae0)(package, payload.data(),
                static_cast<std::int16_t>(payload.size())) != 0;
        }
    } catch (...) {
        // A failed call can restore only a package that has not been consumed.
    }
    command_feedback::after_append(feedback_ticket, appended);
    if (!still_open()) return appended ? AppendResult::appended_before_close : AppendResult::closed;
    if (appended) return AppendResult::appended;

    std::memcpy(reinterpret_cast<void*>(package), packet.data(), packet.size());
    if (cache) {
        std::memcpy(reinterpret_cast<void*>(image + 0x8bfeb0), cache->slots.data(), sizeof cache->slots);
        std::memcpy(reinterpret_cast<void*>(image + 0x8bffb0), cache->uids.data(), sizeof cache->uids);
        std::memcpy(reinterpret_cast<void*>(image + 0x806354), &cache->owner, sizeof cache->owner);
        std::memcpy(reinterpret_cast<void*>(image + 0x8ae5fb), &cache->count, sizeof cache->count);
    }
    return AppendResult::rejected;
}

}

// For the normal game-thread outbox only. Callers authorize the action, validate the
// exact recipients/targets, call check_accept_issue and revalidate their live session.
template <class SessionStillOpen>
AppendResult append(std::uintptr_t image, int owner, std::span<const std::int16_t> slots,
                    std::span<const std::uint8_t> payload, SessionStillOpen session_still_open) noexcept {
    if (owner < 0 || owner >= 8 || slots.empty() || slots.size() > group_capacity)
        return AppendResult::rejected;
    return detail::append(image, owner, slots, payload, session_still_open);
}

// For a single host record whose handler uses explicit object identities. The
// caller establishes command schema admission, sender permissions and live session.
template <class SessionStillOpen>
AppendResult append_host_record(std::uintptr_t image, std::span<const std::uint8_t> payload,
                                SessionStillOpen session_still_open) noexcept {
    const auto record = command_framing::host_record(payload);
    if (!record || record->size() != payload.size()) return AppendResult::rejected;
    return detail::append(image, 0, {}, payload, session_still_open);
}

}
