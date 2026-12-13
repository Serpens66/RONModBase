#ifndef RONMODBASE_SHARED_FIXES_H
#define RONMODBASE_SHARED_FIXES_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_SHARED_FIX_V1_EXPORT "RoNModBaseRequestSharedFixV1"
#define RONMODBASE_REQUEST_TERRITORY_BUDGET_V1_EXPORT "RoNModBaseRequestTerritoryBudgetV1"

enum RONModBaseSharedFix {
    RONMODBASE_FIX_UNSIGNED_COMMAND_UID = 1,
    RONMODBASE_FIX_MINING_NEAREST_GEOGRAPHY = 2,
    RONMODBASE_FIX_CLAMPED_REGION_LOOKUP = 3
};

/* Call during prepare on the bootstrap thread. Return values are defined by
   RONModBaseHookGroupResult. Multiple successful requests for one fix share
   the same patch. OK accepts the whole fix for startup; bytes are still intact.
   A requesting plugin must publish each accepted fix as a network-required
   feature. The region fix clamps tile coordinates before the native lookup. */
typedef uint32_t (__stdcall *RONModBaseRequestSharedFixV1Fn)(uint32_t fix);

/* During prepare, request 1 to 2147483646 blocks per territory update.
   The first accepted value wins. Repeating that value returns OK, while
   a different value returns CONFLICT. If provided, accepted receives the
   reserved budget on these outcomes, or zero when another native patch
   owns the sites. REFUSED and UNAVAILABLE leave accepted untouched.
   The host includes the effective budget in each successful requester's
   network fingerprint. The native unlimited full rebuild stays unlimited. */
typedef uint32_t (__stdcall *RONModBaseRequestTerritoryBudgetV1Fn)(uint32_t blocks, uint32_t* accepted);

#endif
