#pragma once

#include "selection_overflow.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <vector>

namespace rf::selection_orders {

using Recipient = selection_overflow::Member;
using TargetLookup = std::optional<Recipient> (*)(int owner, int index) noexcept;

// Pure query. The caller must validate the exact slot and object generation.
using IsLive = bool (*)(const Recipient&) noexcept;

enum class DrainResult { idle, waiting, discarded, appended };

class Queue {
    enum class BuildPhase { none, unsealed, sealed, receiving, rejected };

    struct Epoch {
        std::uintptr_t game{};
        std::uintptr_t world{};
        std::uint64_t generation{};
        int seat{};
        int owner{};

        bool operator==(const Epoch&) const noexcept = default;
    };

public:
    class Pending {
        friend class Queue;
        Pending() = default;

    public:
        Pending(Pending&&) noexcept = default;
        Pending& operator=(Pending&&) noexcept = default;

    private:
        std::array<std::uint8_t, 25> payload_{};
        std::array<Recipient, 2> targets_{};
        std::size_t target_count_{};
        std::vector<Recipient> recipients_;
        Epoch epoch_;
        std::uintptr_t image_{};
        std::uintptr_t package_{};
        std::uint64_t revision_{};
        std::uint32_t stamp_{};
        std::uint32_t package_stamp_{};
        int size_{};
        std::int16_t length_{};
        std::size_t next_{};
        BuildPhase build_phase_{};
        std::uint64_t build_ticket_{};
        std::uint32_t sealed_stamp_{};
    };

    // Only at an audited typed issuer, after its successful native group append.
    std::optional<Pending> prepare_append(std::uintptr_t image, std::uintptr_t package,
        std::uintptr_t group, std::span<const std::uint8_t> payload,
        std::span<const Recipient> overflow, std::uint64_t world_generation,
        TargetLookup lookup_target = selection_overflow::capture_identity) const noexcept;
    // At the immediate return from the same native command append.
    void commit_append(Pending&& pending, bool native_accepted,
        std::uint64_t world_generation) noexcept;
    // Local build commands remain inert until the matching native receiver creates a site.
    void seal_builds(std::uintptr_t image, std::uintptr_t package, std::uint64_t world_generation) noexcept;
    std::uint64_t begin_build(std::uintptr_t image, std::uintptr_t package, const std::uint8_t* payload,
        std::uint64_t world_generation) noexcept;
    void placed_build(std::uint64_t ticket, int index, int owner, int queue_pos,
        std::uint64_t world_generation, TargetLookup lookup_target = selection_overflow::capture_identity) noexcept;
    void end_build(std::uint64_t ticket) noexcept;
    void finish_build_package(std::uintptr_t image, std::uintptr_t package, std::uint64_t world_generation) noexcept;

    // Only on the game thread, immediately before native turn processing.
    DrainResult drain(std::uintptr_t image, std::uint64_t world_generation, IsLive is_live) noexcept;
    void reset() noexcept;

private:
    static Epoch current_epoch(std::uintptr_t image, std::uint64_t generation) noexcept;
    std::deque<Pending> queue_;
    std::uint64_t revision_{};
    std::uint64_t next_build_ticket_{};
    Epoch last_drain_epoch_;
    std::uint32_t last_drain_frame_{};
    bool draining_{};
};

}

