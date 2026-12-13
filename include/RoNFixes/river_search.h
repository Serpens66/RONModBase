#ifndef RONMODBASE_RIVER_SEARCH_H
#define RONMODBASE_RIVER_SEARCH_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_RIVER_SEARCH_BUDGET_V1_EXPORT "RoNModBaseRequestRiverSearchBudgetV1"
#define RONMODBASE_READ_RIVER_SEARCH_STATS_V1_EXPORT "RoNModBaseReadRiverSearchStatsV1"

typedef struct RONModBaseRiverSearchClaimV1 {
    uint32_t accepted_budget;
    char owner[64];
} RONModBaseRiverSearchClaimV1;

/* Prepare the shared map-generation river search with a positive work budget
   per native river list. The budget counts native loop back edges with a
   nonempty queue. Native path-length safety guards are installed with it.
   Equal requests share one implementation. On OK or CONFLICT, the optional
   claim reports the accepted budget and owner. A native hook owner is reported
   with budget zero. A successful request enters the multiplayer agreement.
   Uses RONModBaseHookGroupResult. */
typedef uint32_t (__stdcall *RONModBaseRequestRiverSearchBudgetV1Fn)(uint32_t budget,
    RONModBaseRiverSearchClaimV1* claim);

typedef struct RONModBaseRiverSearchStatsV1 {
    uint32_t size;
    uint32_t budget;
    uint32_t lists;
    uint32_t charged_iterations;
    uint32_t budget_exits;
    uint32_t skipped_searches;
    uint32_t depth_prunes;
    uint32_t clipped_paths;
} RONModBaseRiverSearchStatsV1;

/* Diagnostic on the game thread after initialization. Returns one on success
   and zero if the service is inactive. Other than lists, counts are for the
   most recent native river list on this thread. No game state is changed. */
typedef uint32_t (__stdcall *RONModBaseReadRiverSearchStatsV1Fn)(RONModBaseRiverSearchStatsV1* stats);

#endif
