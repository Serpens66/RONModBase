#ifndef RONMODBASE_OBJECT_CAPACITY_H
#define RONMODBASE_OBJECT_CAPACITY_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_OBJECT_CAPACITY_V1_EXPORT "RoNModBaseRequestObjectCapacityV1"

typedef struct RONModBaseObjectCapacityProfileV1 {
    uint32_t units_per_player;
    uint32_t buildings_per_player;
} RONModBaseObjectCapacityProfileV1;

typedef struct RONModBaseObjectCapacityClaimV1 {
    RONModBaseObjectCapacityProfileV1 effective;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseObjectCapacityClaimV1;

/* During prepare only. Request 2000..31000 unit slots and at least 1000
   building slots per player, with a combined maximum of 32000.
   Equal profiles share the first accepted claim; a different profile returns
   CONFLICT with the effective values and earlier plugin owner. A native
   overlap fills hook_conflict and reserves none of this request's new sites.
   Uses RONMODBASE_HOOK_GROUP_* results and clears claim before checking.
   The host requires gameplay observation, verified replay recording/playback,
   shared lifetime/load/save-integrity, scenario-export and recovery services.
   Successful requests enter the required multiplayer inventory. Acceptance
   reserves startup services; initialization is published only after the full
   host startup succeeds. Editor/scenario/balance initialization remains stock.
   The profile and claim are copied; neither pointer is retained. */
typedef uint32_t (__stdcall *RONModBaseRequestObjectCapacityV1Fn)(
    const RONModBaseObjectCapacityProfileV1* profile, RONModBaseObjectCapacityClaimV1* claim);

#endif
