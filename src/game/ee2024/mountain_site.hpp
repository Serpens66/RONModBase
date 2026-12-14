#pragma once

#include <RoNFixes/buildings.h>
#include <cstdint>

namespace rf {

RONModBaseMountainSiteV1 inspect_mountain_site(std::uintptr_t base, int x, int y, int owner,
                                              const void* mining_list) noexcept;

}
