#ifndef RONMODBASE_BUILDINGS_H
#define RONMODBASE_BUILDINGS_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_SUBSCRIBE_BUILDING_COMPLETED_V1_EXPORT "RoNModBaseSubscribeBuildingCompletedV1"
#define RONMODBASE_SUBSCRIBE_CONSTRUCTION_CHECK_V1_EXPORT "RoNModBaseSubscribeConstructionCheckV1"
#define RONMODBASE_SUBSCRIBE_CONSTRUCTION_WORK_V1_EXPORT "RoNModBaseSubscribeConstructionWorkV1"
#define RONMODBASE_QUERY_BUILDING_CITY_V1_EXPORT "RoNModBaseQueryBuildingCityV1"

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

/* Query during a synchronous simulation callback. Returns the current native
   city slot for the supplied building identity, or -1 without an assignment
   or for a missing object, mismatched identity or standalone wall. The result
   belongs to the owner's city table and may change at the next game update. */
typedef int32_t (__stdcall *RONModBaseQueryBuildingCityV1Fn)(int32_t owner, int32_t object_slot, uint32_t object_uid);

#endif
