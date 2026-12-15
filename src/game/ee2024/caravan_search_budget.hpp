#pragma once

#include "hooks/manager.hpp"
#include <RoNFixes/simulation.h>
#include <RoNFixes/path_search_budget.h>
#include <array>
#include <cstdint>

namespace rf::caravan_search_budget {
inline constexpr std::uint32_t native_limit = 3200;
inline constexpr char state_id[] = "ronmodbase.caravan_search_budget";
extern const RONModBaseSimulationStateV1 save_state;

class FrameBudget {
public:
    struct Checkpoint {
        std::int32_t frame{-1};
        std::uint32_t spent{};
    };

    FrameBudget(std::uint32_t allowance, std::uint32_t minimum_slice) noexcept;
    // Zero means that the native search runs outside the frame budget.
    [[nodiscard]] std::uint32_t slice(std::int32_t frame) const noexcept;
    void charge(std::int32_t frame, std::uint32_t work) noexcept;
    [[nodiscard]] Checkpoint checkpoint(std::int32_t frame) const noexcept;
    [[nodiscard]] bool accepts(Checkpoint saved, std::int32_t frame) const noexcept;
    [[nodiscard]] bool restore(Checkpoint saved, std::int32_t frame) noexcept;
    void reset() noexcept { state_ = {}; }
    std::uint32_t allowance() const noexcept { return allowance_; }
    std::uint32_t minimum_slice() const noexcept { return minimum_slice_; }

private:
    std::uint32_t allowance_;
    std::uint32_t minimum_slice_;
    Checkpoint state_;
};

std::array<HookRequest, 7> plans(std::uintptr_t base);
// The budget must outlive the installed hooks.
void attach(FrameBudget* budget) noexcept;
bool read_diagnostics(RONModBaseCaravanSearchDiagnosticsV1& out) noexcept;
}
