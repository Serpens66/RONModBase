#pragma once

#include "hooks/manager.hpp"

#include <limits>

namespace rf {

class TerrainTransitionBudget {
    std::int32_t limit_{};
    void* original_{};
public:
    // The full-resolution native template contributes 25 vertices with indices 0 through 24.
    static constexpr std::uint32_t max_limit = std::numeric_limits<std::uint16_t>::max() - 24;

    TerrainTransitionBudget() = default;
    TerrainTransitionBudget(const TerrainTransitionBudget&) = delete;
    TerrainTransitionBudget& operator=(const TerrainTransitionBudget&) = delete;
    ~TerrainTransitionBudget();

    HookRequest plan();
    void attach(std::uint32_t limit);
    void add_patch(void* terrain, const void* coord, int lod) const;
};

}
