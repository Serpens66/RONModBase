#pragma once

#include "hooks/manager.hpp"
#include <RoNFixes/river_search.h>

namespace rf {

class RiverSearch {
    std::uint32_t budget_{};
    void* original_search_{};
public:
    ~RiverSearch();
    void attach(std::uint32_t budget);
    std::vector<HookRequest> plans();
    int search(void* finder, int x, int y, int* path_x, int* path_y, int weight, int limit) const;
    static bool read_stats(RONModBaseRiverSearchStatsV1& result) noexcept;
};

}
