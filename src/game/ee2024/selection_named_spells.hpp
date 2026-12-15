#pragma once

#include "game/ee2024/host_commands.hpp"

#include <array>
#include <vector>

namespace rf::selection_named_spells {

std::vector<HookRequest> plans(std::uintptr_t base);
std::array<HookRequest, 8> option_plans(std::uintptr_t base);
std::array<HookRequest, 7> activation_plans(std::uintptr_t base);
std::array<HookRequest, 3> tooltip_plans(std::uintptr_t base);
std::array<HookRequest, 4> tooltip_mana_plans(std::uintptr_t base);
bool admits(std::uintptr_t base, int spell, bool has_target) noexcept;
const RONModBaseSimulationCommandV1& registration() noexcept;
const RONModBaseSimulationCommandV1& area_registration() noexcept;
const RONModBaseSimulationCommandV1& group_registration() noexcept;
std::vector<HookRequest> group_plans(std::uintptr_t base);
std::array<HookRequest, 2> area_plans(std::uintptr_t base);

}
