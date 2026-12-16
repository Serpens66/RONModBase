#pragma once

#include "game/ee2024/selection_overflow.hpp"
#include "hooks/manager.hpp"

#include <RoNFixes/selection_orders.h>
#include <array>
#include <cstdint>
#include <vector>

namespace rf::selection_orders_service {

class Dispatch {
public:
    ~Dispatch();
    void add(const RONModBaseNativeGroupOrderListenerV1& listener) { listeners_.push_back(listener); }
    void remove_last() noexcept { listeners_.pop_back(); }
    void attach() noexcept;
    void before_turn(std::uintptr_t base) noexcept;
    void add_capture(const RONModBaseNativeGroupCaptureListenerV1& listener) { captures_.push_back(listener); }
    void remove_last_capture() noexcept { captures_.pop_back(); }
    bool capture(std::uintptr_t base, std::uintptr_t package, std::uintptr_t group,
        std::span<const std::uint8_t> body, std::span<const selection_overflow::Member> extras) noexcept;

private:
    std::vector<RONModBaseNativeGroupOrderListenerV1> listeners_;
    std::vector<RONModBaseNativeGroupCaptureListenerV1> captures_;
    std::uint64_t last_revision_{};
    std::uintptr_t last_game_{}, last_world_{};
    int last_owner_{-1}, last_seat_{-1};
    std::int32_t last_frame_{-1};
};

// Game-thread service. The host must accept and publish this native group atomically.
std::vector<HookRequest> plans(std::uintptr_t base, unsigned maximum_extra, bool reserve_turn_sites = true,
    bool reserve_capture_sites = true, bool reserve_group_append = true, bool reserve_command_append = true);
std::vector<HookRequest> capture_plans(std::uintptr_t base);
// Reserve the native calls and shared send guards once for all outbox consumers.
std::vector<HookRequest> outbox_plans(std::uintptr_t base, bool reserve_group_append = true,
    bool reserve_command_append = true);
std::array<HookRequest, 2> turn_plans(std::uintptr_t base);

}
