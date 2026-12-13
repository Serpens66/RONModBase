#include "game/ee2024/path_search_budget.hpp"

#include <cstring>

namespace rf::path_search_budget {
namespace {
constexpr std::uintptr_t resume = 0x2837c8;
std::uintptr_t image;
unsigned block_budget;
unsigned tile_budget;

void select_budget(safetyhook::Context& context) noexcept {
    unsigned step;
    std::memcpy(&step, reinterpret_cast<const void*>(context.ebp + 0x0c), sizeof step);
    unsigned budget{};
    switch (step) {
        case 0x300: budget = block_budget; break;
        case 0xc0: budget = tile_budget; break;
    }
    if (!budget) return;

    // Keep the native work accounting, budget exits and separate Unit limit.
    std::memcpy(reinterpret_cast<void*>(context.ebp - 0x80), &budget, sizeof budget);
    context.eip = image + resume;
}
}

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

void attach(unsigned block_multiplier, unsigned tile_multiplier) noexcept {
    block_budget = block_multiplier;
    tile_budget = tile_multiplier;
}
}
