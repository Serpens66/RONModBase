#ifndef RONMODBASE_ECONOMY_H
#define RONMODBASE_ECONOMY_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_SUBSCRIBE_ECONOMY_V1_EXPORT "RoNModBaseSubscribeEconomyV1"

enum RONModBaseIncomeSource {
    RONMODBASE_INCOME_CITY = 1,
    RONMODBASE_INCOME_OIL_WELL = 2
};

enum RONModBaseResourceIndex {
    RONMODBASE_RESOURCE_FOOD = 0,
    RONMODBASE_RESOURCE_TIMBER = 1,
    RONMODBASE_RESOURCE_WEALTH = 2,
    RONMODBASE_RESOURCE_KNOWLEDGE = 3,
    RONMODBASE_RESOURCE_METAL = 4,
    RONMODBASE_RESOURCE_OIL = 5,
    RONMODBASE_RESOURCE_COUNT = 6
};

typedef struct RONModBaseIncomeV1 {
    uint32_t size;
    uint32_t source;
    int32_t owner;
    int32_t city_slot;
    int32_t building_slot; /* -1 for a city aggregate. */
    uint32_t building_uid;
    int32_t native_income[RONMODBASE_RESOURCE_COUNT]; /* Native fixed-point units. */
    int32_t effective_income[RONMODBASE_RESOURCE_COUNT];
    const char* accepted_owner;
} RONModBaseIncomeV1;

/* Runs after the native contribution is calculated and before the leader adds
   it. Return nonzero to offer a replacement vector, initially filled with
   the original values. An unchanged vector passes. The first changed vector
   in priority order wins. Providers must keep the six sums representable. */
typedef uint32_t (__stdcall *RONModBaseChooseIncomeV1Fn)(const RONModBaseIncomeV1* event, int32_t* replacement);
typedef void (__stdcall *RONModBaseObserveIncomeV1Fn)(const RONModBaseIncomeV1* event);

typedef struct RONModBaseQueueWorkV1 {
    uint32_t size;
    int32_t owner;
    int32_t city_slot; /* -1 when unassigned. */
    int32_t building_slot;
    uint32_t building_uid;
    int32_t building_type;
    int32_t queue_index;
    int32_t queued_type;
    int32_t queue_progress;
    int32_t native_amount;
    int32_t effective_amount;
    const char* accepted_owner;
} RONModBaseQueueWorkV1;

/* Applies to an existing queue entry. The amount already includes the native
   speed multiplier. Return zero to pass. The first positive different amount
   that can be added to queue_progress without overflow wins. The native queue
   threshold and completion flow still apply. */
typedef int32_t (__stdcall *RONModBaseChooseQueueWorkV1Fn)(const RONModBaseQueueWorkV1* event);
typedef void (__stdcall *RONModBaseObserveQueueWorkV1Fn)(const RONModBaseQueueWorkV1* event);

typedef struct RONModBaseEconomySubscriberV1 {
    uint32_t size;
    RONModBaseChooseIncomeV1Fn choose_income;
    RONModBaseObserveIncomeV1Fn observe_income;
    RONModBaseChooseQueueWorkV1Fn choose_queue;
    RONModBaseObserveQueueWorkV1Fn observe_queue;
} RONModBaseEconomySubscriberV1;

/* Subscribe once during prepare with at least one callback. The requested
   sites are reserved together, including both income paths if selected.
   Later providers see the accepted owner and effective values. Observers see
   the final values. Callback data is borrowed for synchronous simulation use.
   The host copies the descriptor and keeps callbacks for the process.
   Uses RONModBaseHookGroupResult. A choose callback is network-required. */
typedef uint32_t (__stdcall *RONModBaseSubscribeEconomyV1Fn)(const RONModBaseEconomySubscriberV1* subscription);

#endif
