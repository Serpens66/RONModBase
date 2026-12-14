#pragma once

#include "hooks/manager.hpp"
#include <RoNFixes/minimap_terrain.h>
#include <RoNFixes/simulation.h>

#include <array>

namespace rf {

class LocalSelectionScope {
    std::uintptr_t enclosing_;
public:
    explicit LocalSelectionScope(std::uintptr_t image) noexcept;
    ~LocalSelectionScope();
    LocalSelectionScope(const LocalSelectionScope&) = delete;
    LocalSelectionScope& operator=(const LocalSelectionScope&) = delete;
};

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
    struct CommandWorld {
        const std::byte* game{};
        const void* world{};
        std::int32_t frame{-1};
        bool operator==(const CommandWorld&) const noexcept = default;
    };
    using ExecuteCommand = bool (*)(void*, std::int32_t frame) noexcept;
    // Open a simulation view only while applying an already-admitted native package record.
    static CommandWorld command_world(std::uintptr_t base) noexcept;
    static bool apply_command(std::uintptr_t base, const CommandWorld& expected, ExecuteCommand execute,
        void* context) noexcept;
    static std::uint32_t queue_message(std::int32_t player, const char* message, std::uint32_t length) noexcept;
    static std::uint32_t read_units(std::uint32_t flags, RONModBaseSimulationUnitV1* units,
        std::uint32_t capacity, std::uint32_t* count) noexcept;
    static std::uint32_t read_garrison(std::int32_t owner, std::int32_t slot, std::uint32_t uid,
        RONModBaseGarrisonOccupantV1* occupants, std::uint32_t capacity, std::uint32_t* count) noexcept;
    static std::uint32_t read_building_garrison_room(std::int32_t owner, std::int32_t slot, std::uint32_t uid,
        RONModBaseBuildingGarrisonRoomV1* room) noexcept;
    static std::uint32_t check_building_garrison(const RONModBaseGarrisonObjectV1* unit,
        const RONModBaseGarrisonObjectV1* building, std::uint32_t* incoming_cost) noexcept;
    static std::uint64_t read_building_generation(const RONModBaseGarrisonObjectV1* building,
        std::int32_t type_index) noexcept;
    static std::int32_t read_player_owner(std::int32_t seat) noexcept;
    static bool read_local_selected_buildings(std::int32_t type_index,
        RONModBaseLocalSelectedBuildingV1* buildings, std::uint32_t capacity,
        RONModBaseLocalBuildingSelectionV1* selection) noexcept;
    static bool find_local_building_near(std::int32_t type_index, std::int32_t world_x, std::int32_t world_y,
        std::uint32_t maximum_distance, const RONModBaseLocalBuildingSelectionV1* origin,
        RONModBaseLocalSelectedBuildingV1* building) noexcept;
    static std::uint32_t match_resident_unit_type(const RONModBaseGarrisonObjectV1* unit,
        std::int32_t family, std::uint32_t* matched) noexcept;
    static std::uint32_t read_simulation_players(RONModBaseSimulationPlayersV1* players) noexcept;
    static std::uint32_t read_resident_units(std::int32_t owner, std::int32_t domain,
        RONModBaseGarrisonOccupantV1* units, std::uint32_t capacity, std::uint32_t* count) noexcept;
    static std::uint32_t read_city_buildings(std::int32_t owner, std::int32_t city_slot,
        RONModBaseCityBuildingsHeaderV1* city, RONModBaseCityBuildingV1* buildings,
        std::uint32_t capacity, std::uint32_t* count) noexcept;
    static std::uint32_t read_unit_garrison_building(const RONModBaseGarrisonObjectV1* unit,
        RONModBaseUnitGarrisonBuildingV1* building) noexcept;
    static std::uint32_t read_aircraft_flight(const RONModBaseGarrisonObjectV1* aircraft,
        RONModBaseAircraftFlightV1* flight) noexcept;
    static std::uint32_t read_aircraft_fuel(const RONModBaseGarrisonObjectV1* aircraft,
        RONModBaseAircraftFuelV1* fuel) noexcept;
    static std::uint32_t start_based_aircraft_patrol(const RONModBaseGarrisonObjectV1* aircraft,
        const RONModBaseGarrisonObjectV1* source, std::int32_t x, std::int32_t y) noexcept;
    static std::uint32_t start_based_aircraft_patrol_v2(const RONModBaseGarrisonObjectV1* aircraft,
        const RONModBaseGarrisonObjectV1* source, std::int32_t x, std::int32_t y, std::uint32_t anchor) noexcept;
    static std::uint32_t start_based_aircraft_transfer(const RONModBaseGarrisonObjectV1* aircraft,
        const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* destination) noexcept;
    static std::uint32_t read_ground_garrison_squad(const RONModBaseGarrisonObjectV1* captain,
        const RONModBaseGarrisonObjectV1* source, RONModBaseGarrisonObjectV1* members,
        std::uint32_t capacity, std::uint32_t* count) noexcept;
    static std::uint32_t move_ground_garrison_squad(const RONModBaseGarrisonObjectV1* captain,
        const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* destination,
        std::uint32_t* moved_count) noexcept;
    static std::uint32_t read_territory(RONModBaseTerritoryCellV1* cells, std::uint32_t cell_capacity,
        std::uint32_t* cell_count, RONModBaseTerritoryCityV1* cities, std::uint32_t city_capacity,
        std::uint32_t* city_count) noexcept;
};
}
