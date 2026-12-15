#include "game/ee2024/path_search_budget.hpp"
#include "game/ee2024/simulation_work.hpp"

#include <cstring>

namespace rf::path_search_budget {
namespace {
constexpr std::uintptr_t resume = 0x2837c8;
std::uintptr_t image;
unsigned block_budget;
unsigned tile_budget;
FrameQuota* frame_quota;
thread_local RONModBaseRouteSearchDiagnosticsV1 diagnostics{};

void select_budget(safetyhook::Context& context) noexcept {
    unsigned step;
    std::memcpy(&step, reinterpret_cast<const void*>(context.ebp + 0x0c), sizeof step);
    if (step == 0x30) {
        // z38 charges Unit starts before their separate native limit is selected.
        if (frame_quota && frame_quota->charge()) ++diagnostics.unit_grants;
        return;
    }
    if (step != 0x300 && step != 0xc0) return;
    const bool block = step == 0x300;
    ++(block ? diagnostics.block_searches : diagnostics.tile_searches);
    const auto budget = block ? block_budget : tile_budget;
    if (!budget) return;
    if (frame_quota) {
        const auto grant = frame_quota->try_charge();
        if (grant == FrameQuota::Grant::exhausted) ++diagnostics.quota_stock_searches;
        if (grant != FrameQuota::Grant::accepted) return;
    }
    if (budget > RONMODBASE_PATH_SEARCH_STOCK_MULTIPLIER)
        ++(block ? diagnostics.raised_block_searches : diagnostics.raised_tile_searches);

    // Keep the native work accounting, budget exits and separate Unit limit.
    std::memcpy(reinterpret_cast<void*>(context.ebp - 0x80), &budget, sizeof budget);
    context.eip = image + resume;
}

std::int32_t native_frame() noexcept {
    return simulation_work::frame(simulation_work::live_game(image));
}

using Checkpoint = FrameQuota::Checkpoint;
static_assert(sizeof(Checkpoint) == 8);

Checkpoint read_checkpoint(const std::uint8_t* bytes) noexcept {
    Checkpoint checkpoint;
    std::memcpy(&checkpoint, bytes, sizeof(checkpoint));
    return checkpoint;
}

std::uint32_t __stdcall write_quota(std::uint8_t* bytes, std::uint32_t length) noexcept {
    if (!frame_quota || length != sizeof(Checkpoint)) return 0;
    // A native save made after the increment carries the new frame with zero spent.
    const auto checkpoint = frame_quota->checkpoint(native_frame());
    std::memcpy(bytes, &checkpoint, length);
    return 1;
}

std::uint32_t __stdcall validate_quota(const std::uint8_t* bytes, std::uint32_t length) noexcept {
    return frame_quota && length == sizeof(Checkpoint) &&
        frame_quota->accepts(read_checkpoint(bytes), native_frame());
}

void __stdcall restore_quota(const std::uint8_t* bytes, std::uint32_t length) noexcept {
    if (!frame_quota) return;
    // An absent record covers legacy saves and the shared world-close reset.
    if (length != sizeof(Checkpoint) || !frame_quota->restore(read_checkpoint(bytes), native_frame()))
        frame_quota->reset();
}
}

const RONModBaseSimulationStateV1 quota_state{
    sizeof(quota_state), 1, sizeof(Checkpoint), write_quota, validate_quota, restore_quota,
};

std::array<HookRequest, 6> plans(std::uintptr_t base) {
    image = base;
    return {{
        {"path_search_work_budget", 0x2837c1, {0xc7,0x45,0x80,0x32,0,0,0},
         HookKind::mid_hook, reinterpret_cast<void*>(select_budget), nullptr, feature, "ronmodbase"},
        {"path_search_entry", 0x283770, {0x55,0x8b,0xec,0x6a,0xff},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"path_search_after_budget", resume, {0x0f,0xb6,0x5e,0x09,0x0f,0xbf,0x46,0x0a},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"path_search_unit_budget", 0x28380e, {0xc7,0x45,0x80,0xf4,0x01,0,0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"path_search_work_limit", 0x2840d7,
         {0x8b,0x45,0x80,0x03,0xca,0xc1,0xe0,0x06,0x3b,0xc8,0x0f,0x8d,0xce,0x04,0,0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"path_search_route_after_limit", 0x2847c3,
         {0x8b,0x55,0x80,0x03,0x45,0xac,0xc1,0xe2,0x06,0xc7,0x87,0x84,0,0,0,0,0,0,0,
          0x3b,0xc2,0x0f,0x8c,0x42,0x02,0,0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}

FrameQuota::FrameQuota(std::uint32_t grants_per_frame, AdmittedFrame& admitted_frame) noexcept
    : grants_per_frame_(grants_per_frame), admitted_frame_(&admitted_frame) {}

FrameQuota::Grant FrameQuota::try_charge() noexcept {
    const auto frame = admitted_frame_();
    if (frame < 0 || frame < state_.frame) return Grant::unadmitted;
    if (frame != state_.frame) state_ = {frame, 0};
    if (state_.spent == grants_per_frame_) return Grant::exhausted;
    ++state_.spent;
    return Grant::accepted;
}

FrameQuota::Checkpoint FrameQuota::checkpoint(std::int32_t native_frame) const noexcept {
    if (native_frame < 0) return {};
    return native_frame == state_.frame ? state_ : Checkpoint{native_frame, 0};
}

bool FrameQuota::accepts(Checkpoint checkpoint, std::int32_t native_frame) const noexcept {
    return native_frame >= 0 && checkpoint.frame == native_frame && checkpoint.spent <= grants_per_frame_;
}

bool FrameQuota::restore(Checkpoint checkpoint, std::int32_t native_frame) noexcept {
    if (!accepts(checkpoint, native_frame)) return false;
    state_ = checkpoint;
    return true;
}

void attach(unsigned block_multiplier, unsigned tile_multiplier, FrameQuota* quota) noexcept {
    block_budget = block_multiplier;
    tile_budget = tile_multiplier;
    frame_quota = quota;
    diagnostics = {};
}

bool read_diagnostics(RONModBaseRouteSearchDiagnosticsV1& out) noexcept {
    if (!block_budget && !tile_budget) return false;
    out = diagnostics;
    out.block_multiplier = block_budget;
    out.tile_multiplier = tile_budget;
    return true;
}
}
