#include "hooks/river_search.hpp"
#include "core/platform.hpp"

#include <atomic>
#include <bit>
#include <stdexcept>

namespace rf {
namespace {

std::atomic<RiverSearch*> installed{};
std::uint32_t installed_budget{};
std::uintptr_t game_base{};
thread_local RONModBaseRiverSearchStatsV1 current{};

void reset_list(safetyhook::Context&) noexcept {
    current = {sizeof(current), installed_budget, current.lists + 1};
}

int __fastcall search_hook(void* finder, void*, int x, int y, int* path_x, int* path_y, int weight, int limit) {
    return installed.load(std::memory_order_acquire)->search(finder, x, y, path_x, path_y, weight, limit);
}

void next_iteration(safetyhook::Context& context) noexcept {
    const auto queue = reinterpret_cast<const std::int32_t*>(context.eax);
    if (queue[2] == 0) return;
    if (++current.charged_iterations >= installed_budget) {
        ++current.budget_exits;
        context.eip = game_base + 0x2877df;
    }
}

void expand_neighbor(safetyhook::Context& context) noexcept {
    const auto node = *reinterpret_cast<const std::uintptr_t*>(context.ebp - 0x14);
    if (*reinterpret_cast<const std::int32_t*>(node + 8) < 397) return;
    ++current.depth_prunes;
    context.ecx = node;
    context.eip = game_base + 0x287091;
}

void output_path(safetyhook::Context& context) noexcept {
    if (std::bit_cast<std::int32_t>(context.ebx) <= 398) return;
    ++current.clipped_paths;
    context.ebx = 398;
    *reinterpret_cast<std::int32_t*>(context.ebp - 0x44) = 398;
}

}

RiverSearch::~RiverSearch() {
    if (budget_) installed.store(nullptr, std::memory_order_release);
}

void RiverSearch::attach(std::uint32_t budget) {
    if (!budget || installed.load(std::memory_order_relaxed))
        throw std::logic_error("Invalid river search activation");
    budget_ = budget;
    installed_budget = budget;
    game_base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    installed.store(this, std::memory_order_release);
}

std::vector<HookRequest> RiverSearch::plans() {
    constexpr char feature[] = "river_search_budget";
    return {
        {"reset_river_budget", 0x293820, {0x55, 0x8b, 0xec, 0x6a, 0xff}, HookKind::mid_hook,
         reinterpret_cast<void*>(reset_list), nullptr, feature, "ronmodbase"},
        {"river_search_entry", 0x286690, {0x55, 0x8b, 0xec, 0x64, 0xa1, 0, 0, 0, 0}, HookKind::inline_hook,
         reinterpret_cast<void*>(search_hook), &original_search_, feature, "ronmodbase"},
        {"river_search_iteration", 0x2877d5, {0x83, 0x78, 0x08, 0x00, 0x0f, 0x85, 0x87, 0xf1, 0xff, 0xff},
         HookKind::mid_hook, reinterpret_cast<void*>(next_iteration), nullptr, feature, "ronmodbase"},
        {"river_search_depth", 0x286f5e, {0x8b, 0x4d, 0xec, 0x8b, 0xc1, 0x83, 0x79, 0x20, 0x00}, HookKind::mid_hook,
         reinterpret_cast<void*>(expand_neighbor), nullptr, feature, "ronmodbase"},
        {"river_search_output", 0x2877ee, {0x8b, 0xce, 0x8b, 0xf3, 0x85, 0xdb}, HookKind::mid_hook,
         reinterpret_cast<void*>(output_path), nullptr, feature, "ronmodbase"},
    };
}

int RiverSearch::search(void* finder, int x, int y, int* path_x, int* path_y, int weight, int limit) const {
    if (current.charged_iterations >= budget_) {
        ++current.skipped_searches;
        return 0;
    }
    using Native = int(__thiscall*)(void*, int, int, int*, int*, int, int);
    return reinterpret_cast<Native>(original_search_)(finder, x, y, path_x, path_y, weight, limit);
}

bool RiverSearch::read_stats(RONModBaseRiverSearchStatsV1& result) noexcept {
    if (!installed.load(std::memory_order_acquire)) return false;
    result = current;
    result.size = sizeof(result);
    result.budget = installed_budget;
    return true;
}

}
