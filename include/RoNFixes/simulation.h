#ifndef RONMODBASE_SIMULATION_H
#define RONMODBASE_SIMULATION_H

#include <RoNFixes/hook_groups.h>
#include <RoNFixes/buildings.h>
#include <RoNFixes/economy.h>

#define RONMODBASE_SUBSCRIBE_SIMULATION_FRAME_V1_EXPORT "RoNModBaseSubscribeSimulationFrameV1"
#define RONMODBASE_READ_TERRITORY_SNAPSHOT_V1_EXPORT "RoNModBaseReadTerritorySnapshotV1"
#define RONMODBASE_READ_SIMULATION_UNITS_V1_EXPORT "RoNModBaseReadSimulationUnitsV1"
#define RONMODBASE_QUEUE_SIMULATION_MESSAGE_V1_EXPORT "RoNModBaseQueueSimulationMessageV1"
#define RONMODBASE_SUBSCRIBE_SIMULATION_RULES_V1_EXPORT "RoNModBaseSubscribeSimulationRulesV1"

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

#endif
