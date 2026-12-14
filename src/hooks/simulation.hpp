#pragma once

#include "hooks/manager.hpp"
#include <RoNFixes/simulation.h>

#include <array>

namespace rf {
class SimulationDispatch {
    std::vector<RONModBaseOnSimulationFrameV1Fn> callbacks_;
    bool attached_{};
    std::uint32_t gather_edge_interval_{};
public:
    ~SimulationDispatch();
    void attach();
    void subscribe(RONModBaseOnSimulationFrameV1Fn callback);
    void remove_last() noexcept;
    static HookRequest plan();
    // Opt-in group for the audited native work calls inside Game::do_frame.
    static std::array<HookRequest, 10> work_plans(std::uintptr_t base);
    // Queue the script origins, VM dispatch and modal exclusions together.
    static std::array<HookRequest, 7> script_work_plans(std::uintptr_t base);
    void enable_gather_edge_refresh(std::uint32_t interval) noexcept { gather_edge_interval_ = interval; }
    void frame(std::uintptr_t base, const void* game) const noexcept;
    static std::uint32_t queue_message(std::int32_t player, const char* message, std::uint32_t length) noexcept;
    static std::uint32_t read_units(std::uint32_t flags, RONModBaseSimulationUnitV1* units,
        std::uint32_t capacity, std::uint32_t* count) noexcept;
    static std::uint32_t read_garrison(std::int32_t owner, std::int32_t slot, std::uint32_t uid,
        RONModBaseGarrisonOccupantV1* occupants, std::uint32_t capacity, std::uint32_t* count) noexcept;
    static std::uint32_t read_building_garrison_room(std::int32_t owner, std::int32_t slot, std::uint32_t uid,
        RONModBaseBuildingGarrisonRoomV1* room) noexcept;
    static std::uint32_t check_building_garrison(const RONModBaseGarrisonObjectV1* unit,
        const RONModBaseGarrisonObjectV1* building, std::uint32_t* incoming_cost) noexcept;
    static std::uint32_t start_based_aircraft_patrol(const RONModBaseGarrisonObjectV1* aircraft,
        const RONModBaseGarrisonObjectV1* source, std::int32_t x, std::int32_t y) noexcept;
    static std::uint32_t read_territory(RONModBaseTerritoryCellV1* cells, std::uint32_t cell_capacity,
        std::uint32_t* cell_count, RONModBaseTerritoryCityV1* cities, std::uint32_t city_capacity,
        std::uint32_t* city_count) noexcept;
};
}
