#pragma once

#include "hooks/manager.hpp"
#include <RoNFixes/path_search_budget.h>
#include <RoNFixes/simulation.h>

#include <array>
#include <cstdint>

namespace rf::unit_path_slices {
inline constexpr char feature[] = "unit_path_slices";
inline constexpr char state_id[] = "ronmodbase.unit_path_slices";
extern const RONModBaseSimulationStateV1 save_state;

std::array<HookRequest, 6> plans(std::uintptr_t base);
void attach(std::uint32_t allowance_per_frame) noexcept;
bool read_diagnostics(RONModBaseUnitPathSliceDiagnosticsV1& out) noexcept;
}
