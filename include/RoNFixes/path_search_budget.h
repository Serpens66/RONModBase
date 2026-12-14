#ifndef RONMODBASE_PATH_SEARCH_BUDGET_H
#define RONMODBASE_PATH_SEARCH_BUDGET_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_PATH_SEARCH_BUDGET_V1_EXPORT "RoNModBaseRequestPathSearchBudgetV1"
#define RONMODBASE_REQUEST_PATH_SEARCH_QUOTA_V1_EXPORT "RoNModBaseRequestPathSearchQuotaV1"
#define RONMODBASE_REQUEST_CARAVAN_SEARCH_BUDGET_V1_EXPORT "RoNModBaseRequestCaravanSearchBudgetV1"
#define RONMODBASE_REQUEST_CARAVAN_SEARCH_RESUMES_V1_EXPORT "RoNModBaseRequestCaravanSearchResumesV1"
#define RONMODBASE_PATH_SEARCH_STOCK_MULTIPLIER 50u
#define RONMODBASE_PATH_SEARCH_MAX_MULTIPLIER 250u

typedef struct RONModBasePathSearchBudgetClaimV1 {
    uint32_t block_multiplier;
    uint32_t tile_multiplier;
    char block_owner[64];
    char tile_owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBasePathSearchBudgetClaimV1;

/* Request fixed work limits during prepare. The native limit is the selected
   multiplier times 64. Use zero to leave a class unclaimed. At least one
   class must request a multiplier in [50, 250]. Unit, caravan and river
   searches retain their own budgets. Each class can have a different owner.
   Equal claims share the class; conflicts leave both requests unapplied.
   On OK or CONFLICT, the optional result reports both accepted multipliers
   (zero for unclaimed), their owners, and any earlier native hook owner.
   If a frame quota already owns the site, both fixed multipliers are zero
   and hook_conflict names the first quota requester.
   Accepted requests enter the multiplayer agreement. */
typedef uint32_t (__stdcall *RONModBaseRequestPathSearchBudgetV1Fn)(uint32_t block_multiplier,
    uint32_t tile_multiplier, RONModBasePathSearchBudgetClaimV1* claim);

typedef struct RONModBasePathSearchQuotaClaimV1 {
    uint32_t increased_multiplier;
    uint32_t grants_per_frame;
    char owner[64];
    RONModBasePathSearchBudgetClaimV1 fixed;
} RONModBasePathSearchQuotaClaimV1;

/* During prepare, request one shared quota with a multiplier in [51, 250]
   and a positive number of grants for each native simulation frame.
   Admitted block and tile searches use one grant each and fall back to the
   stock budget when it is spent. Admitted unit searches also spend a grant
   and keep the native unit limit. Other search classes keep their limits.
   A fixed claim on either class prevents the whole quota. Equal quotas
   share the same group. The optional claim reports an earlier quota, the
   fixed owners, or a native span conflict in fixed.hook_conflict. Accepted
   quotas enter the multiplayer agreement and use versioned save state. */
typedef uint32_t (__stdcall *RONModBaseRequestPathSearchQuotaV1Fn)(uint32_t increased_multiplier,
    uint32_t grants_per_frame, RONModBasePathSearchQuotaClaimV1* claim);

typedef struct RONModBaseCaravanSearchBudgetClaimV1 {
    uint32_t allowance_per_frame;
    uint32_t minimum_slice;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseCaravanSearchBudgetClaimV1;

/* During prepare, request a caravan path-search allowance in evaluated
   candidates per native simulation frame. The minimum per-call slice
   must be in [1, 3200] and no more than the allowance. Each admitted call
   samples the remaining allowance, bounded by the minimum and 3200. It
   charges its actual count when the native call returns. Other road
   searches remain native. Equal requests share one policy. A conflict
   reports the earlier accepted policy or overlapping native owner.
   Successful requests enter the multiplayer agreement and use save state. */
typedef uint32_t (__stdcall *RONModBaseRequestCaravanSearchBudgetV1Fn)(uint32_t allowance_per_frame,
    uint32_t minimum_slice, RONModBaseCaravanSearchBudgetClaimV1* claim);

typedef struct RONModBaseCaravanSearchResumesClaimV1 {
    uint32_t attempts_per_frame;
    uint32_t tracked_searches;
    uint32_t idle_frames;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseCaravanSearchResumesClaimV1;

/* During prepare, request a positive number of road-search continuations
   from Unit::work per simulation frame. Optionally track 1 to 64 deferred
   searches. If tracking is full, an already existing native tree may
   still run. A positive idle_frames expires a tracked entry after that
   many unused simulation frames. Use zero for both tracking options to
   request only the rate limit. Equal requests share one policy. A conflict
   returns the earlier accepted policy or its overlapping native owner.
   Successful requests enter the multiplayer agreement and use save state. */
typedef uint32_t (__stdcall *RONModBaseRequestCaravanSearchResumesV1Fn)(uint32_t attempts_per_frame,
    uint32_t tracked_searches, uint32_t idle_frames, RONModBaseCaravanSearchResumesClaimV1* claim);

#endif
