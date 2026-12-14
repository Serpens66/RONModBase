#ifndef RONMODBASE_SIMULATION_H
#define RONMODBASE_SIMULATION_H

#include <RoNFixes/hook_groups.h>
#include <RoNFixes/buildings.h>
#include <RoNFixes/economy.h>

#define RONMODBASE_SUBSCRIBE_SIMULATION_FRAME_V1_EXPORT "RoNModBaseSubscribeSimulationFrameV1"
#define RONMODBASE_READ_TERRITORY_SNAPSHOT_V1_EXPORT "RoNModBaseReadTerritorySnapshotV1"
#define RONMODBASE_READ_SIMULATION_UNITS_V1_EXPORT "RoNModBaseReadSimulationUnitsV1"
#define RONMODBASE_READ_GARRISON_V1_EXPORT "RoNModBaseReadGarrisonV1"
#define RONMODBASE_REQUEST_OBJECT_LIFETIMES_V1_EXPORT "RoNModBaseRequestObjectLifetimesV1"
#define RONMODBASE_READ_SIMULATION_PLAYER_OWNER_V1_EXPORT "RoNModBaseReadSimulationPlayerOwnerV1"
#define RONMODBASE_READ_BUILDING_GENERATION_V1_EXPORT "RoNModBaseReadBuildingGenerationV1"
#define RONMODBASE_READ_BUILDING_GARRISON_ROOM_V1_EXPORT "RoNModBaseReadBuildingGarrisonRoomV1"
#define RONMODBASE_CHECK_BUILDING_GARRISON_V1_EXPORT "RoNModBaseCheckBuildingGarrisonV1"
#define RONMODBASE_START_BASED_AIRCRAFT_PATROL_V1_EXPORT "RoNModBaseStartBasedAircraftPatrolV1"
#define RONMODBASE_START_BASED_AIRCRAFT_TRANSFER_V1_EXPORT "RoNModBaseStartBasedAircraftTransferV1"
#define RONMODBASE_READ_GROUND_GARRISON_SQUAD_V1_EXPORT "RoNModBaseReadGroundGarrisonSquadV1"
#define RONMODBASE_MOVE_GROUND_GARRISON_SQUAD_V1_EXPORT "RoNModBaseMoveGroundGarrisonSquadV1"
#define RONMODBASE_QUEUE_SIMULATION_MESSAGE_V1_EXPORT "RoNModBaseQueueSimulationMessageV1"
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

typedef struct RONModBaseGarrisonOccupantV1 {
    int32_t owner;
    int32_t object_slot;
    uint32_t object_uid;
    int32_t type_index;
    int32_t domain; /* Native domain, including 0 land, 1 sea and 2 air. */
} RONModBaseGarrisonOccupantV1;

enum RONModBaseReadGarrisonResult {
    RONMODBASE_READ_GARRISON_OK = 0,
    RONMODBASE_READ_GARRISON_BUFFER_TOO_SMALL = 1,
    RONMODBASE_READ_GARRISON_UNAVAILABLE = 2,
    RONMODBASE_READ_GARRISON_INVALID_ARGUMENT = 3,
    RONMODBASE_READ_GARRISON_CONTAINER_MISSING = 4,
    RONMODBASE_READ_GARRISON_INVALID_CHAIN = 5,
    RONMODBASE_READ_GARRISON_NOT_BUILDING = 6,
    RONMODBASE_READ_GARRISON_SQUAD_UNAVAILABLE = 7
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

/* Request the shared, simulation-checked object lifetime tracker during
   prepare. Older saves without a lifetime block still load. Strong identities
   remain unavailable in such worlds. This service is multiplayer-required. */
typedef uint32_t (__stdcall *RONModBaseRequestObjectLifetimesV1Fn)(RONModBaseHookConflictV1* conflict);

/* Within a simulation callback, verify the current owner, slot, UID and exact
   building type. Returns the current lifetime generation, or zero when absent,
   stale or unavailable. A saved generation is bound to the current world. */
typedef uint64_t (__stdcall *RONModBaseReadBuildingGenerationV1Fn)(
    const RONModBaseGarrisonObjectV1* building, int32_t type_index);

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

enum RONModBaseAircraftPatrolResult {
    RONMODBASE_AIRCRAFT_PATROL_ORDERED = 0,
    RONMODBASE_AIRCRAFT_PATROL_UNAVAILABLE = 1,
    RONMODBASE_AIRCRAFT_PATROL_INVALID_ARGUMENT = 2,
    RONMODBASE_AIRCRAFT_PATROL_SOURCE_MISSING = 3,
    RONMODBASE_AIRCRAFT_PATROL_AIRCRAFT_MISSING = 4,
    RONMODBASE_AIRCRAFT_PATROL_NOT_PARKED = 5,
    RONMODBASE_AIRCRAFT_PATROL_UNSUPPORTED_TYPE = 6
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

enum RONModBaseAircraftTransferResult {
    RONMODBASE_AIRCRAFT_TRANSFER_ORDERED = RONMODBASE_AIRCRAFT_PATROL_ORDERED,
    RONMODBASE_AIRCRAFT_TRANSFER_UNAVAILABLE = RONMODBASE_AIRCRAFT_PATROL_UNAVAILABLE,
    RONMODBASE_AIRCRAFT_TRANSFER_INVALID_ARGUMENT = RONMODBASE_AIRCRAFT_PATROL_INVALID_ARGUMENT,
    RONMODBASE_AIRCRAFT_TRANSFER_SOURCE_MISSING = RONMODBASE_AIRCRAFT_PATROL_SOURCE_MISSING,
    RONMODBASE_AIRCRAFT_TRANSFER_AIRCRAFT_MISSING = RONMODBASE_AIRCRAFT_PATROL_AIRCRAFT_MISSING,
    RONMODBASE_AIRCRAFT_TRANSFER_NOT_PARKED = RONMODBASE_AIRCRAFT_PATROL_NOT_PARKED,
    RONMODBASE_AIRCRAFT_TRANSFER_UNSUPPORTED_TYPE = RONMODBASE_AIRCRAFT_PATROL_UNSUPPORTED_TYPE,
    RONMODBASE_AIRCRAFT_TRANSFER_DESTINATION_MISSING = 7,
    RONMODBASE_AIRCRAFT_TRANSFER_DESTINATION_REFUSED = 8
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

#endif
