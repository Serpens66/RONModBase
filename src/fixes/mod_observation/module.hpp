#pragma once

#include "core/module.hpp"
#include "mods/gameplay_input_observation.hpp"

namespace rf::mod_observation {

ModuleCheck check(const BuildIdentity& identity);
std::vector<HookRequest> hooks(const BuildIdentity& identity);
std::vector<HookRequest> replay_hooks(const BuildIdentity& identity);
void bind_gameplay_input(mods::ObserveGameplayInput observe) noexcept;
void bind_gameplay_input_v2(mods::ObserveGameplayInputV2 observe) noexcept;
void bind_scenario_guard(mods::ScenarioGuard guard) noexcept;

}
