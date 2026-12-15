#pragma once

#include "hooks/manager.hpp"
#include <RoNFixes/shared_fixes.h>

#include <array>
#include <cstdint>

namespace rf::army_mustering {
inline constexpr char feature[] = "army_mustering";
std::array<HookRequest, 2> plans(std::uintptr_t base);
void attach(std::uint32_t population_per_unit, std::uint32_t maximum_units) noexcept;
bool read_diagnostics(RONModBaseArmyMusteringDiagnosticsV1& out) noexcept;
}
