#pragma once

#include "hooks/manager.hpp"
#include <RoNFixes/path_search_budget.h>
#include <RoNFixes/simulation.h>

#include <array>
#include <cstdint>

namespace rf::path_search_budget {
inline constexpr char feature[] = "path_search_budget";
inline constexpr char quota_state_id[] = "ronmodbase.path_search_quota";
extern const RONModBaseSimulationStateV1 quota_state;

class FrameQuota {
public:
    struct Checkpoint {
        std::int32_t frame{-1};
        std::uint32_t spent{};
    };
    using AdmittedFrame = std::int32_t () noexcept;

    // The provider returns a negative value outside admitted simulation work.
    FrameQuota(std::uint32_t grants_per_frame, AdmittedFrame& admitted_frame) noexcept;
    enum class Grant { unadmitted, exhausted, accepted };
    [[nodiscard]] Grant try_charge() noexcept;
    [[nodiscard]] bool charge() noexcept { return try_charge() == Grant::accepted; }
    [[nodiscard]] Checkpoint checkpoint(std::int32_t native_frame) const noexcept;
    [[nodiscard]] bool accepts(Checkpoint checkpoint, std::int32_t native_frame) const noexcept;
    [[nodiscard]] bool restore(Checkpoint checkpoint, std::int32_t native_frame) noexcept;
    void reset() noexcept { state_ = {}; }

private:
    std::uint32_t grants_per_frame_;
    AdmittedFrame* admitted_frame_;
    Checkpoint state_;
};

std::array<HookRequest, 6> plans(std::uintptr_t base);
// A fixed policy uses no FrameQuota. A quota must outlive the installed hooks.
void attach(unsigned block_multiplier, unsigned tile_multiplier, FrameQuota* quota = nullptr) noexcept;
bool read_diagnostics(RONModBaseRouteSearchDiagnosticsV1& out) noexcept;
}
