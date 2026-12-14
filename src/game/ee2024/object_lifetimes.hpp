#pragma once

#include "hooks/manager.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace rf::object_lifetimes {

// Used on the simulation thread. A token identifies an incarnation of an (owner, slot)
// within an admitted world or checkpoint. Native object pointers are never persisted.
class State {
public:
    void begin_new_world() noexcept;
    void begin_world_initialization() noexcept;
    void finish_world_initialization(bool succeeded) noexcept;
    void invalidate() noexcept;
    void close_world() noexcept;
    bool record(int owner, int slot, std::uint16_t uid) noexcept;
    std::uint64_t generation(int owner, int slot, std::uint16_t uid) const noexcept;
    std::uint32_t checksum() const noexcept;
    // Process-local revision for discarding dependent caches at a world boundary.
    std::uint64_t revision() const noexcept { return revision_; }
    bool active() const noexcept { return phase_ == Phase::active; }

    static constexpr std::size_t maximum_snapshot_size() noexcept;

    // The checkpoint must bind this data to its native world and pending commands.
    // A nonempty span of the returned size is required to write a valid checkpoint.
    std::size_t snapshot_size() const noexcept;
    std::size_t write_snapshot(std::span<std::uint8_t> output) const noexcept;
    // On failure leaves the prior state unchanged. Invalidate before loading a different world.
    bool restore_snapshot(std::span<const std::uint8_t> input) noexcept;

private:
    static constexpr int owners = 10;
    static constexpr int slots = 32768;
    static constexpr int entries = owners * slots;
    static int key(int owner, int slot) noexcept;

    std::array<std::uint64_t, entries> generations_{};
    std::array<std::uint16_t, entries> uids_{};
    std::size_t recorded_slots_{};
    std::uint64_t digest_{};
    std::uint64_t revision_{};
    enum class Phase { inactive, initializing, active };
    Phase phase_{Phase::inactive};
};

constexpr std::size_t State::maximum_snapshot_size() noexcept {
    return 8 + entries * std::size_t{14};
}

// Install the observer and world-start hooks together for a tracked session.
std::array<HookRequest, 2> plans();
std::array<HookRequest, 6> world_start_plans(std::uintptr_t base);
State& live_state() noexcept;
bool on_world_thread(const void* game) noexcept;

}
