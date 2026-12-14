#ifndef RONMODBASE_BUILDINGS_H
#define RONMODBASE_BUILDINGS_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_SUBSCRIBE_UNIT_TRAINING_V1_EXPORT "RoNModBaseSubscribeUnitTrainingV1"
#define RONMODBASE_SUBSCRIBE_BUILDING_COMPLETED_V1_EXPORT "RoNModBaseSubscribeBuildingCompletedV1"
#define RONMODBASE_SUBSCRIBE_CONSTRUCTION_CHECK_V1_EXPORT "RoNModBaseSubscribeConstructionCheckV1"
#define RONMODBASE_SUBSCRIBE_CONSTRUCTION_WORK_V1_EXPORT "RoNModBaseSubscribeConstructionWorkV1"
#define RONMODBASE_QUERY_BUILDING_CITY_V1_EXPORT "RoNModBaseQueryBuildingCityV1"
#define RONMODBASE_SUBSCRIBE_PLACEMENT_CHECK_V1_EXPORT "RoNModBaseSubscribePlacementCheckV1"
#define RONMODBASE_SUBSCRIBE_CONSTRUCTION_DIAGNOSTIC_V1_EXPORT "RoNModBaseSubscribeConstructionDiagnosticV1"

enum RONModBaseUnitTrainingOutcome {
    RONMODBASE_UNIT_TRAINING_CREATED = 1,
    RONMODBASE_UNIT_TRAINING_FAILED = 2,
    RONMODBASE_UNIT_TRAINING_EXIT_DISCARDED = 3
};

typedef struct RONModBaseUnitTrainingV1 {
    uint32_t size;
    uint32_t outcome;
    int32_t owner;
    int32_t building_slot;
    uint32_t building_uid;
    int32_t building_type;
    int32_t coord_x; /* Decoded source building coordinate. */
    int32_t coord_y;
    int32_t unit_type; /* Requested type index. */
    int32_t unit_slot; /* Created or discarded slot. -1 for other failures. */
    int32_t native_result; /* Return value of the original trainer. */
    uint32_t local_player; /* Owner matches the active console player. */
} RONModBaseUnitTrainingV1;

/* Synchronous observation after the original building training returns. A
   created unit can have exited or remain inside. EXIT_DISCARDED means the
   original trainer took its post-exit death branch. Other creation sources
   that do not use building training are outside this event. Entry values and
   the final outcome are copied. The event and message buffer are borrowed.
   Observers run in priority order, and the first valid message is shown
   for the local owner. Callbacks must not change simulation or train units. */
typedef void (__stdcall *RONModBaseOnUnitTrainingV1Fn)(const RONModBaseUnitTrainingV1* event,
    char* message, uint32_t capacity);

/* Subscribe once during prepare. Uses RONModBaseHookGroupResult. */
typedef uint32_t (__stdcall *RONModBaseSubscribeUnitTrainingV1Fn)(
    RONModBaseOnUnitTrainingV1Fn callback, RONModBaseHookConflictV1* conflict);

enum RONModBaseBuildingCompletionSource {
    RONMODBASE_BUILDING_COMPLETED_BY_WORK = 1,
    RONMODBASE_BUILDING_COMPLETED_BY_SCENARIO = 2,
    RONMODBASE_BUILDING_COMPLETED_BY_HURRY = 3
};

typedef struct RONModBaseBuildingCompletedV1 {
    uint32_t size;
    uint32_t source;
    int32_t owner;
    int32_t object_slot;
    uint32_t object_uid; /* The native unsigned 16-bit creation identifier. */
    int32_t type_index;
    int32_t coord_x; /* Decoded native Coord. */
    int32_t coord_y;
} RONModBaseBuildingCompletedV1;

/* A value snapshot of the active building or wall after the original activation
   returns. Fires for worker construction, scenario construction and console
   hurry. The same owner, slot and creation identifier must still be active.
   The event is borrowed during the synchronous engine callback. The owner
   identifies the building's player. The activation does not identify a worker.
   Callbacks are invoked in plugin priority order and stay live for the process.
   Subscribers that affect shared simulation must declare a required feature. */
typedef void (__stdcall *RONModBaseOnBuildingCompletedV1Fn)(const RONModBaseBuildingCompletedV1* event);

/* Subscribe once during prepare. Uses RONModBaseHookGroupResult. */
typedef uint32_t (__stdcall *RONModBaseSubscribeBuildingCompletedV1Fn)(RONModBaseOnBuildingCompletedV1Fn completed);

typedef struct RONModBaseConstructionCheckV1 {
    uint32_t size;
    int32_t owner;
    int32_t object_slot;
    int32_t type_index;
    int32_t coord_x;
    int32_t coord_y;
    int32_t native_reason;
    const char* retry_owner;
} RONModBaseConstructionCheckV1;

enum RONModBaseConstructionDecision {
    RONMODBASE_CONSTRUCTION_KEEP = 0,
    RONMODBASE_CONSTRUCTION_RETRY_GATHER = 1
};

typedef struct RONModBaseConstructionOutcomeV1 {
    uint32_t size;
    RONModBaseConstructionCheckV1 check;
    int32_t retry_reason; /* -1 when no retry was attempted. */
    int32_t effective_reason;
} RONModBaseConstructionOutcomeV1;

typedef uint32_t (__stdcall *RONModBaseOnConstructionCheckV1Fn)(const RONModBaseConstructionCheckV1* event);
typedef void (__stdcall *RONModBaseOnConstructionOutcomeV1Fn)(const RONModBaseConstructionOutcomeV1* event);

typedef struct RONModBaseConstructionSubscriberV1 {
    uint32_t size;
    RONModBaseOnConstructionCheckV1Fn choose;
    RONModBaseOnConstructionOutcomeV1Fn checked;
} RONModBaseConstructionSubscriberV1;

/* Checks an already placed site's first work attempt. The host calls choose
   for native gather reasons 9–13. A retry asks the native check to evaluate the
   same location with slot -1. Only a result of zero replaces the original code.
   The host tries at most once. Later subscribers see who requested the retry.
   The checked callback observes the final reason for every first-work check.
   Event pointers are borrowed for the synchronous callbacks. The host copies
   the descriptor. Subscribe once during prepare with at least one callback.
   Uses RONModBaseHookGroupResult. A choose callback is network-required. */
typedef uint32_t (__stdcall *RONModBaseSubscribeConstructionCheckV1Fn)(
    const RONModBaseConstructionSubscriberV1* subscription);

enum RONModBaseMountainSiteEvidence {
    RONMODBASE_MOUNTAIN_SITE_UNAVAILABLE = 0,
    RONMODBASE_MOUNTAIN_SITE_NO_RANGE = 1,
    RONMODBASE_MOUNTAIN_SITE_OTHER_REGION = 2,
    RONMODBASE_MOUNTAIN_SITE_SAME_REGION = 3
};

typedef struct RONModBaseMountainSiteV1 {
    uint32_t evidence;
    int32_t range_index; /* Native instance index, or -1. */
    int32_t distance; /* Native world units from the foundation centre, or -1. */
    uint32_t rock_blocks;
    uint32_t clear_rock_blocks;
    uint32_t territory_excluded;
    uint32_t list_excluded; /* Among accessible blocks, zero if the list is unavailable. */
    uint32_t matching_blocks; /* Zero if list_entries is -1. */
    int32_t list_entries; /* -1 when the foundation's current list is unavailable. */
    int32_t first_excluding_owner; /* -1 if no block was excluded by ownership. */
} RONModBaseMountainSiteV1;

typedef struct RONModBaseConstructionDiagnosticV1 {
    uint32_t size;
    RONModBaseConstructionOutcomeV1 outcome;
    uint32_t local_player;
    RONModBaseMountainSiteV1 mountain;
} RONModBaseConstructionDiagnosticV1;

/* Observe a native first-work rejection after all retry policies have run.
   The original reason and any retry result are included even when the site
   was kept. Accept and native special handling codes 0x27–0x2b do not emit.
   The optional mountain snapshot is for the local player's mine and describes
   the current mountain and list at the centre, not the engine's full gather
   decision. Callback data is borrowed. The first valid string written to the
   provided message buffer is shown locally. An observer cannot change the site
   decision. Subscribe once during prepare. Uses RONModBaseHookGroupResult. */
typedef void (__stdcall *RONModBaseOnConstructionDiagnosticV1Fn)(
    const RONModBaseConstructionDiagnosticV1* event, char* message, uint32_t capacity);
typedef uint32_t (__stdcall *RONModBaseSubscribeConstructionDiagnosticV1Fn)(
    RONModBaseOnConstructionDiagnosticV1Fn callback, RONModBaseHookConflictV1* conflict);

typedef struct RONModBaseConstructionWorkV1 {
    uint32_t size;
    int32_t owner;
    int32_t object_slot;
    uint32_t object_uid;
    int32_t type_index;
    int32_t coord_x;
    int32_t coord_y;
    int32_t worker_owner;
    int32_t worker_slot;
    uint32_t worker_uid;
    int32_t native_amount;
    int32_t effective_amount;
    const char* accepted_owner;
} RONModBaseConstructionWorkV1;

/* Return a positive replacement amount, or zero to pass. The first different
   positive amount in plugin priority order wins. Later providers receive the
   accepted owner and effective amount. Providers must keep the value within
   the signed arithmetic of the engine's multiplier and accumulators. */
typedef int32_t (__stdcall *RONModBaseChooseConstructionWorkV1Fn)(const RONModBaseConstructionWorkV1* event);
typedef void (__stdcall *RONModBaseObserveConstructionWorkV1Fn)(const RONModBaseConstructionWorkV1* event);

typedef struct RONModBaseConstructionWorkSubscriberV1 {
    uint32_t size;
    RONModBaseChooseConstructionWorkV1Fn choose;
    RONModBaseObserveConstructionWorkV1Fn observe;
} RONModBaseConstructionWorkSubscriberV1;

/* A synchronous worker work attempt on a live site. The values describe the
   proposed work before native placement checks, multipliers and division.
   Observers receive the final argument to the native call. Event storage is
   borrowed for the callback. Subscribe once during prepare with at least one
   callback. The host copies the descriptor and keeps callbacks for the process.
   Uses RONModBaseHookGroupResult. A choose callback is network-required. */
typedef uint32_t (__stdcall *RONModBaseSubscribeConstructionWorkV1Fn)(
    const RONModBaseConstructionWorkSubscriberV1* subscription);

enum RONModBasePlacementCheckSource {
    RONMODBASE_PLACEMENT_TILE = 1,
    RONMODBASE_PLACEMENT_TERRITORY = 2
};

enum RONModBasePlacementEvidence {
    RONMODBASE_PLACEMENT_NO_EVIDENCE = 0,
    RONMODBASE_PLACEMENT_TILE_MARK = 1,
    RONMODBASE_PLACEMENT_FOUND_OBJECT = 2,
    RONMODBASE_PLACEMENT_TERRITORY_FOOTPRINT = 3
};

typedef struct RONModBasePlacementCheckV1 {
    uint32_t size;
    uint32_t source;
    int32_t player;
    int32_t type_index;
    int32_t tile_x;
    int32_t tile_y;
    int32_t checked_slot; /* For tile checks. -1 if not checking an existing site. */
    int32_t native_reason; /* Source-specific native result, before the final site decision. */
    uint32_t evidence;
    uint32_t tile_mask; /* Only for a native visible building-block result. */
    int32_t blocker_owner;
    int32_t blocker_slot; /* -1 if the native lookup did not prove a blocker. */
    uint32_t own_tiles;
    uint32_t unclaimed_tiles;
    uint32_t reserved_tiles; /* Signed native owner less than -1. */
    uint32_t other_tiles; /* May include allies. */
    uint32_t water_tiles;
    int32_t first_non_owned_block_x;
    int32_t first_non_owned_block_y;
    int32_t first_non_owned_region;
} RONModBasePlacementCheckV1;

/* Local observation only. The callback runs synchronously for a nonzero native
   result on the current console's behalf. Coordinates are native TCoords (192
   world units). Return a message by writing a null-terminated narrow string to
   the optional buffer. The first nonempty message in priority order is shown.
   All registered observers see the event. The event and buffer are borrowed.
   The territory result can be superseded by later native placement rules. */
typedef void (__stdcall *RONModBaseOnPlacementCheckV1Fn)(const RONModBasePlacementCheckV1* event,
    char* message, uint32_t capacity);

/* Subscribe once per source during prepare. Requests for distinct sources
   reserve their hook groups independently. Uses RONModBaseHookGroupResult. */
typedef uint32_t (__stdcall *RONModBaseSubscribePlacementCheckV1Fn)(uint32_t source,
    RONModBaseOnPlacementCheckV1Fn callback, RONModBaseHookConflictV1* conflict);

/* Query during a synchronous simulation callback. Returns the current native
   city slot for the supplied building identity, or -1 without an assignment
   or for a missing object, mismatched identity or standalone wall. The result
   belongs to the owner's city table and may change at the next game update. */
typedef int32_t (__stdcall *RONModBaseQueryBuildingCityV1Fn)(int32_t owner, int32_t object_slot, uint32_t object_uid);

#endif
