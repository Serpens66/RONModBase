#ifndef RONMODBASE_SHARED_FIXES_H
#define RONMODBASE_SHARED_FIXES_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_SHARED_FIX_V1_EXPORT "RoNModBaseRequestSharedFixV1"
#define RONMODBASE_REQUEST_EMBARK_SEARCH_RADIUS_V1_EXPORT "RoNModBaseRequestEmbarkSearchRadiusV1"
#define RONMODBASE_REQUEST_EMBARK_RETRY_V1_EXPORT "RoNModBaseRequestEmbarkRetryV1"
#define RONMODBASE_REQUEST_BOAT_COLLISION_RULE_V1_EXPORT "RoNModBaseRequestBoatCollisionRuleV1"
#define RONMODBASE_REQUEST_AIR_GARRISON_ROSTER_V1_EXPORT "RoNModBaseRequestAirGarrisonRosterV1"
#define RONMODBASE_REQUEST_GARRISON_RULE_V1_EXPORT "RoNModBaseRequestGarrisonRuleV1"
#define RONMODBASE_REQUEST_UNIT_EXIT_PLACEMENT_V1_EXPORT "RoNModBaseRequestUnitExitPlacementV1"
#define RONMODBASE_REQUEST_UNIT_SOFT_COLLISION_V1_EXPORT "RoNModBaseRequestUnitSoftCollisionV1"
#define RONMODBASE_REQUEST_COMMERCE_RATE_CEILING_V1_EXPORT "RoNModBaseRequestCommerceRateCeilingV1"
#define RONMODBASE_REQUEST_AI_SPY_PRODUCTION_RATIO_V1_EXPORT "RoNModBaseRequestAiSpyProductionRatioV1"
#define RONMODBASE_REQUEST_TERRITORY_BUDGET_V1_EXPORT "RoNModBaseRequestTerritoryBudgetV1"

typedef struct RONModBaseEmbarkSearchRadiusClaimV1 {
    uint32_t minimum_path_cells;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseEmbarkSearchRadiusClaimV1;

/* During prepare, request a minimum of 1 to 8 path cells for the native
   room search before land units turn into transport boats. Larger native
   UNIT_BOARD_DISTANCE values still win. The first accepted floor owns the
   site. Equal requests share it. A different floor or overlapping hook
   reports its owner. The host includes the floor in multiplayer agreement. */
typedef uint32_t (__stdcall *RONModBaseRequestEmbarkSearchRadiusV1Fn)(
    uint32_t minimum_path_cells, RONModBaseEmbarkSearchRadiusClaimV1* claim);

typedef struct RONModBaseEmbarkRetryClaimV1 {
    uint32_t retry_frames;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseEmbarkRetryClaimV1;

/* During prepare, request 1 to 32 synchronized simulation frames of cooldown
   after the transport room check fails for a particular unit incarnation.
   Independent of the radius floor. Equal intervals share the first accepted
   setting. A competing interval or native reservation reports its owner.
   Successful requests enter the required multiplayer inventory. Saves
   carry the cache. Legacy saves without object identities use native retries. */
typedef uint32_t (__stdcall *RONModBaseRequestEmbarkRetryV1Fn)(
    uint32_t retry_frames, RONModBaseEmbarkRetryClaimV1* claim);

typedef struct RONModBaseCommerceRateCeilingClaimV1 {
    uint32_t ceiling;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseCommerceRateCeilingClaimV1;

/* During prepare, request a native commerce rate ceiling from 1 to 9999.
   Stock uses 999. The host claims the calculation and display sites together.
   Equal requests share them. A competing value or hook reports its owner.
   Successful requests enter the required multiplayer inventory. The game
   continues to take its commerce technology progression from rules.xml. */
typedef uint32_t (__stdcall *RONModBaseRequestCommerceRateCeilingV1Fn)(
    uint32_t ceiling, RONModBaseCommerceRateCeilingClaimV1* claim);

typedef struct RONModBaseAiSpyProductionRatioClaimV1 {
    uint32_t combat_per_spy;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseAiSpyProductionRatioClaimV1;

/* During prepare, request 1 to 127 combat units per existing or queued spy
   for the native AI production decision. Stock uses 15. Equal requests share
   the first accepted setting. A different value returns CONFLICT and reports
   the value and plugin that won. A native overlap reports hook_conflict.
   Successful requests enter the host's required multiplayer inventory. */
typedef uint32_t (__stdcall *RONModBaseRequestAiSpyProductionRatioV1Fn)(
    uint32_t combat_per_spy, RONModBaseAiSpyProductionRatioClaimV1* claim);

enum RONModBaseUnitSoftCollisionRelationship {
    RONMODBASE_UNIT_SOFT_COLLISION_SAME_GROUP = 1,
    RONMODBASE_UNIT_SOFT_COLLISION_SAME_OWNER = 2
};

typedef struct RONModBaseUnitSoftCollisionClaimV1 {
    uint32_t relationship;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseUnitSoftCollisionClaimV1;

/* During prepare, request which relationship can qualify a blocking unit
   for the native soft collision branch. SAME_GROUP reserves the native rule.
   SAME_OWNER also permits units in different groups or in no group when
   both belong to the same player. Native action, path and collision checks
   still run. Equal requests share the first accepted setting. A competing
   setting or overlapping hook reports its owner. Multiplayer-required. */
typedef uint32_t (__stdcall *RONModBaseRequestUnitSoftCollisionV1Fn)(
    uint32_t relationship, RONModBaseUnitSoftCollisionClaimV1* claim);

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

enum RONModBaseBoatCollisionBehavior {
    RONMODBASE_BOAT_COLLISION_NATIVE = 1,
    RONMODBASE_BOAT_COLLISION_SKIP = 2,
};

typedef struct RONModBaseBoatCollisionClaimV1 {
    uint32_t type;
    uint32_t behavior;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseBoatCollisionClaimV1;

/* During prepare, register a rule for the initiating sea unit in the native
   boat collision check. type is a native uint16 type or family selector.
   Matching uses the native non-strict type query. The earliest matching
   accepted rule wins. Equal rules share a claim. A different behavior for
   the same selector returns the first owner; a native overlap reports its
   earlier hook owner. No rule filters other units from the native candidate
   list. A skip returns zero. Successful requests enter multiplayer agreement. */
typedef uint32_t (__stdcall *RONModBaseRequestBoatCollisionRuleV1Fn)(
    uint32_t type, uint32_t behavior, RONModBaseBoatCollisionClaimV1* claim);

typedef struct RONModBaseUnitExitPlacementClaimV1 {
    uint32_t radius_path_cells;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseUnitExitPlacementClaimV1;

/* During prepare, request an extra terrain search up to 24 path cells when
   the final native placement search fails for an exiting unit. Zero reserves
   native behavior. Original successes and all other placement calls stay
   native. The first accepted radius wins and equal requests share it.
   A competing radius returns the owner and effective setting. A competing
   native reservation reports hook_conflict. Multiplayer-required. */
typedef uint32_t (__stdcall *RONModBaseRequestUnitExitPlacementV1Fn)(
    uint32_t radius_path_cells, RONModBaseUnitExitPlacementClaimV1* claim);

enum RONModBaseGarrisonDomain {
    RONMODBASE_GARRISON_LAND = 0,
    RONMODBASE_GARRISON_SEA = 1,
    RONMODBASE_GARRISON_AIR = 2,
};

enum RONModBaseGarrisonBehavior {
    RONMODBASE_GARRISON_NATIVE = 1,
    RONMODBASE_GARRISON_ALLOW = 2,
};

typedef struct RONModBaseGarrisonClaimV1 {
    uint32_t building_type;
    uint32_t domain;
    uint32_t behavior;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseGarrisonClaimV1;

/* During prepare, register native or enabled type eligibility for an exact
   building TypeIndex and native movement domain. The first request at each
   key wins. Equal rules share the reservation. A different rule reports the
   accepted owner and a native overlap reports hook_conflict. Native capacity,
   ownership and other order checks still apply. Enabling a land or sea rule
   for Airbase also reserves its post-ejection aircraft-only order fix in the
   same request. Successful requests enter multiplayer agreement. */
typedef uint32_t (__stdcall *RONModBaseRequestGarrisonRuleV1Fn)(
    uint32_t building_type, uint32_t domain, uint32_t behavior, RONModBaseGarrisonClaimV1* claim);

typedef struct RONModBaseAirGarrisonRosterClaimV1 {
    uint32_t fallback_aircraft;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseAirGarrisonRosterClaimV1;

/* During prepare, request an aircraft-only Airbase roster. A nonzero exact
   aircraft TypeIndex selects a display-only replacement for the empty third
   column. Use a display type without a native upgrade that changes its icon
   identity. Normal helicopters take precedence. Zero just requests the
   shared filter. The first nonzero type wins; a different type reports its
   owner and a native overlap reports hook_conflict. This service is local. */
typedef uint32_t (__stdcall *RONModBaseRequestAirGarrisonRosterV1Fn)(
    uint32_t fallback_aircraft, RONModBaseAirGarrisonRosterClaimV1* claim);

#endif
