#pragma once

#include "hooks/manager.hpp"
#include <RoNFixes/simulation.h>

namespace rf {
class SimulationDispatch {
    std::vector<RONModBaseOnSimulationFrameV1Fn> callbacks_;
    bool attached_{};
public:
    ~SimulationDispatch();
    void attach();
    void subscribe(RONModBaseOnSimulationFrameV1Fn callback);
    void remove_last() noexcept;
    static HookRequest plan();
    void frame(std::uintptr_t base, const void* game) const noexcept;
    static std::uint32_t read_territory(RONModBaseTerritoryCellV1* cells, std::uint32_t cell_capacity,
        std::uint32_t* cell_count, RONModBaseTerritoryCityV1* cities, std::uint32_t city_capacity,
        std::uint32_t* city_count) noexcept;
};
}
