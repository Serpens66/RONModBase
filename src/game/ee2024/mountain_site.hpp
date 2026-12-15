#pragma once

#include <RoNFixes/buildings.h>
#include <RoNFixes/world_generation.h>
#include <span>
#include <cstdint>

namespace rf {

bool repair_generated_mountain_ranges(std::uintptr_t base, std::uintptr_t world_address,
                                      std::span<const std::uint8_t> textures,
                                      RONModBaseGeneratedMountainDiagnosticsV1& report) noexcept;


RONModBaseMountainSiteV1 inspect_mountain_site(std::uintptr_t base, int x, int y, int owner,
                                              const void* mining_list) noexcept;

}
