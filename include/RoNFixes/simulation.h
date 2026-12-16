#ifndef RONMODBASE_SIMULATION_H
#define RONMODBASE_SIMULATION_H

#include <RoNFixes/hook_groups.h>
#include <RoNFixes/buildings.h>
#include <RoNFixes/economy.h>

#define RONMODBASE_SUBSCRIBE_SIMULATION_FRAME_V1_EXPORT "RoNModBaseSubscribeSimulationFrameV1"
#define RONMODBASE_READ_TERRITORY_SNAPSHOT_V1_EXPORT "RoNModBaseReadTerritorySnapshotV1"
#define RONMODBASE_READ_CITY_BUILDINGS_V1_EXPORT "RoNModBaseReadCityBuildingsV1"
#define RONMODBASE_PRODUCE_AI_CITY_BUILDING_V1_EXPORT "RoNModBaseProduceAiCityBuildingV1"
#define RONMODBASE_READ_SIMULATION_UNITS_V1_EXPORT "RoNModBaseReadSimulationUnitsV1"
#define RONMODBASE_READ_FILTERED_SIMULATION_UNITS_V1_EXPORT "RoNModBaseReadFilteredSimulationUnitsV1"
#define RONMODBASE_READ_SIMULATION_BUILDINGS_V1_EXPORT "RoNModBaseReadSimulationBuildingsV1"
#define RONMODBASE_READ_SIMULATION_CITY_CENTERS_V1_EXPORT "RoNModBaseReadSimulationCityCentersV1"
#define RONMODBASE_COUNT_RESIDENT_UNIT_FAMILIES_V1_EXPORT "RoNModBaseCountResidentUnitFamiliesV1"
#define RONMODBASE_READ_AI_TRAINERS_V1_EXPORT "RoNModBaseReadAiTrainersV1"
#define RONMODBASE_READ_AI_POPULATION_V1_EXPORT "RoNModBaseReadAiPopulationV1"
#define RONMODBASE_READ_SIMULATION_PLAYERS_V1_EXPORT "RoNModBaseReadSimulationPlayersV1"
#define RONMODBASE_READ_RESIDENT_UNITS_V1_EXPORT "RoNModBaseReadResidentUnitsV1"
#define RONMODBASE_COUNT_RESIDENT_UNITS_V1_EXPORT "RoNModBaseCountResidentUnitsV1"
#define RONMODBASE_READ_AI_UNIT_TRAINING_V1_EXPORT "RoNModBaseReadAiUnitTrainingV1"
#define RONMODBASE_READ_AI_UNIT_TRAINING_V2_EXPORT "RoNModBaseReadAiUnitTrainingV2"
#define RONMODBASE_READ_AI_UNIT_TRAINING_V3_EXPORT "RoNModBaseReadAiUnitTrainingV3"
#define RONMODBASE_READ_PLAYER_UNIT_BUDGET_V1_EXPORT "RoNModBaseReadPlayerUnitBudgetV1"
#define RONMODBASE_QUEUE_AI_UNIT_TRAINING_V1_EXPORT "RoNModBaseQueueAiUnitTrainingV1"
#define RONMODBASE_DETACH_AI_LAND_ARMY_SQUAD_V1_EXPORT "RoNModBaseDetachAiLandArmySquadV1"
#define RONMODBASE_RAISE_AI_AIR_WEIGHT_V1_EXPORT "RoNModBaseRaiseAiAirWeightV1"
#define RONMODBASE_READ_RESIDENT_UNIT_LOCATION_V1_EXPORT "RoNModBaseReadResidentUnitLocationV1"
#define RONMODBASE_MATCH_RESIDENT_UNIT_TYPE_V1_EXPORT "RoNModBaseMatchResidentUnitTypeV1"
#define RONMODBASE_READ_GARRISON_V1_EXPORT "RoNModBaseReadGarrisonV1"
#define RONMODBASE_READ_UNIT_GARRISON_BUILDING_V1_EXPORT "RoNModBaseReadUnitGarrisonBuildingV1"
#define RONMODBASE_REQUEST_OBJECT_LIFETIMES_V1_EXPORT "RoNModBaseRequestObjectLifetimesV1"
#define RONMODBASE_READ_SIMULATION_PLAYER_OWNER_V1_EXPORT "RoNModBaseReadSimulationPlayerOwnerV1"
#define RONMODBASE_READ_BUILDING_GENERATION_V1_EXPORT "RoNModBaseReadBuildingGenerationV1"
#define RONMODBASE_READ_BUILDING_LOCATION_V1_EXPORT "RoNModBaseReadBuildingLocationV1"
#define RONMODBASE_READ_RESIDENT_UNIT_GENERATION_V1_EXPORT "RoNModBaseReadResidentUnitGenerationV1"
#define RONMODBASE_READ_RETIRED_UNIT_V1_EXPORT "RoNModBaseReadRetiredUnitV1"
#define RONMODBASE_REMOVE_GROUND_GARRISON_SQUAD_V1_EXPORT "RoNModBaseRemoveGroundGarrisonSquadV1"
#define RONMODBASE_LIMIT_GROUND_UNIT_HEALTH_V1_EXPORT "RoNModBaseLimitGroundUnitHealthV1"
#define RONMODBASE_READ_BUILDING_GARRISON_ROOM_V1_EXPORT "RoNModBaseReadBuildingGarrisonRoomV1"
#define RONMODBASE_CHECK_BUILDING_GARRISON_V1_EXPORT "RoNModBaseCheckBuildingGarrisonV1"
#define RONMODBASE_READ_AIRCRAFT_FLIGHT_V1_EXPORT "RoNModBaseReadAircraftFlightV1"
#define RONMODBASE_READ_AIRCRAFT_FUEL_V1_EXPORT "RoNModBaseReadAircraftFuelV1"
#define RONMODBASE_START_BASED_AIRCRAFT_PATROL_V1_EXPORT "RoNModBaseStartBasedAircraftPatrolV1"
#define RONMODBASE_START_BASED_AIRCRAFT_PATROL_V2_EXPORT "RoNModBaseStartBasedAircraftPatrolV2"
#define RONMODBASE_START_BASED_AIRCRAFT_TRANSFER_V1_EXPORT "RoNModBaseStartBasedAircraftTransferV1"
#define RONMODBASE_START_IDLE_BASED_AIRCRAFT_TRANSFER_V1_EXPORT "RoNModBaseStartIdleBasedAircraftTransferV1"
#define RONMODBASE_START_BASED_AIRCRAFT_ATTACK_V1_EXPORT "RoNModBaseStartBasedAircraftAttackV1"
#define RONMODBASE_REPLACE_AIRBORNE_AIRCRAFT_ORDER_V1_EXPORT "RoNModBaseReplaceAirborneAircraftOrderV1"
#define RONMODBASE_REPLACE_MATCHING_AIRCRAFT_PATROL_V1_EXPORT "RoNModBaseReplaceMatchingAircraftPatrolV1"
#define RONMODBASE_REDIRECT_AIRCRAFT_TRANSFER_V1_EXPORT "RoNModBaseRedirectAircraftTransferV1"
#define RONMODBASE_RESUME_AIRCRAFT_TRANSFER_V1_EXPORT "RoNModBaseResumeAircraftTransferV1"
#define RONMODBASE_RETURN_IDLE_AIRCRAFT_V1_EXPORT "RoNModBaseReturnIdleAircraftV1"
#define RONMODBASE_START_IDLE_BASED_AIRCRAFT_PATROL_V1_EXPORT "RoNModBaseStartIdleBasedAircraftPatrolV1"
#define RONMODBASE_CLEAR_BUILDING_GATHER_ROUTE_V1_EXPORT "RoNModBaseClearBuildingGatherRouteV1"
#define RONMODBASE_CLEAR_BUILDING_GATHER_ROUTE_V2_EXPORT "RoNModBaseClearBuildingGatherRouteV2"
#define RONMODBASE_CANCEL_PARKED_AIRCRAFT_ORDER_V1_EXPORT "RoNModBaseCancelParkedAircraftOrderV1"
#define RONMODBASE_READ_GROUND_GARRISON_SQUAD_V1_EXPORT "RoNModBaseReadGroundGarrisonSquadV1"
#define RONMODBASE_MOVE_GROUND_GARRISON_SQUAD_V1_EXPORT "RoNModBaseMoveGroundGarrisonSquadV1"
#define RONMODBASE_UNLOAD_GROUND_GARRISON_SQUAD_V1_EXPORT "RoNModBaseUnloadGroundGarrisonSquadV1"
#define RONMODBASE_EXIT_GROUND_GARRISON_SQUAD_V1_EXPORT "RoNModBaseExitGroundGarrisonSquadV1"
#define RONMODBASE_QUEUE_SIMULATION_MESSAGE_V1_EXPORT "RoNModBaseQueueSimulationMessageV1"
#define RONMODBASE_QUEUE_SIMULATION_PING_V1_EXPORT "RoNModBaseQueueSimulationPingV1"
#define RONMODBASE_QUEUE_LOCAL_COLORED_MINIMAP_PING_V1_EXPORT "RoNModBaseQueueLocalColoredMinimapPingV1"
#define RONMODBASE_SUBSCRIBE_SIMULATION_RULES_V1_EXPORT "RoNModBaseSubscribeSimulationRulesV1"
#define RONMODBASE_SUBSCRIBE_NAMED_SIMULATION_STATE_V1_EXPORT "RoNModBaseSubscribeNamedSimulationStateV1"

typedef struct RONModBaseSimulationFrameV1 {
    uint32_t size;
    int32_t frame;
    int32_t width;  /* World cells, zero if the world is unavailable. */
    int32_t height;
} RONModBaseSimulationFrameV1;

/* Before gameplay work on an admitted simulation frame, after any native
   restore. The frame counter may move backwards on load or replay. Runs in
   plugin priority order on the simulation thread. Borrow event only during the
   call. Subscribe once during prepare. Uses RONModBaseHookGroupResult. Any mod
   using this event to change shared gameplay must declare a required feature. */
typedef void (__stdcall *RONModBaseOnSimulationFrameV1Fn)(const RONModBaseSimulationFrameV1* event);
typedef uint32_t (__stdcall *RONModBaseSubscribeSimulationFrameV1Fn)(RONModBaseOnSimulationFrameV1Fn callback);

enum RONModBaseSimulationMessageResult {
    RONMODBASE_SIMULATION_MESSAGE_QUEUED = 0,
    RONMODBASE_SIMULATION_MESSAGE_OTHER_PLAYER = 1,
    RONMODBASE_SIMULATION_MESSAGE_UNAVAILABLE = 2,
    RONMODBASE_SIMULATION_MESSAGE_INVALID_ARGUMENT = 3,
    RONMODBASE_SIMULATION_MESSAGE_FULL = 4
};

/* Only during a simulation-frame callback. Queue 1 to 127 bytes of narrow
   text without a terminator. The host copies valid text and displays it in
   submission order after the callbacks for that frame, only on the local
   player's screen. A queued message has no gameplay or save-state effects.
   The host accepts at most eight local messages per callback dispatch. */
typedef uint32_t (__stdcall *RONModBaseQueueSimulationMessageV1Fn)(int32_t player,
    const char* message, uint32_t length);

/* Uses the simulation message results. Queue a stock audible world-map and
   minimap ping for the currently viewed player. Color player is a stock
   player index. X and Y are world coordinates (768 units per world cell).
   At most eight per callback dispatch. Each native ping replaces the
   previous scene marker. No command or network packet is sent. */
typedef uint32_t (__stdcall *RONModBaseQueueSimulationPingV1Fn)(int32_t player,
    int32_t color_player, int32_t world_x, int32_t world_y);

/* Request the local colored-ping service in prepare. Queues a local, audible
   world-map and minimap marker without clearing existing pings. Uses
   0x00BBGGRR and returns a simulation message status. The eight slots are
   shared with stock pings per frame or command callback dispatch. Delivery
   uses the current world and native timed-ping lifetime after the callback. */
typedef uint32_t (__stdcall *RONModBaseQueueLocalColoredMinimapPingV1Fn)(int32_t player,
    uint32_t rgb, int32_t world_x, int32_t world_y);

typedef uint32_t (__stdcall *RONModBaseWriteSimulationStateV1Fn)(uint8_t* data, uint32_t length);
typedef uint32_t (__stdcall *RONModBaseValidateSimulationStateV1Fn)(const uint8_t* data, uint32_t length);
typedef void (__stdcall *RONModBaseRestoreSimulationStateV1Fn)(const uint8_t* data, uint32_t length);

typedef struct RONModBaseSimulationStateV1 {
    uint32_t size;
    uint32_t version;
    uint32_t length; /* Constant payload size, 1 to 65536 bytes. */
    RONModBaseWriteSimulationStateV1Fn write;
    RONModBaseValidateSimulationStateV1Fn validate;
    RONModBaseRestoreSimulationStateV1Fn restore;
} RONModBaseSimulationStateV1;

/* During prepare, register an independent state block in the caller's plugin
   namespace. Names use lowercase ASCII letters, digits and underscores.
   Plugin ID, slash and name together must fit in 63 bytes. Each name is unique
   within that plugin. State and name are copied on success. A named block may
   coexist with the original unnamed block. Both follow the same write,
   validation, restore, reset and multiplayer agreement rules. No simulation
   frame callback is installed by this call. */
typedef uint32_t (__stdcall *RONModBaseSubscribeNamedSimulationStateV1Fn)(
    const char* name, uint32_t name_length, const RONModBaseSimulationStateV1* state,
    RONModBaseHookConflictV1* conflict);

typedef struct RONModBaseSimulationRulesV1 {
    uint32_t size;
    RONModBaseOnSimulationFrameV1Fn frame;
    const RONModBaseConstructionWorkSubscriberV1* construction;
    const RONModBaseEconomySubscriberV1* economy;
    const RONModBaseSimulationStateV1* state;
} RONModBaseSimulationRulesV1;

/* Prepare an interdependent set of simulation callbacks. NULL members are
   omitted. The host checks ownership and live bytes for all needed sites
   together. A refusal leaves this call's subscriptions unregistered. On a
   conflict the optional result names the earlier owner and overlapping site.
   A service already accepted for this plugin cannot be subscribed twice.
   The host copies every supplied descriptor before returning. Optional state
   enters the multiplayer agreement. Write and validate return nonzero for
   success. Validate cannot change state. Restore runs only after validation.
   NULL data with zero length clears the state on world close or legacy loads.
   Callback buffers are borrowed for the duration of the call. */
typedef uint32_t (__stdcall *RONModBaseSubscribeSimulationRulesV1Fn)(const RONModBaseSimulationRulesV1* rules,
    RONModBaseHookConflictV1* conflict);

typedef struct RONModBaseTerritoryCellV1 {
    int16_t region; /* Primary native world region. */
    int8_t owner;  /* Primary owner, signed native value. */
    int8_t land;   /* Native terrain class, zero for land. */
} RONModBaseTerritoryCellV1;

typedef struct RONModBaseTerritoryCityV1 {
    int32_t owner;
    int32_t city_slot;
    int32_t coord_x; /* Decoded native Coord. */
    int32_t coord_y;
    uint32_t is_capital;
} RONModBaseTerritoryCityV1;

enum RONModBaseTerritorySnapshotResult {
    RONMODBASE_TERRITORY_SNAPSHOT_OK = 0,
    RONMODBASE_TERRITORY_SNAPSHOT_BUFFER_TOO_SMALL = 1,
    RONMODBASE_TERRITORY_SNAPSHOT_UNAVAILABLE = 2
};

/* Only within a simulation-frame callback. Supply cell and city buffers with
   their capacities. The host writes required lengths even for insufficient
   buffers and leaves their contents untouched in that case. Cells are in rows
   of width from the frame, cities in owner and slot order. Either output may
   be omitted by supplying a NULL buffer. Count outputs are required. */
typedef uint32_t (__stdcall *RONModBaseReadTerritorySnapshotV1Fn)(RONModBaseTerritoryCellV1* cells,
    uint32_t cell_capacity, uint32_t* cell_count, RONModBaseTerritoryCityV1* cities,
    uint32_t city_capacity, uint32_t* city_count);

typedef struct RONModBaseSimulationUnitV1 {
    int32_t owner;
    int32_t object_slot;
    uint32_t object_uid; /* Native unsigned UID at the time of this sample. */
    int32_t type_index;   /* Native unit type, or -1 if unavailable. */
    int32_t coord_x;     /* Decoded native Coord. One world cell spans 768. */
    int32_t coord_y;
    uint32_t outside_world;
} RONModBaseSimulationUnitV1;

enum RONModBaseSimulationUnitFlags {
    RONMODBASE_SIMULATION_UNITS_OFF_MAP_ONLY = 1
};

enum RONModBaseSimulationUnitsResult {
    RONMODBASE_SIMULATION_UNITS_OK = 0,
    RONMODBASE_SIMULATION_UNITS_BUFFER_TOO_SMALL = 1,
    RONMODBASE_SIMULATION_UNITS_UNAVAILABLE = 2,
    RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT = 3
};

/* Only during a simulation-frame callback. Reads active unit slots of the
   eight player lists in owner and slot order. Use zero flags for all units.
   A NULL buffer queries the length. The host writes the required count and
   leaves entries untouched if capacity is insufficient. */
typedef uint32_t (__stdcall *RONModBaseReadSimulationUnitsV1Fn)(uint32_t flags,
    RONModBaseSimulationUnitV1* units, uint32_t capacity, uint32_t* count);

/* During a live simulation frame, read one regular owner's active units
   outside containers and within the map. Domain -1 matches any movement
   domain. All bits in role_mask must be present in the native unit type
   role. Uses the simulation-units result codes and count/buffer convention. */
typedef uint32_t (__stdcall *RONModBaseReadFilteredSimulationUnitsV1Fn)(
    int32_t owner, int32_t domain, uint32_t role_mask,
    RONModBaseSimulationUnitV1* units, uint32_t capacity, uint32_t* count);

#define RONMODBASE_READ_PLAYER_ARMY_SNAPSHOT_V1_EXPORT "RoNModBaseReadPlayerArmySnapshotV1"

typedef struct RONModBaseSimulationArmyV1 {
    int32_t owner, army_slot;
    uint32_t status;
    int32_t domain;
} RONModBaseSimulationArmyV1;

typedef struct RONModBaseSimulationArmyMemberV1 {
    RONModBaseSimulationUnitV1 unit;
    int32_t group_slot; /* -1 when not in a live group. */
    int32_t army_slot;  /* -1 when the group has no army. */
} RONModBaseSimulationArmyMemberV1;

/* During a live simulation frame. Active armies include every movement domain.
   Members are active owner units outside containers, filtered by domain (-1 for all)
   and required role bits. Coordinates retain native units, 768 per world cell.
   Query both counts with NULL buffers. An insufficient non-NULL buffer leaves both
   arrays untouched and returns BUFFER_TOO_SMALL. Uses SimulationUnitsResult.
   A member's army index may refer to an inactive army. Do not infer activity from membership. */
typedef uint32_t (__stdcall *RONModBaseReadPlayerArmySnapshotV1Fn)(
    int32_t owner, int32_t domain, uint32_t role_mask,
    RONModBaseSimulationArmyV1* armies, uint32_t army_capacity, uint32_t* army_count,
    RONModBaseSimulationArmyMemberV1* members, uint32_t member_capacity, uint32_t* member_count);

typedef struct RONModBaseGarrisonOccupantV1 {
    int32_t owner;
    int32_t object_slot;
    uint32_t object_uid;
    int32_t type_index;
    int32_t domain; /* Native domain, including 0 land, 1 sea and 2 air. */
} RONModBaseGarrisonOccupantV1;

/* During a live simulation frame, read one regular owner's active and verified
   contained units in native slot order. Use domain -1 for all movement domains.
   Uses RONModBaseSimulationUnitsResult and the same count/buffer convention as
   ReadSimulationUnitsV1. The returned identities apply to the current frame. */
typedef uint32_t (__stdcall *RONModBaseReadResidentUnitsV1Fn)(int32_t owner, int32_t domain,
    RONModBaseGarrisonOccupantV1* units, uint32_t capacity, uint32_t* count);

enum RONModBaseDetachArmySquadFlags {
    RONMODBASE_ARMY_DETACH_FIXED_WING_ONLY = 1u
};

enum RONModBaseDetachArmySquadResult {
    RONMODBASE_ARMY_SQUAD_DETACHED = 0,
    RONMODBASE_ARMY_SQUAD_NOT_MEMBER = 1,
    RONMODBASE_ARMY_SQUAD_UNAVAILABLE = 2,
    RONMODBASE_ARMY_SQUAD_INVALID_ARGUMENT = 3
};

typedef struct RONModBaseSimulationPlayersV1 {
    uint32_t active_mask;
    uint32_t human_mask;             /* Active humans. Other active leaders are AI. */
    uint32_t enemy_mask[8];          /* Either side's state is war, as in LeaderData::is_enemy. */
    uint32_t outgoing_enemy_mask[8]; /* This owner's own diplomatic state is war. */
} RONModBaseSimulationPlayersV1;

/* During a live simulation frame, read the regular owners (bits 0 through 7).
   Masks omit inactive owners and each owner's own slot. Uses
   RONModBaseSimulationUnitsResult. Clears the output on failure. */
typedef uint32_t (__stdcall *RONModBaseReadSimulationPlayersV1Fn)(RONModBaseSimulationPlayersV1* players);

enum RONModBaseReadGarrisonResult {
    RONMODBASE_READ_GARRISON_OK = 0,
    RONMODBASE_READ_GARRISON_BUFFER_TOO_SMALL = 1,
    RONMODBASE_READ_GARRISON_UNAVAILABLE = 2,
    RONMODBASE_READ_GARRISON_INVALID_ARGUMENT = 3,
    RONMODBASE_READ_GARRISON_CONTAINER_MISSING = 4,
    RONMODBASE_READ_GARRISON_INVALID_CHAIN = 5,
    RONMODBASE_READ_GARRISON_NOT_BUILDING = 6,
    RONMODBASE_READ_GARRISON_SQUAD_UNAVAILABLE = 7,
    RONMODBASE_READ_GARRISON_UNIT_MISSING = 8
};

/* Only during a simulation-frame callback. Reads the direct occupants of a
   active building or transport in native list order, including allied passengers.
   This is a list of object slots, not the native weighted room calculation.
   A NULL buffer queries the length. The required count is returned on success
   or insufficient capacity. Errors leave the supplied entries untouched.
   The unsigned UID identifies the sampled slot only; do not keep it as a
   substitute for a world-bound object generation across callbacks. */
typedef uint32_t (__stdcall *RONModBaseReadGarrisonV1Fn)(int32_t owner, int32_t slot, uint32_t uid,
    RONModBaseGarrisonOccupantV1* occupants, uint32_t capacity, uint32_t* count);

typedef struct RONModBaseBuildingGarrisonRoomV1 {
    uint32_t capacity;
    uint32_t occupied; /* Native weighted occupancy. May exceed capacity. */
    uint32_t remaining; /* Zero when full or already over capacity. */
} RONModBaseBuildingGarrisonRoomV1;

/* Only during a simulation-frame callback. Reads native room for a building
   of a regular player (0..7). Returns a RONModBaseReadGarrisonResult. The
   result is a snapshot, not an admission decision or a reservation. The
   caller still applies the current unit eligibility and incoming cost. */
typedef uint32_t (__stdcall *RONModBaseReadBuildingGarrisonRoomV1Fn)(int32_t owner, int32_t slot, uint32_t uid,
    RONModBaseBuildingGarrisonRoomV1* room);

typedef struct RONModBaseGarrisonObjectV1 {
    int32_t owner;
    int32_t object_slot;
    uint32_t object_uid;
} RONModBaseGarrisonObjectV1;

/* During a live AI simulation frame, detach a verified captain and its native
   squad from its current land army. The identity must come from this frame.
   The host preserves existing unit orders and keeps both memberships consistent. */
typedef uint32_t (__stdcall *RONModBaseDetachAiLandArmySquadV1Fn)(
    const RONModBaseGarrisonObjectV1* captain, uint32_t flags);

typedef struct RONModBaseResidentUnitLocationV1 {
    int32_t world_x;
    int32_t world_y;
    int32_t domain;
    uint32_t contained; /* The native inside link is set. Coordinates need not describe world presence. */
} RONModBaseResidentUnitLocationV1;

/* During a live simulation frame, read the current coordinate and physical
   containment state of an exact unit. A local input or HUD callback can use
   this reader for its own units. Uses RONModBaseReadGarrisonResult.
   Clears the output on failure. */
typedef uint32_t (__stdcall *RONModBaseReadResidentUnitLocationV1Fn)(
    const RONModBaseGarrisonObjectV1* unit, RONModBaseResidentUnitLocationV1* location);

/* During a live simulation frame, check the exact resident unit's native type
   family (non-strict ObjectTypeData::is). Uses RONModBaseReadGarrisonResult.
   On success matched is zero or one. Otherwise it is cleared. */
typedef uint32_t (__stdcall *RONModBaseMatchResidentUnitTypeV1Fn)(
    const RONModBaseGarrisonObjectV1* unit, int32_t family, uint32_t* matched);

typedef struct RONModBaseUnitGarrisonBuildingV1 {
    RONModBaseGarrisonObjectV1 identity;
    int32_t type_index;
    int32_t world_x;
    int32_t world_y;
} RONModBaseUnitGarrisonBuildingV1;

typedef struct RONModBaseCityBuildingsHeaderV1 {
    uint32_t flags; /* Native unsigned CityData flags. */
    int32_t race;   /* Native CityData race, which can differ from the current owner. */
    RONModBaseGarrisonObjectV1 center;
} RONModBaseCityBuildingsHeaderV1;

typedef struct RONModBaseCityBuildingV1 {
    RONModBaseGarrisonObjectV1 identity;
    int32_t world_x;
    int32_t world_y;
    int32_t type_index;
    int32_t hits;   /* Native base for damage in the current construction state. */
    int32_t damage;
    uint32_t active;
} RONModBaseCityBuildingV1;

/* Count resident owner units, including contained units. Domain -1 accepts
   every domain. Each selected role bit must be present. Uses the simulation
   units results and reads only during a live simulation callback. */
typedef uint32_t (__stdcall *RONModBaseCountResidentUnitsV1Fn)(
    int32_t owner, int32_t domain, uint32_t role_mask, uint32_t* count);

/* The total includes every resident matching domain and role_mask, including
   contained units. Each resident counts in its first matching family only.
   Pass 1 to 364 unit family IDs, with one result slot per family. */
typedef uint32_t (__stdcall *RONModBaseCountResidentUnitFamiliesV1Fn)(
    int32_t owner, int32_t domain, uint32_t role_mask, const int32_t* families, uint32_t family_count,
    uint32_t* counts, uint32_t* total);

typedef struct RONModBaseAiTrainerV1 {
    RONModBaseGarrisonObjectV1 identity;
    uint32_t queued; /* All native entries, including the current order. */
    uint32_t capacity;
} RONModBaseAiTrainerV1;

/* Snapshot completed buildings in the native type family in owner slot order
   during a simulation frame. Uses the simulation-units result codes. */
typedef uint32_t (__stdcall *RONModBaseReadAiTrainersV1Fn)(
    int32_t owner, int32_t family, RONModBaseAiTrainerV1* trainers, uint32_t capacity, uint32_t* count);

typedef struct RONModBaseAiPopulationV1 {
    int32_t cap;
    int32_t controlled_population; /* Current native population with unit weights. */
    int32_t effective_population;  /* Cached native estimate including pending production. */
} RONModBaseAiPopulationV1;

/* Read the native population values of an active AI player in a simulation frame.
   The effective estimate is refreshed by the native AI production pass. */
typedef uint32_t (__stdcall *RONModBaseReadAiPopulationV1Fn)(int32_t owner, RONModBaseAiPopulationV1* population);

typedef struct RONModBaseAiUnitTrainingV1 {
    int32_t type_index; /* Player's current variant, or -1. */
    uint32_t queued;
    uint32_t available;
    int32_t controlled_population; /* Native population used, with unit weights. */
} RONModBaseAiUnitTrainingV1;

/* Read the player's current variant and its exact native queue count.
   Uses the simulation units results. Only for an active AI player. */
typedef uint32_t (__stdcall *RONModBaseReadAiUnitTrainingV1Fn)(
    int32_t owner, int32_t family, RONModBaseAiUnitTrainingV1* training);

typedef struct RONModBaseAiUnitTrainingV2 {
    RONModBaseAiUnitTrainingV1 unit;
    uint32_t population_cost;
    uint32_t unit_slots; /* Physical slots for the native squad, including its leader. */
} RONModBaseAiUnitTrainingV2;

typedef uint32_t (__stdcall *RONModBaseReadAiUnitTrainingV2Fn)(
    int32_t owner, int32_t family, RONModBaseAiUnitTrainingV2* training);

/* Same native calls and weighted validation as V2. native_availability is the
   exact signed native result, even if V2 validation clears unit.unit.available.
   availability_queried is 0 when no usable variant/upgrade could be resolved;
   then native_availability is 0 without implying a native rejection. */
typedef struct RONModBaseAiUnitTrainingV3 {
    RONModBaseAiUnitTrainingV2 unit;
    int32_t native_availability;
    uint32_t availability_queried;
} RONModBaseAiUnitTrainingV3;

typedef uint32_t (__stdcall *RONModBaseReadAiUnitTrainingV3Fn)(
    int32_t owner, int32_t family, RONModBaseAiUnitTrainingV3* training);

typedef struct RONModBasePlayerUnitBudgetV1 {
    uint32_t live_slots;           /* Includes contained units and squad members. */
    uint32_t free_slots;           /* Confirmed allocation room before pending orders. */
    uint64_t queued_slots;         /* Native unit queues multiplied by squad size. */
    uint64_t queued_population;    /* Native unit queues multiplied by population cost. */
} RONModBasePlayerUnitBudgetV1;

/* During a live simulation frame, read the unit allocation budget of an active
   regular owner, including humans. Pending carrier aircraft and script-spawned
   units are outside this estimate. Uses the simulation-units result codes. */
typedef uint32_t (__stdcall *RONModBaseReadPlayerUnitBudgetV1Fn)(
    int32_t owner, RONModBasePlayerUnitBudgetV1* budget);

enum RONModBaseQueueAiUnitTrainingResult {
    RONMODBASE_AI_UNIT_TRAINING_QUEUED = 0,
    RONMODBASE_AI_UNIT_TRAINING_INVALID_ARGUMENT = 1,
    RONMODBASE_AI_UNIT_TRAINING_UNAVAILABLE = 2,
    RONMODBASE_AI_UNIT_TRAINING_TRAINER_MISSING = 3,
    RONMODBASE_AI_UNIT_TRAINING_TYPE_UNAVAILABLE = 4,
    RONMODBASE_AI_UNIT_TRAINING_CANNOT_PAY = 5,
    RONMODBASE_AI_UNIT_TRAINING_NATIVE_REFUSAL = 6
};

/* Ask the admitted native trainer to queue one unit for an active AI owner.
   Preserves resources reserved for other native orders. Multiplayer-required. */
typedef uint32_t (__stdcall *RONModBaseQueueAiUnitTrainingV1Fn)(
    const RONModBaseGarrisonObjectV1* trainer, int32_t type_index);

/* Raise the effective native air production weight to at least minimum in
   units of 1/256 (range 1 to 32768). Higher simultaneous floors prevail.
   Uses the simulation units results. AI-only and multiplayer-required. */
typedef uint32_t (__stdcall *RONModBaseRaiseAiAirWeightV1Fn)(int32_t owner, int32_t minimum);

enum RONModBaseProduceAiCityBuildingResult {
    RONMODBASE_AI_CITY_BUILDING_CREATED = 0,
    RONMODBASE_AI_CITY_BUILDING_INVALID_ARGUMENT = 1,
    RONMODBASE_AI_CITY_BUILDING_UNAVAILABLE = 2,
    RONMODBASE_AI_CITY_BUILDING_CITY_MISSING = 3,
    RONMODBASE_AI_CITY_BUILDING_TYPE_UNAVAILABLE = 4,
    RONMODBASE_AI_CITY_BUILDING_NO_ROOM = 5,
    RONMODBASE_AI_CITY_BUILDING_CANNOT_PAY = 6,
    RONMODBASE_AI_CITY_BUILDING_NATIVE_REFUSAL = 7
};

/* Only during an admitted simulation callback. Request native site selection,
   payment and builder assignment for a currently active AI city. Revalidate
   the exact center identity. Use current type rules and unreserved funds.
   Native refusal can consume RNG and may occur after native payment. This
   mutates shared gameplay and requires multiplayer agreement. */
typedef uint32_t (__stdcall *RONModBaseProduceAiCityBuildingV1Fn)(
    const RONModBaseGarrisonObjectV1* center, int32_t city_slot, int32_t building_type);

#define RONMODBASE_READ_PLAYER_ECONOMY_SNAPSHOT_V1_EXPORT "RoNModBaseReadPlayerEconomySnapshotV1"
typedef struct RONModBasePlayerEconomyV1 {
    int32_t owner;
    int32_t city_slot_limit; /* Exclusive native high-water bound, including holes. */
    uint32_t has_stored_rates;
    int32_t income_fixed16[6];
    int32_t resource_cap_fixed16[6];
} RONModBasePlayerEconomyV1;

typedef struct RONModBaseCityEconomyV1 {
    int32_t city_slot;
    uint32_t flags;
    uint32_t idle_citizens;
    uint32_t cached_resources[6];
} RONModBaseCityEconomyV1;

/* During a live simulation callback, copy one active regular player's stored
   economy and active owned cities, retaining native sparse city slots.
   Resource order is food, timber, wealth, knowledge, metal, oil. Signed rates
   are raw fixed-sixteenths, before difficulty/start-resource cap modifiers.
   Missing encrypted data sets has_stored_rates=0 and zeroes both arrays.
   Uses simulation-units result codes. Header and count are required, cleared
   on failure. NULL cities queries count. A short buffer reports header/count
   and leaves the city buffer untouched. Read-only and allocation-free. */
typedef uint32_t (__stdcall *RONModBaseReadPlayerEconomySnapshotV1Fn)(
    int32_t owner, RONModBasePlayerEconomyV1* economy,
    RONModBaseCityEconomyV1* cities, uint32_t capacity, uint32_t* count);

#define RONMODBASE_READ_BUILDING_WORKFORCE_V1_EXPORT "RoNModBaseReadBuildingWorkforceV1"
typedef struct RONModBaseBuildingWorkforceV1 {
    int32_t capacity; /* Native signed gather_max, clamped to zero. */
    int32_t workers; /* Native num_gatherers(0,0), including eligible contained workers. */
} RONModBaseBuildingWorkforceV1;
/* During a live simulation callback. Read an exact building identity without changing
   worker order cursors. Uses ReadGarrisonResult. Invalid chains are refused before
   native counting. Output is cleared on failure. */
typedef uint32_t (__stdcall *RONModBaseReadBuildingWorkforceV1Fn)(
    const RONModBaseGarrisonObjectV1* building, RONModBaseBuildingWorkforceV1* workforce);

#define RONMODBASE_READ_BUILDING_WORKFORCE_V2_EXPORT "RoNModBaseReadBuildingWorkforceV2"
typedef struct RONModBaseBuildingWorkforceV2 {
    RONModBaseBuildingWorkforceV1 workforce;
    int32_t city_slot; /* Native signed association, possibly -1 or inactive. */
} RONModBaseBuildingWorkforceV2;

/* Copies V1 counters plus the building's native city slot. Also accepts
   active buildings outside the world bounds. The native counter uses no
   building coordinates. The association is not a guarantee of an active city. Clears all output
   on failure. V1 and its output layout remain unchanged. */
typedef uint32_t (__stdcall *RONModBaseReadBuildingWorkforceV2Fn)(
    const RONModBaseGarrisonObjectV1* building, RONModBaseBuildingWorkforceV2* workforce);

typedef RONModBaseCityBuildingV1 RONModBaseSimulationBuildingV1;

/* During a live simulation frame, read one regular owner's active mapped
   buildings in native slot order. Use type_index -1 for all building types.
   Buildings can be outside cities. Uses the simulation-units result codes
   and count/buffer convention. The native building hit-point getter supplies hits. */
typedef uint32_t (__stdcall *RONModBaseReadSimulationBuildingsV1Fn)(
    int32_t owner, int32_t type_index, RONModBaseSimulationBuildingV1* buildings, uint32_t capacity, uint32_t* count);

#define RONMODBASE_READ_SIMULATION_BUILDINGS_V2_EXPORT "RoNModBaseReadSimulationBuildingsV2"
enum RONModBaseSimulationBuildingsFlags {
    RONMODBASE_SIMULATION_BUILDINGS_INCLUDE_OFF_MAP = 1
};
/* V1 row layout, count/buffer and frame contract. Flags=0 retains V1's
   mapped-only selection. INCLUDE_OFF_MAP also admits active buildings whose
   coordinates lie outside the current world. Unknown flags are invalid. */
typedef uint32_t (__stdcall *RONModBaseReadSimulationBuildingsV2Fn)(
    int32_t owner, int32_t type_index, uint32_t flags,
    RONModBaseSimulationBuildingV1* buildings, uint32_t capacity, uint32_t* count);

typedef struct RONModBaseSimulationCityCenterV1 {
    RONModBaseGarrisonObjectV1 identity;
    int32_t city_slot;
    uint32_t flags; /* Native unsigned CityData flags. */
    int32_t world_x;
    int32_t world_y;
} RONModBaseSimulationCityCenterV1;

/* During a live simulation frame, read active city center buildings in owner
   and city slot order. Coordinates refer to the current center object.
   Uses the simulation-units result codes and count/buffer convention. */
typedef uint32_t (__stdcall *RONModBaseReadSimulationCityCentersV1Fn)(
    RONModBaseSimulationCityCenterV1* cities, uint32_t capacity, uint32_t* count);

enum RONModBaseReadCityBuildingsResult {
    RONMODBASE_READ_CITY_BUILDINGS_OK = 0,
    RONMODBASE_READ_CITY_BUILDINGS_BUFFER_TOO_SMALL = 1,
    RONMODBASE_READ_CITY_BUILDINGS_UNAVAILABLE = 2,
    RONMODBASE_READ_CITY_BUILDINGS_INVALID_ARGUMENT = 3,
    RONMODBASE_READ_CITY_BUILDINGS_CITY_MISSING = 4,
    RONMODBASE_READ_CITY_BUILDINGS_INVALID_CHAIN = 5
};

/* During a live simulation frame, read the current city by owner and city
   slot. Results follow the native building chain, with the center first.
   Pass NULL buildings to query length. Header and count are required and
   cleared on failure, except that a short buffer reports both and leaves
   the building buffer untouched. Inactive records have zero hits. */
typedef uint32_t (__stdcall *RONModBaseReadCityBuildingsV1Fn)(
    int32_t owner, int32_t city_slot, RONModBaseCityBuildingsHeaderV1* city,
    RONModBaseCityBuildingV1* buildings, uint32_t capacity, uint32_t* count);

/* During a live simulation frame, follow the physical garrison list back to
   its first mapped building. Passengers may have different owners. Does not
   consult orders or treat a stand-alone transport as a building. Uses
   RONModBaseReadGarrisonResult. CONTAINER_MISSING means no current physical
   holder. Clears the output on failure. */
typedef uint32_t (__stdcall *RONModBaseReadUnitGarrisonBuildingV1Fn)(
    const RONModBaseGarrisonObjectV1* unit, RONModBaseUnitGarrisonBuildingV1* building);

/* Request the shared, simulation-checked object lifetime tracker during
   prepare. Older saves without a lifetime block still load. Strong identities
   remain unavailable in such worlds. This service is multiplayer-required. */
typedef uint32_t (__stdcall *RONModBaseRequestObjectLifetimesV1Fn)(RONModBaseHookConflictV1* conflict);

/* Within a simulation callback, verify the current owner, slot, UID and exact
   building type. Returns the current lifetime generation, or zero when absent,
   stale or unavailable. A saved generation is bound to the current world. */
typedef uint64_t (__stdcall *RONModBaseReadBuildingGenerationV1Fn)(
    const RONModBaseGarrisonObjectV1* building, int32_t type_index);

typedef struct RONModBaseWorldPointV1 {
    int32_t x;
    int32_t y;
} RONModBaseWorldPointV1;

/* Read the world point of an exact active building during live simulation.
   Coordinates use 768 units per world cell. Clears the output on failure.
   Uses RONModBaseReadGarrisonResult. */
typedef uint32_t (__stdcall *RONModBaseReadBuildingLocationV1Fn)(
    const RONModBaseGarrisonObjectV1* building, RONModBaseWorldPointV1* point);

/* During live simulation with the lifetime tracker, verify the exact native
   resident unit and current type, then return its lifetime generation. A local
   input, HUD or order-turn callback can use this reader for its own units.
   Use -1 for any valid unit type. Zero means unavailable or missing. */
typedef uint64_t (__stdcall *RONModBaseReadResidentUnitGenerationV1Fn)(
    const RONModBaseGarrisonObjectV1* unit, int32_t type_index);

enum RONModBaseReadRetiredUnitResult {
    RONMODBASE_READ_RETIRED_UNIT_CONFIRMED = 0,
    RONMODBASE_READ_RETIRED_UNIT_UNAVAILABLE = 1,
    RONMODBASE_READ_RETIRED_UNIT_INVALID_ARGUMENT = 2,
    RONMODBASE_READ_RETIRED_UNIT_UNCONFIRMED = 3
};

typedef struct RONModBaseRetiredUnitV1 {
    RONModBaseWorldPointV1 point;
    uint32_t remaining_frames;
} RONModBaseRetiredUnitV1;

/* During live simulation with the lifetime tracker, check the exact unit's
   inactive native record while the retirement timer is positive. Absence and
   slot reuse alone cannot confirm retirement. The result gives no cause of
   retirement. Type -1 accepts any unit. Clears the output on failure. */
typedef uint32_t (__stdcall *RONModBaseReadRetiredUnitV1Fn)(const RONModBaseGarrisonObjectV1* unit,
    uint64_t generation, int32_t type_index, RONModBaseRetiredUnitV1* retirement);

/* In a simulation callback, maps the native game/package seat to its active
   player object owner in the current world. Returns -1 for an invalid,
   inactive or unavailable seat. Does not read the local console identity. */
typedef int32_t (__stdcall *RONModBaseReadSimulationPlayerOwnerV1Fn)(int32_t seat);

enum RONModBaseCheckBuildingGarrisonResult {
    RONMODBASE_CHECK_GARRISON_OK = 0,
    RONMODBASE_CHECK_GARRISON_UNAVAILABLE = 1,
    RONMODBASE_CHECK_GARRISON_INVALID_ARGUMENT = 2,
    RONMODBASE_CHECK_GARRISON_UNIT_MISSING = 3,
    RONMODBASE_CHECK_GARRISON_BUILDING_MISSING = 4,
    RONMODBASE_CHECK_GARRISON_OWNERSHIP = 5,
    RONMODBASE_CHECK_GARRISON_BUILDING_STATE = 6,
    RONMODBASE_CHECK_GARRISON_UNIT_STATE = 7,
    RONMODBASE_CHECK_GARRISON_UNIT_TYPE = 8,
    RONMODBASE_CHECK_GARRISON_NO_ROOM = 9,
    RONMODBASE_CHECK_GARRISON_ALREADY_INSIDE = 10
};

/* In a simulation-frame callback, preflight one unit of a regular player
   (0..7) for a specific building. Returns the candidate's native cost for a
   successful preflight or a no-room result. This checks immediate entry
   eligibility; caller-owned orders, reservations and future availability are
   outside its scope. It neither mutates the unit nor reserves space. */
typedef uint32_t (__stdcall *RONModBaseCheckBuildingGarrisonV1Fn)(const RONModBaseGarrisonObjectV1* unit,
    const RONModBaseGarrisonObjectV1* building, uint32_t* incoming_cost);

/* During a simulation-frame callback, read the transferable ground squad led
   by the identified captain in a same-owner building's direct garrison. The
   identities are in squad order (captain first). A null buffer reports the
   count. Insufficient capacity leaves the output untouched. Invalid squad
   links, a stale captain, or a member outside the source or currently entering
   or leaving it return SQUAD_UNAVAILABLE with zero count. This is a snapshot.
   Recheck exact identities before using reservations in a later frame. */
typedef uint32_t (__stdcall *RONModBaseReadGroundGarrisonSquadV1Fn)(
    const RONModBaseGarrisonObjectV1* captain, const RONModBaseGarrisonObjectV1* source,
    RONModBaseGarrisonObjectV1* members, uint32_t capacity, uint32_t* count);

enum RONModBaseMoveGroundGarrisonResult {
    RONMODBASE_MOVE_GARRISON_MOVED = 0,
    RONMODBASE_MOVE_GARRISON_UNAVAILABLE = 1,
    RONMODBASE_MOVE_GARRISON_INVALID_ARGUMENT = 2,
    RONMODBASE_MOVE_GARRISON_BUILDING_MISSING = 3,
    RONMODBASE_MOVE_GARRISON_SQUAD_MISSING = 4,
    RONMODBASE_MOVE_GARRISON_UNIT_STATE = 5,
    RONMODBASE_MOVE_GARRISON_DESTINATION_REFUSED = 6,
    RONMODBASE_MOVE_GARRISON_NO_ROOM = 7
};

/* In a simulation-frame callback, move the identified ground captain and its
   complete squad between two owned, same-type buildings. Every member must be
   directly present in the identified source. A refusal leaves both lists
   intact. The destination uses native admission and weighted capacity. The
   count reports how many object records moved, including subordinate units.
   Orders, squad links and terrain state are preserved. Callers must supply the
   same admitted intent on all peers and declare a multiplayer-required feature. */
typedef uint32_t (__stdcall *RONModBaseMoveGroundGarrisonSquadV1Fn)(
    const RONModBaseGarrisonObjectV1* captain, const RONModBaseGarrisonObjectV1* source,
    const RONModBaseGarrisonObjectV1* destination, uint32_t* moved_count);

enum RONModBaseUnloadGroundGarrisonResult {
    RONMODBASE_UNLOAD_GARRISON_OK = 0,
    RONMODBASE_UNLOAD_GARRISON_PLACED = RONMODBASE_UNLOAD_GARRISON_OK,
    RONMODBASE_UNLOAD_GARRISON_UNAVAILABLE = 1,
    RONMODBASE_UNLOAD_GARRISON_INVALID_ARGUMENT = 2,
    RONMODBASE_UNLOAD_GARRISON_SOURCE_MISSING = 3,
    RONMODBASE_UNLOAD_GARRISON_SQUAD_MISSING = 4,
    RONMODBASE_UNLOAD_GARRISON_DESTINATION_REFUSED = 5,
    RONMODBASE_UNLOAD_GARRISON_EXIT_REFUSED = 6,
    RONMODBASE_UNLOAD_GARRISON_PARTIAL = 7
};

typedef struct RONModBaseGroundGarrisonUnloadV1 {
    uint32_t exited;
    uint32_t placed;
} RONModBaseGroundGarrisonUnloadV1;

/* During live simulation, exit a verified ground squad through the native
   source building and place it at native-validated terrain near the wanted
   world point. With an owned anchor, x/y are offsets from its center.
   Destination preflight leaves the garrison intact. A partial native exit
   leaves any exited members at the source. Placement after a complete exit
   can also be partial. The report always counts actual exits and placements.
   PARTIAL must never be treated as an unchanged garrison or retried blindly.
   The caller supplies the same admitted intent on all peers and declares a
   multiplayer-required feature. */
typedef uint32_t (__stdcall *RONModBaseUnloadGroundGarrisonSquadV1Fn)(
    const RONModBaseGarrisonObjectV1* captain, const RONModBaseGarrisonObjectV1* source,
    const RONModBaseGarrisonObjectV1* anchor, int32_t x, int32_t y, RONModBaseGroundGarrisonUnloadV1* report);

/* Run the native exit at the verified owned source. Retains the game's normal
   exit placement and resulting orders. Returns RONMODBASE_UNLOAD_GARRISON_OK
   only if all verified members exited. A PARTIAL result still reports the
   actual number that left. The same simulation and peer requirements apply. */
typedef uint32_t (__stdcall *RONModBaseExitGroundGarrisonSquadV1Fn)(
    const RONModBaseGarrisonObjectV1* captain, const RONModBaseGarrisonObjectV1* source, uint32_t* exited);

/* Run the native unit removal for a complete verified ground squad still
   directly present in its owned source building. Removes members in reverse
   squad order and reports confirmed removals. Uses the ground unload result
   codes, including PARTIAL after actual changes. Simulation frame only. */
typedef uint32_t (__stdcall *RONModBaseRemoveGroundGarrisonSquadV1Fn)(
    const RONModBaseGarrisonObjectV1* captain, const RONModBaseGarrisonObjectV1* source, uint32_t* removed);

/* Apply native nonlethal damage to an exact active ground captain on the map
   when it is above the given health ceiling (1..100 percent). Uses the
   ground unload result codes. The call only reduces health. Simulation frame
   only. The caller must commit the same admitted intent on all peers. */
typedef uint32_t (__stdcall *RONModBaseLimitGroundUnitHealthV1Fn)(
    const RONModBaseGarrisonObjectV1* captain, uint32_t max_percent);

enum RONModBaseReadAircraftFuelResult {
    RONMODBASE_READ_AIRCRAFT_FUEL_OK = 0,
    RONMODBASE_READ_AIRCRAFT_FUEL_UNAVAILABLE = 1,
    RONMODBASE_READ_AIRCRAFT_FUEL_INVALID_ARGUMENT = 2,
    RONMODBASE_READ_AIRCRAFT_FUEL_AIRCRAFT_MISSING = 3,
    RONMODBASE_READ_AIRCRAFT_FUEL_UNSUPPORTED_TYPE = 4
};

typedef struct RONModBaseAircraftFuelV1 {
    int32_t capacity;                /* Effective native mana, including the owner's bonuses. */
    int32_t consumed;
    int32_t remaining;
    int32_t air_recharge_per_frame;   /* Effective rules value for the native contained-aircraft path. */
} RONModBaseAircraftFuelV1;

/* During a live simulation frame, read fuel for an exact aircraft identity.
   Both airborne aircraft and verified contained aircraft can be read.
   Clears the output on failure. Does not advance or replace orders. */
typedef uint32_t (__stdcall *RONModBaseReadAircraftFuelV1Fn)(
    const RONModBaseGarrisonObjectV1* aircraft, RONModBaseAircraftFuelV1* fuel);

typedef struct RONModBaseAircraftFlightV1 {
    RONModBaseAircraftFuelV1 fuel;
    int32_t speed; /* Native coordinate units per simulation frame, without the group cap. */
} RONModBaseAircraftFlightV1;

/* During a live simulation frame, extend the fuel read with current airspeed.
   Uses RONModBaseReadAircraftFuelResult. Clears the output on failure.
   The native order lookup uses a private cursor and does not advance orders. */
typedef uint32_t (__stdcall *RONModBaseReadAircraftFlightV1Fn)(
    const RONModBaseGarrisonObjectV1* aircraft, RONModBaseAircraftFlightV1* flight);

enum RONModBaseAircraftPatrolResult {
    RONMODBASE_AIRCRAFT_PATROL_ORDERED = 0,
    RONMODBASE_AIRCRAFT_PATROL_UNAVAILABLE = 1,
    RONMODBASE_AIRCRAFT_PATROL_INVALID_ARGUMENT = 2,
    RONMODBASE_AIRCRAFT_PATROL_SOURCE_MISSING = 3,
    RONMODBASE_AIRCRAFT_PATROL_AIRCRAFT_MISSING = 4,
    RONMODBASE_AIRCRAFT_PATROL_NOT_PARKED = 5,
    RONMODBASE_AIRCRAFT_PATROL_UNSUPPORTED_TYPE = 6,
    RONMODBASE_AIRCRAFT_PATROL_TARGET_MISSING = 7,
    RONMODBASE_AIRCRAFT_PATROL_BUSY = 8
};

/* In a simulation-frame callback, give one fixed-wing aircraft parked in
   its owner's identified building a native single-point patrol. Coordinates
   use 768 units per world cell. This replaces the aircraft's orders. ORDERED
   means the native issuer ran; the simulation handles takeoff and fuel.
   This is a synchronized-state operation, not a way to send a local UI order.
   The caller supplies the same admitted intent on each peer and declares a
   required feature. Object identities must be validated for that intent. */
typedef uint32_t (__stdcall *RONModBaseStartBasedAircraftPatrolV1Fn)(
    const RONModBaseGarrisonObjectV1* aircraft, const RONModBaseGarrisonObjectV1* source,
    int32_t coord_x, int32_t coord_y);

enum RONModBaseAircraftPatrolAnchor {
    RONMODBASE_AIRCRAFT_PATROL_ANCHOR_SOURCE = 0,
    RONMODBASE_AIRCRAFT_PATROL_ANCHOR_WORLD_POINT = 1
};

/* The source anchor is identical to V1. A world-point patrol stores no home
   slot. The source still identifies the owned building from which the plane
   must launch. This mode also accepts off-terrain aircraft whose physical
   membership is verified. Native launch and fuel fallback still apply. */
typedef uint32_t (__stdcall *RONModBaseStartBasedAircraftPatrolV2Fn)(
    const RONModBaseGarrisonObjectV1* aircraft, const RONModBaseGarrisonObjectV1* source,
    int32_t coord_x, int32_t coord_y, uint32_t anchor);

/* During a simulation-frame callback, give an identified parked fixed-wing
   aircraft a native attack from its verified own launch building. Records the
   current target and source slots. Uses RONModBaseAircraftPatrolResult.
   Vanilla controls takeoff, target eligibility, fuel and landing. All peers
   must supply the same intent for a multiplayer-required feature. */
typedef uint32_t (__stdcall *RONModBaseStartBasedAircraftAttackV1Fn)(
    const RONModBaseGarrisonObjectV1* aircraft, const RONModBaseGarrisonObjectV1* source,
    const RONModBaseGarrisonObjectV1* target);

/* The V2 source and point validation with a guard against every existing
   native order. Supports both anchors for verified physically parked units.
   Use only in a live simulation frame for an agreed gameplay feature. */
typedef uint32_t (__stdcall *RONModBaseStartIdleBasedAircraftPatrolV1Fn)(
    const RONModBaseGarrisonObjectV1* aircraft, const RONModBaseGarrisonObjectV1* source,
    int32_t coord_x, int32_t coord_y, uint32_t anchor);

enum RONModBaseAirborneAircraftOrderKind {
    RONMODBASE_AIRBORNE_AIRCRAFT_PATROL = 1,
    RONMODBASE_AIRBORNE_AIRCRAFT_ATTACK = 2,
    RONMODBASE_AIRBORNE_AIRCRAFT_RETURN = 3
};

enum RONModBaseAirborneAircraftOrderResult {
    RONMODBASE_AIRBORNE_AIRCRAFT_ORDERED = 0,
    RONMODBASE_AIRBORNE_AIRCRAFT_UNAVAILABLE = 1,
    RONMODBASE_AIRBORNE_AIRCRAFT_INVALID_ARGUMENT = 2,
    RONMODBASE_AIRBORNE_AIRCRAFT_MISSING = 3,
    RONMODBASE_AIRBORNE_AIRCRAFT_NOT_AIRBORNE = 4,
    RONMODBASE_AIRBORNE_AIRCRAFT_UNSUPPORTED_TYPE = 5,
    RONMODBASE_AIRBORNE_AIRCRAFT_TARGET_MISSING = 6,
    RONMODBASE_AIRBORNE_AIRCRAFT_HOME_MISSING = 7,
    RONMODBASE_AIRBORNE_AIRCRAFT_BUSY = 8
};

typedef struct RONModBaseAirborneAircraftOrderV1 {
    uint32_t size;
    uint32_t kind;
    int32_t coord_x;
    int32_t coord_y;
    const RONModBaseGarrisonObjectV1* target;
    const RONModBaseGarrisonObjectV1* home;
} RONModBaseAirborneAircraftOrderV1;

/* During a simulation-frame callback, replace one airborne fixed-wing
   aircraft's orders. Patrol uses only world coordinates. Attack requires an
   exact target and permits an optional owned home building. Return requires
   an owned home building and no target. The native simulation resolves
   target eligibility, movement, fuel, landing and any fallback base. ORDERED means
   the issuer ran. All peers must supply the same intent for a required feature. */
typedef uint32_t (__stdcall *RONModBaseReplaceAirborneAircraftOrderV1Fn)(
    const RONModBaseGarrisonObjectV1* aircraft, const RONModBaseAirborneAircraftOrderV1* order);

/* Check the airborne aircraft's sole source-anchored native patrol against
   the exact owned building and expected world point. A null replacement only
   checks the order. A patrol replacement uses a new map point and keeps the
   original anchor; a return replacement requires that same home. Unrelated or
   queued orders return BUSY and are preserved. Run in same admitted simulation
   frame on all peers for a multiplayer-required feature. */
typedef uint32_t (__stdcall *RONModBaseReplaceMatchingAircraftPatrolV1Fn)(
    const RONModBaseGarrisonObjectV1* aircraft, const RONModBaseGarrisonObjectV1* source,
    int32_t expected_x, int32_t expected_y, const RONModBaseAirborneAircraftOrderV1* replacement);

/* Redirect a verified airborne aircraft's sole native transfer to a single
   world-point patrol anchored at the original owned source. The expected
   transfer destination must still be the same active owned building. Other
   order kinds and queued commands are preserved. Simulation frame only. */
typedef uint32_t (__stdcall *RONModBaseRedirectAircraftTransferV1Fn)(
    const RONModBaseGarrisonObjectV1* aircraft, const RONModBaseGarrisonObjectV1* source,
    const RONModBaseGarrisonObjectV1* transfer_destination, int32_t x, int32_t y);

/* Reissue a verified airborne aircraft's exact sole transfer to the same
   destination. Preserves unrelated orders and refuses fuel exhaustion.
   Simulation frame only. Uses RONModBaseAirborneAircraftOrderResult. */
typedef uint32_t (__stdcall *RONModBaseResumeAircraftTransferV1Fn)(
    const RONModBaseGarrisonObjectV1* aircraft, const RONModBaseGarrisonObjectV1* source,
    const RONModBaseGarrisonObjectV1* transfer_destination);

/* The same return path as ReplaceAirborneAircraftOrderV1, but only if
   the airborne unit's native order list is empty. BUSY preserves all orders. */
typedef uint32_t (__stdcall *RONModBaseReturnIdleAircraftV1Fn)(
    const RONModBaseGarrisonObjectV1* aircraft, const RONModBaseGarrisonObjectV1* home);

enum RONModBaseBuildingGatherRouteResult {
    RONMODBASE_BUILDING_GATHER_ROUTE_CLEARED = 0,
    RONMODBASE_BUILDING_GATHER_ROUTE_EMPTY = 1,
    RONMODBASE_BUILDING_GATHER_ROUTE_UNAVAILABLE = 2,
    RONMODBASE_BUILDING_GATHER_ROUTE_INVALID_ARGUMENT = 3,
    RONMODBASE_BUILDING_GATHER_ROUTE_MISSING = 4
};

/* During an admitted simulation callback, clear the currently stored gather
   points of the exact active building. Aircraft and their orders are untouched.
   This mutates shared gameplay and requires multiplayer agreement. */
typedef uint32_t (__stdcall *RONModBaseClearBuildingGatherRouteV1Fn)(
    const RONModBaseGarrisonObjectV1* building);

/* As V1, with recovery of fixed-wing aircraft whose sole order matches
   the current route. Return an airborne match to this building and cancel a
   parked match in the building. Preserve every supplied exact identity.
   Mixed routes and orders without a provable match are left in flight. */
typedef uint32_t (__stdcall *RONModBaseClearBuildingGatherRouteV2Fn)(
    const RONModBaseGarrisonObjectV1* building, const RONModBaseGarrisonObjectV1* reserved, uint32_t reserved_count);

enum RONModBaseParkedAircraftCancelResult {
    RONMODBASE_PARKED_AIRCRAFT_ORDER_REMOVED = 0,
    RONMODBASE_PARKED_AIRCRAFT_ORDER_NOT_MATCHED = 1,
    RONMODBASE_PARKED_AIRCRAFT_ORDER_UNAVAILABLE = 2,
    RONMODBASE_PARKED_AIRCRAFT_ORDER_INVALID_ARGUMENT = 3,
    RONMODBASE_PARKED_AIRCRAFT_ORDER_AIRCRAFT_MISSING = 4,
    RONMODBASE_PARKED_AIRCRAFT_ORDER_NOT_PARKED = 5,
    RONMODBASE_PARKED_AIRCRAFT_ORDER_AMBIGUOUS = 6
};

/* During a live simulation frame, cancel the one matching flight order of a
   verified contained aircraft. Reuse the previously issued order descriptor.
   Match the native world point or exact target identity and home fields.
   No other order is removed. Identical queued entries are ambiguous and left
   intact. Supply the same intent on all peers as a multiplayer-required feature. */
typedef uint32_t (__stdcall *RONModBaseCancelParkedAircraftOrderV1Fn)(
    const RONModBaseGarrisonObjectV1* aircraft, const RONModBaseAirborneAircraftOrderV1* expected);

enum RONModBaseAircraftTransferResult {
    RONMODBASE_AIRCRAFT_TRANSFER_ORDERED = RONMODBASE_AIRCRAFT_PATROL_ORDERED,
    RONMODBASE_AIRCRAFT_TRANSFER_UNAVAILABLE = RONMODBASE_AIRCRAFT_PATROL_UNAVAILABLE,
    RONMODBASE_AIRCRAFT_TRANSFER_INVALID_ARGUMENT = RONMODBASE_AIRCRAFT_PATROL_INVALID_ARGUMENT,
    RONMODBASE_AIRCRAFT_TRANSFER_SOURCE_MISSING = RONMODBASE_AIRCRAFT_PATROL_SOURCE_MISSING,
    RONMODBASE_AIRCRAFT_TRANSFER_AIRCRAFT_MISSING = RONMODBASE_AIRCRAFT_PATROL_AIRCRAFT_MISSING,
    RONMODBASE_AIRCRAFT_TRANSFER_NOT_PARKED = RONMODBASE_AIRCRAFT_PATROL_NOT_PARKED,
    RONMODBASE_AIRCRAFT_TRANSFER_UNSUPPORTED_TYPE = RONMODBASE_AIRCRAFT_PATROL_UNSUPPORTED_TYPE,
    RONMODBASE_AIRCRAFT_TRANSFER_DESTINATION_MISSING = 7,
    RONMODBASE_AIRCRAFT_TRANSFER_DESTINATION_REFUSED = 8,
    RONMODBASE_AIRCRAFT_TRANSFER_BUSY = 9
};

/* In a simulation-frame callback, give one parked fixed-wing aircraft a new
   native transfer order between two of its owner's buildings. The host checks
   native eligibility and room before issuing. ORDERED means the issuer ran.
   The native order stores destination owner and slot. The caller must track
   its expected UID independently if subsequent behavior depends on arrival.
   Supply the same admitted intent on all peers and declare a required feature. */
typedef uint32_t (__stdcall *RONModBaseStartBasedAircraftTransferV1Fn)(
    const RONModBaseGarrisonObjectV1* aircraft, const RONModBaseGarrisonObjectV1* source,
    const RONModBaseGarrisonObjectV1* destination);

/* Same transfer for a verified physically parked aircraft with an empty
   native order list. BUSY preserves all pending and active orders. */
typedef RONModBaseStartBasedAircraftTransferV1Fn RONModBaseStartIdleBasedAircraftTransferV1Fn;

#endif
