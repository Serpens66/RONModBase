#pragma once
#include "hooks/manager.hpp"

#include <array>

namespace rf::minimap_zoom {
inline constexpr char feature[] = "minimap_zoom";
inline constexpr std::uint32_t blip_rva = 0x4ce500;
HookRequest blip_plan();
std::array<HookRequest, 3> raised_blip_scan_plans();
void set_blip_budget(std::uintptr_t base, unsigned limit) noexcept;
void reset(std::uintptr_t map) noexcept;
std::array<HookRequest, 7> plans(std::uintptr_t base, unsigned maximum_zoom);
}
