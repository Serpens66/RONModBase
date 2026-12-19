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
    static int __cdecl invoke_frame_script(void* runtime, const void* script, int count);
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
    static bool in_callback(std::uintptr_t base) noexcept;
    static bool apply_command(std::uintptr_t base, const CommandWorld& expected, ExecuteCommand execute,
        void* context) noexcept;
    static std::uint32_t queue_message(std::int32_t player, const char* message, std::uint32_t length) noexcept;
    static std::uint32_t queue_ping(std::int32_t player, std::int32_t color_player, std::int32_t x, std::int32_t y) noexcept;
    static std::uint32_t queue_colored_ping(std::int32_t player, std::uint32_t rgb,
        std::int32_t x, std::int32_t y) noexcept;
    static std::uint32_t read_units(std::uint32_t flags, RONModBaseSimulationUnitV1* units,
        std::uint32_t capacity, std::uint32_t* count) noexcept;
    static std::uint32_t read_garrison(std::int32_t owner, std::int32_t slot, std::uint32_t uid,
        RONModBaseGarrisonOccupantV1* occupants, std::uint32_t capacity, std::uint32_t* count) noexcept;
    static std::uint32_t read_building_garrison_room(std::int32_t owner, std::int32_t slot, std::uint32_t uid,
        RONModBaseBuildingGarrisonRoomV1* room) noexcept;
    static std::uint32_t check_building_garrison(const RONModBaseGarrisonObjectV1* unit,
        const RONModBaseGarrisonObjectV1* building, std::uint32_t* incoming_cost) noexcept;
    static std::uint32_t read_building_location(const RONModBaseGarrisonObjectV1* building,
        RONModBaseWorldPointV1* point) noexcept;
    static std::uint64_t read_building_generation(const RONModBaseGarrisonObjectV1* building,
        std::int32_t type_index) noexcept;
    static std::int32_t read_player_owner(std::int32_t seat) noexcept;
    static std::uint32_t read_retired_unit(const RONModBaseGarrisonObjectV1* unit,
        std::uint64_t generation, std::int32_t type_index, RONModBaseRetiredUnitV1* retirement) noexcept;
    static std::uint32_t remove_ground_garrison_squad(const RONModBaseGarrisonObjectV1* captain,
        const RONModBaseGarrisonObjectV1* source, std::uint32_t* removed) noexcept;
    static std::uint32_t limit_ground_unit_health(const RONModBaseGarrisonObjectV1* captain,
        std::uint32_t max_percent) noexcept;
    static std::uint64_t read_resident_unit_generation(const RONModBaseGarrisonObjectV1* unit,
        std::int32_t type_index) noexcept;
    static bool replace_local_colored_pings(const RONModBaseLocalColoredPingV1* points, std::uint32_t count) noexcept;
    static bool read_local_selected_units(std::int32_t type_index, RONModBaseLocalSelectedUnitV1* units,
        std::uint32_t capacity, RONModBaseLocalUnitSelectionV1* selection) noexcept;
    static bool read_local_selected_buildings(std::int32_t type_index,
        RONModBaseLocalSelectedBuildingV1* buildings, std::uint32_t capacity,
        RONModBaseLocalBuildingSelectionV1* selection) noexcept;
    static std::uint32_t read_local_building_garrison(const RONModBaseLocalBuildingSelectionV1* origin,
        const RONModBaseLocalSelectedBuildingV1* building, RONModBaseLocalGarrisonOccupantV1* occupants,
        std::uint32_t capacity, std::uint32_t* count) noexcept;
    static bool find_local_building_near(std::int32_t type_index, std::int32_t world_x, std::int32_t world_y,
        std::uint32_t maximum_distance, const RONModBaseLocalBuildingSelectionV1* origin,
        RONModBaseLocalSelectedBuildingV1* building) noexcept;
    static std::uint32_t match_resident_unit_type(const RONModBaseGarrisonObjectV1* unit,
        std::int32_t family, std::uint32_t* matched) noexcept;
    static std::uint32_t read_simulation_players(RONModBaseSimulationPlayersV1* players) noexcept;
    static std::uint32_t read_resident_unit_location(const RONModBaseGarrisonObjectV1* unit,
        RONModBaseResidentUnitLocationV1* location) noexcept;
    static std::uint32_t read_resident_units(std::int32_t owner, std::int32_t domain,
        RONModBaseGarrisonOccupantV1* units, std::uint32_t capacity, std::uint32_t* count) noexcept;
    static std::uint32_t count_resident_units(std::int32_t owner, std::int32_t domain,
        std::uint32_t role_mask, std::uint32_t* count) noexcept;
    static std::uint32_t count_resident_unit_families(std::int32_t owner, std::int32_t domain, std::uint32_t role_mask,
        const std::int32_t* families, std::uint32_t family_count, std::uint32_t* counts, std::uint32_t* total) noexcept;
    static std::uint32_t read_ai_trainers(std::int32_t owner, std::int32_t family, RONModBaseAiTrainerV1* trainers,
        std::uint32_t capacity, std::uint32_t* count) noexcept;
    static std::uint32_t read_ai_population(std::int32_t owner, RONModBaseAiPopulationV1* population) noexcept;
    static std::uint32_t read_ai_unit_training(std::int32_t owner, std::int32_t family,
        RONModBaseAiUnitTrainingV1* training) noexcept;
    static std::uint32_t read_ai_unit_training_v2(std::int32_t owner, std::int32_t family,
        RONModBaseAiUnitTrainingV2* training) noexcept;
    static std::uint32_t read_ai_unit_training_v3(std::int32_t owner, std::int32_t family,
        RONModBaseAiUnitTrainingV3* training) noexcept;
    static std::uint32_t read_player_unit_budget(std::int32_t owner, RONModBasePlayerUnitBudgetV1* budget) noexcept;
    static std::uint32_t queue_ai_unit_training(const RONModBaseGarrisonObjectV1* trainer, std::int32_t type_index) noexcept;
    static std::uint32_t read_simulation_buildings_v2(std::int32_t owner, std::int32_t type_index,
        std::uint32_t flags, RONModBaseSimulationBuildingV1* buildings, std::uint32_t capacity, std::uint32_t* count) noexcept;
    static std::uint32_t read_building_workforce_v2(const RONModBaseGarrisonObjectV1* building,
        RONModBaseBuildingWorkforceV2* workforce) noexcept;
    static std::uint32_t read_player_economy_snapshot(std::int32_t owner, RONModBasePlayerEconomyV1* economy,
        RONModBaseCityEconomyV1* cities, std::uint32_t capacity, std::uint32_t* count) noexcept;
    static std::uint32_t read_building_workforce(const RONModBaseGarrisonObjectV1* building,
        RONModBaseBuildingWorkforceV1* workforce) noexcept;
    static std::uint32_t read_player_army_snapshot(std::int32_t owner, std::int32_t domain,
        std::uint32_t role_mask, RONModBaseSimulationArmyV1* armies, std::uint32_t army_capacity,
        std::uint32_t* army_count, RONModBaseSimulationArmyMemberV1* members, std::uint32_t member_capacity,
        std::uint32_t* member_count) noexcept;
    static std::uint32_t detach_ai_land_army_squad(const RONModBaseGarrisonObjectV1* captain,
        std::uint32_t flags) noexcept;
    static std::uint32_t raise_ai_air_weight(std::int32_t owner, std::int32_t minimum) noexcept;
    static std::uint32_t read_filtered_units(std::int32_t owner, std::int32_t domain, std::uint32_t role_mask,
        RONModBaseSimulationUnitV1* units, std::uint32_t capacity, std::uint32_t* count) noexcept;
    static std::uint32_t produce_ai_city_building(const RONModBaseGarrisonObjectV1* center, std::int32_t city_slot,
        std::int32_t building_type) noexcept;
    static std::uint32_t read_simulation_buildings(std::int32_t owner, std::int32_t type_index,
        RONModBaseSimulationBuildingV1* buildings, std::uint32_t capacity, std::uint32_t* count) noexcept;
    static std::uint32_t read_simulation_city_centers(RONModBaseSimulationCityCenterV1* cities,
        std::uint32_t capacity, std::uint32_t* count) noexcept;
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
    static std::uint32_t start_idle_based_aircraft_patrol(const RONModBaseGarrisonObjectV1* aircraft,
        const RONModBaseGarrisonObjectV1* source, std::int32_t x, std::int32_t y, std::uint32_t anchor) noexcept;
    static std::uint32_t replace_airborne_aircraft_order(const RONModBaseGarrisonObjectV1* aircraft,
        const RONModBaseAirborneAircraftOrderV1* order, bool require_idle = false) noexcept;
    static std::uint32_t return_idle_aircraft(const RONModBaseGarrisonObjectV1* aircraft,
        const RONModBaseGarrisonObjectV1* home) noexcept;
    static std::uint32_t clear_building_gather_route(const RONModBaseGarrisonObjectV1* building) noexcept;
    static std::uint32_t recover_building_gather_route(const RONModBaseGarrisonObjectV1* building,
        const RONModBaseGarrisonObjectV1* reserved, std::uint32_t reserved_count) noexcept;
    static std::uint32_t cancel_parked_aircraft_order(const RONModBaseGarrisonObjectV1* aircraft,
        const RONModBaseAirborneAircraftOrderV1* expected) noexcept;
    static std::uint32_t start_based_aircraft_attack(const RONModBaseGarrisonObjectV1* aircraft,
        const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* target) noexcept;
    static std::uint32_t resume_aircraft_transfer(const RONModBaseGarrisonObjectV1* aircraft,
        const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* transfer_destination) noexcept;
    static std::uint32_t redirect_aircraft_transfer(const RONModBaseGarrisonObjectV1* aircraft,
        const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* transfer_destination,
        std::int32_t x, std::int32_t y) noexcept;
    static std::uint32_t replace_matching_aircraft_patrol(const RONModBaseGarrisonObjectV1* aircraft,
        const RONModBaseGarrisonObjectV1* source, std::int32_t expected_x, std::int32_t expected_y,
        const RONModBaseAirborneAircraftOrderV1* replacement) noexcept;
    static std::uint32_t start_based_aircraft_transfer(const RONModBaseGarrisonObjectV1* aircraft,
        const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* destination) noexcept;
    static std::uint32_t start_idle_based_aircraft_transfer(const RONModBaseGarrisonObjectV1* aircraft,
        const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* destination) noexcept;
    static std::uint32_t read_ground_garrison_squad(const RONModBaseGarrisonObjectV1* captain,
        const RONModBaseGarrisonObjectV1* source, RONModBaseGarrisonObjectV1* members,
        std::uint32_t capacity, std::uint32_t* count) noexcept;
    static std::uint32_t move_ground_garrison_squad(const RONModBaseGarrisonObjectV1* captain,
        const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* destination,
        std::uint32_t* moved_count) noexcept;
    static std::uint32_t unload_ground_garrison_squad(const RONModBaseGarrisonObjectV1* captain,
        const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* anchor,
        std::int32_t x, std::int32_t y, RONModBaseGroundGarrisonUnloadV1* report) noexcept;
    static std::uint32_t exit_ground_garrison_squad(const RONModBaseGarrisonObjectV1* captain,
        const RONModBaseGarrisonObjectV1* source, std::uint32_t* exited) noexcept;
    static std::uint32_t read_territory(RONModBaseTerritoryCellV1* cells, std::uint32_t cell_capacity,
        std::uint32_t* cell_count, RONModBaseTerritoryCityV1* cities, std::uint32_t city_capacity,
        std::uint32_t* city_count) noexcept;
};
}
