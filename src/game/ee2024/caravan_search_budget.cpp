#include "game/ee2024/caravan_search_budget.hpp"
#include "game/ee2024/selection_call.hpp"
#include "game/ee2024/simulation_work.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <windows.h>

namespace rf::caravan_search_budget {
namespace {
constexpr char feature[] = "caravan_search_budget";
constexpr std::uintptr_t native_search = 0x285990;
constexpr std::uintptr_t call_site = 0x288de3;
std::uintptr_t image;
FrameBudget* budget;
SRWLOCK report_lock = SRWLOCK_INIT;
RONModBaseCaravanSearchDiagnosticsV1 report{};
std::int32_t last_budgeted_frame{-1};
using Checkpoint = FrameBudget::Checkpoint;
static_assert(sizeof(Checkpoint) == 8);

struct Search {
    std::uint32_t limit;
    std::uint32_t work{};
    bool work_confirmed{};
    bool deferred{};
};
thread_local Search* current_search;

struct SearchScope {
    Search* previous = current_search;
    explicit SearchScope(Search& search) noexcept { current_search = &search; }
    ~SearchScope() { current_search = previous; }
};

int __fastcall search_road(void* finder, void*, void* route, int from, int from_owner, int to, int to_owner,
                           int caravan_index, int player) {
    const auto frame = budget ? simulation_work::admitted_frame() : -1;
    Search search{frame >= 0 && caravan_index >= 0 ? budget->slice(frame) : 0};
    const SearchScope scope{search};
    using Native = int(__thiscall*)(void*, void*, int, int, int, int, int, int);
    const auto result = reinterpret_cast<Native>(image + native_search)(
        finder, route, from, from_owner, to, to_owner, caravan_index, player);
    if (frame >= 0 && simulation_work::admitted_frame() == frame) {
        if (search.limit) budget->charge(frame, search.work);
        AcquireSRWLockExclusive(&report_lock);
        ++report.completed_calls;
        if (search.work_confirmed) {
            ++report.budgeted_calls;
            report.evaluated_candidates += search.work;
            if (search.deferred && search.limit < native_limit) ++report.narrowed_deferrals;
            if (last_budgeted_frame != frame) {
                last_budgeted_frame = frame;
                ++report.budgeted_frames;
            }
        }
        ReleaseSRWLockExclusive(&report_lock);
    }
    return result;
}

std::uint32_t work_at(std::uintptr_t frame_pointer) noexcept {
    std::uint32_t work{};
    std::memcpy(&work, reinterpret_cast<const void*>(frame_pointer - 0x28), sizeof(work));
    return work;
}

template<std::uintptr_t Branch>
void compare_slice(safetyhook::Context& context) noexcept {
    if (!current_search || !current_search->limit) return;
    const auto work = work_at(context.ebp);
    const auto limit = current_search->limit;
    const auto difference = work - limit;
    // Reproduce CMP's arithmetic flags, then let the original signed branch run.
    constexpr std::uint32_t cf = 0x001, pf = 0x004, af = 0x010, zf = 0x040, sf = 0x080, of = 0x800;
    constexpr std::uint32_t sign = 0x80000000;
    auto flags = context.eflags & ~(cf | pf | af | zf | sf | of);
    if (work < limit) flags |= cf;
    if (std::popcount(difference & 0xff) % 2 == 0) flags |= pf;
    if ((work ^ limit ^ difference) & 0x10) flags |= af;
    if (!difference) flags |= zf;
    if (difference & sign) flags |= sf;
    if ((work ^ limit) & (work ^ difference) & sign) flags |= of;
    context.eflags = flags;
    context.eip = image + Branch;
}

template<bool Deferred>
void capture_final_work(safetyhook::Context& context) noexcept {
    if (!current_search || !current_search->limit) return;
    current_search->work = work_at(context.ebp);
    current_search->work_confirmed = true;
    current_search->deferred = Deferred;
}

std::int32_t native_frame() noexcept {
    return simulation_work::frame(simulation_work::live_game(image));
}

std::uint32_t __stdcall write_budget(std::uint8_t* bytes, std::uint32_t length) noexcept {
    if (!budget || length != sizeof(Checkpoint)) return 0;
    const auto saved = budget->checkpoint(native_frame());
    std::memcpy(bytes, &saved, sizeof(saved));
    return 1;
}

std::uint32_t __stdcall validate_budget(const std::uint8_t* bytes, std::uint32_t length) noexcept {
    if (!budget || length != sizeof(Checkpoint)) return 0;
    Checkpoint saved;
    std::memcpy(&saved, bytes, sizeof(saved));
    return budget->accepts(saved, native_frame());
}

void __stdcall restore_budget(const std::uint8_t* bytes, std::uint32_t length) noexcept {
    if (!budget) return;
    AcquireSRWLockExclusive(&report_lock);
    last_budgeted_frame = -1;
    ReleaseSRWLockExclusive(&report_lock);
    if (length == sizeof(Checkpoint)) {
        Checkpoint saved;
        std::memcpy(&saved, bytes, sizeof(saved));
        if (budget->restore(saved, native_frame())) return;
    }
    budget->reset();
}
}

const RONModBaseSimulationStateV1 save_state{
    sizeof(save_state), 1, sizeof(Checkpoint), write_budget, validate_budget, restore_budget,
};

FrameBudget::FrameBudget(std::uint32_t allowance, std::uint32_t minimum_slice) noexcept
    : allowance_(allowance), minimum_slice_(std::clamp(minimum_slice, 1u, native_limit)) {}

std::uint32_t FrameBudget::slice(std::int32_t frame) const noexcept {
    if (frame < 0 || frame < state_.frame) return 0;
    return std::clamp(allowance_ - checkpoint(frame).spent, minimum_slice_, native_limit);
}

void FrameBudget::charge(std::int32_t frame, std::uint32_t work) noexcept {
    if (frame < 0 || frame < state_.frame) return;
    state_ = checkpoint(frame);
    // The last expansion can enumerate more candidates than the slice allowed.
    state_.spent += std::min(work, allowance_ - state_.spent);
}

Checkpoint FrameBudget::checkpoint(std::int32_t frame) const noexcept {
    if (frame < 0) return {};
    return state_.frame == frame ? state_ : Checkpoint{frame, 0};
}

bool FrameBudget::accepts(Checkpoint saved, std::int32_t frame) const noexcept {
    return frame >= 0 && saved.frame == frame && saved.spent <= allowance_;
}

bool FrameBudget::restore(Checkpoint saved, std::int32_t frame) noexcept {
    if (!accepts(saved, frame)) return false;
    state_ = saved;
    return true;
}

std::array<HookRequest, 7> plans(std::uintptr_t base) {
    image = base;
    const auto exit = [](std::uint32_t rva, const char* name, bool deferred = false) -> HookRequest {
        return {name, rva, {0x8b,0x4d,0xf4,0x64,0x89,0x0d,0,0,0,0}, HookKind::mid_hook,
                reinterpret_cast<void*>(deferred ? capture_final_work<true> : capture_final_work<false>),
                nullptr, feature, "ronmodbase"};
    };
    return {{
        {"run_caravan_road_search", call_site, {0xe8,0xa8,0xcb,0xff,0xff}, HookKind::bytes, nullptr, nullptr,
         feature, "ronmodbase", selection_call::bytes(base + call_site, reinterpret_cast<std::uintptr_t>(search_road))},
        {"limit_caravan_road_expansion", 0x285d44, {0x81,0x7d,0xd8,0x80,0x0c,0,0,0x0f,0x8d,0x6b,0x03,0,0},
         HookKind::mid_hook, reinterpret_cast<void*>(compare_slice<0x285d4b>), nullptr, feature, "ronmodbase"},
        {"limit_caravan_road_completion", 0x2860af, {0x81,0x7d,0xd8,0x80,0x0c,0,0,0x0f,0x8c,0x47,0x01,0,0},
         HookKind::mid_hook, reinterpret_cast<void*>(compare_slice<0x2860b6>), nullptr, feature, "ronmodbase"},
        exit(0x28609c, "account_exhausted_caravan_road"),
        exit(0x2861a8, "account_deferred_caravan_road", true),
        exit(0x2861f0, "account_non_caravan_road"),
        exit(0x2862ea, "account_completed_caravan_road"),
    }};
}

void attach(FrameBudget* state) noexcept {
    budget = state;
    AcquireSRWLockExclusive(&report_lock);
    report = {};
    last_budgeted_frame = -1;
    if (state) {
        report.allowance_per_frame = state->allowance();
        report.minimum_slice = state->minimum_slice();
    }
    ReleaseSRWLockExclusive(&report_lock);
}

bool read_diagnostics(RONModBaseCaravanSearchDiagnosticsV1& out) noexcept {
    AcquireSRWLockShared(&report_lock);
    const bool active = report.minimum_slice != 0;
    if (active) out = report;
    ReleaseSRWLockShared(&report_lock);
    return active;
}
}
