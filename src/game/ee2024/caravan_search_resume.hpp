#pragma once

#include "hooks/manager.hpp"
#include <RoNFixes/simulation.h>
#include <array>
#include <cstdint>

namespace rf::caravan_search_resume {
inline constexpr char state_id[] = "ronmodbase.caravan_search_resume";
inline constexpr std::uint32_t max_tracked_searches = 64;
extern const RONModBaseSimulationStateV1 save_state;

std::array<HookRequest, 2> plans(std::uintptr_t base);
void attach(std::uint32_t attempts_per_frame, std::uint32_t tracked_searches, std::uint32_t idle_frames) noexcept;
}
