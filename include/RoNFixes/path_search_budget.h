#ifndef RONMODBASE_PATH_SEARCH_BUDGET_H
#define RONMODBASE_PATH_SEARCH_BUDGET_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_PATH_SEARCH_BUDGET_V1_EXPORT "RoNModBaseRequestPathSearchBudgetV1"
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
   Accepted requests enter the multiplayer agreement. */
typedef uint32_t (__stdcall *RONModBaseRequestPathSearchBudgetV1Fn)(uint32_t block_multiplier,
    uint32_t tile_multiplier, RONModBasePathSearchBudgetClaimV1* claim);

#endif
