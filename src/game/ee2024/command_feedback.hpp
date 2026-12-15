#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "hooks/manager.hpp"
#include <RoNFixes/selection_orders.h>

namespace rf::command_feedback {
void enable(bool enabled = true) noexcept;
bool read_diagnostics(RONModBaseForwardedOrderFeedbackV1& snapshot) noexcept;
std::uint64_t before_append(std::uintptr_t base, std::uintptr_t package,
                            std::span<const std::uint8_t> payload) noexcept;
void after_append(std::uint64_t ticket, bool appended) noexcept;

class Scope {
public:
    Scope(std::uintptr_t base, std::uintptr_t package, const std::uint8_t* payload,
          std::size_t length) noexcept;
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
private:
    std::uintptr_t previous_;
};

std::array<HookRequest, 3> plans();
}
