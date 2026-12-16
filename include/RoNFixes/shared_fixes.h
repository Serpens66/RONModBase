#ifndef RONMODBASE_SHARED_FIXES_H
#define RONMODBASE_SHARED_FIXES_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_SHARED_FIX_V1_EXPORT "RoNModBaseRequestSharedFixV1"
#define RONMODBASE_REQUEST_STOCK_SCENARIO_EXPORT_V1_EXPORT "RoNModBaseRequestStockScenarioExportV1"

// Share a local guard for the native scenario writer when the object layout differs from stock.
typedef uint32_t (__stdcall *RONModBaseRequestStockScenarioExportV1Fn)(RONModBaseHookConflictV1* conflict);

#define RONMODBASE_REQUEST_ARMY_MUSTERING_V1_EXPORT "RoNModBaseRequestArmyMusteringV1"
#define RONMODBASE_READ_ARMY_MUSTERING_DIAGNOSTICS_V1_EXPORT "RoNModBaseReadArmyMusteringDiagnosticsV1"

typedef struct RONModBaseArmyMusteringClaimV1 {
    uint32_t population_per_unit;
    uint32_t maximum_units;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseArmyMusteringClaimV1;

/* During prepare, request an additional minimum size for accepted AI army
   muster decisions. The size is the smaller of the configured maximum
   and the current population limit divided by population_per_unit. Sizes
   at or below 12 and emergency departures retain their native decision.
   Identical requests share the same rule. A conflicting request reports
   the earlier policy or hook owner. Accepted settings are synchronized. */
typedef uint32_t (__stdcall *RONModBaseRequestArmyMusteringV1Fn)(uint32_t population_per_unit,
    uint32_t maximum_units, RONModBaseArmyMusteringClaimV1* claim);

typedef struct RONModBaseArmyMusteringDiagnosticsV1 {
    uint64_t native_refusals;
    uint64_t held_by_size;
    uint64_t accepted_by_size;
    uint64_t exempted_releases;
    uint64_t unverified_releases; /* Native release retained without an eligible verified AI army. */
    uint32_t last_accepted_units; /* Zero until the first acceptance by size. */
    uint32_t reserved;
} RONModBaseArmyMusteringDiagnosticsV1;

/* Read the calling thread's diagnostic counters while the rule is active.
   Use a simulation frame callback to observe the simulation thread.
   These describe decisions, not native state transitions. Returns zero
   without writing on invalid input or when the service is unavailable. */
typedef uint32_t (__stdcall *RONModBaseReadArmyMusteringDiagnosticsV1Fn)(
    RONModBaseArmyMusteringDiagnosticsV1* diagnostics, uint32_t size);

#define RONMODBASE_REQUEST_UNIT_SLOT_ROOM_V1_EXPORT "RoNModBaseRequestUnitSlotRoomV1"
#define RONMODBASE_REQUEST_UNIT_SLOT_NOTIFICATIONS_V1_EXPORT "RoNModBaseRequestUnitSlotNotificationsV1"

// Share a local warning for checked native unit-slot exhaustion and whole-squad refusals.
typedef uint32_t (__stdcall *RONModBaseRequestUnitSlotNotificationsV1Fn)(RONModBaseHookConflictV1* conflict);

// Share a preflight that rejects a multi-unit allocation before it can create a partial squad.
// Request during plugin preparation. A conflicting native reservation identifies its owner.
typedef uint32_t (__stdcall *RONModBaseRequestUnitSlotRoomV1Fn)(RONModBaseHookConflictV1* conflict);
#define RONMODBASE_REQUEST_EMBARK_SEARCH_RADIUS_V1_EXPORT "RoNModBaseRequestEmbarkSearchRadiusV1"
#define RONMODBASE_REQUEST_EMBARK_RETRY_V1_EXPORT "RoNModBaseRequestEmbarkRetryV1"
#define RONMODBASE_REQUEST_BOAT_COLLISION_RULE_V1_EXPORT "RoNModBaseRequestBoatCollisionRuleV1"
#define RONMODBASE_REQUEST_AIR_GARRISON_ROSTER_V1_EXPORT "RoNModBaseRequestAirGarrisonRosterV1"
#define RONMODBASE_REQUEST_GARRISON_RULE_V1_EXPORT "RoNModBaseRequestGarrisonRuleV1"
#define RONMODBASE_REQUEST_UNIT_EXIT_PLACEMENT_V1_EXPORT "RoNModBaseRequestUnitExitPlacementV1"
#define RONMODBASE_READ_UNIT_EXIT_PLACEMENT_DIAGNOSTICS_V1_EXPORT "RoNModBaseReadUnitExitPlacementDiagnosticsV1"

enum RONModBaseUnitExitDiagnosticFlags {
    RONMODBASE_UNIT_EXIT_HAS_FAILURE = 1,
    RONMODBASE_UNIT_EXIT_HAS_GRID = 2,
    RONMODBASE_UNIT_EXIT_HAS_UNIT = 4
};
enum RONModBaseUnitExitHolderKind {
    RONMODBASE_UNIT_EXIT_HOLDER_UNAVAILABLE = 0,
    RONMODBASE_UNIT_EXIT_HOLDER_NONE = 1,
    RONMODBASE_UNIT_EXIT_HOLDER_UNIT = 2,
    RONMODBASE_UNIT_EXIT_HOLDER_BUILDING = 3
};
typedef struct RONModBaseUnitExitPlacementDiagnosticsV1 {
    uint64_t native_failures; /* Failed final native searches, not lost units. */
    uint64_t fallback_successes;
    uint32_t flags;
    int32_t origin_cell_x, origin_cell_y, movement;
    uint32_t blocked_cells, building_cells, water_cells, sampled_cells;
    int32_t ring; /* -1 absent; second land pass encodes 100 + radius. */
    int32_t unit_owner, unit_slot;
    uint32_t unit_uid;
    int32_t unit_type;
    uint32_t holder_kind;
    int32_t building_type;
    uint32_t reserved;
} RONModBaseUnitExitPlacementDiagnosticsV1;

/* Copies the calling thread's process-lifetime counters while the fallback
   rule is active. Query in a simulation frame callback to observe that thread.
   Last values are cleared for every failure; flags identify valid grid/unit
   data. Counts in the clipped 13x13 window may overlap. No native pointers,
   loss inference, checkpoint state or later object lifetime is provided.
   Returns 1 on success; returns 0 without writing for invalid size/null or
   an unavailable rule. Local diagnostics do not affect multiplayer content. */
typedef uint32_t (__stdcall *RONModBaseReadUnitExitPlacementDiagnosticsV1Fn)(
    RONModBaseUnitExitPlacementDiagnosticsV1* diagnostics, uint32_t size);
#define RONMODBASE_REQUEST_UNIT_SOFT_COLLISION_V1_EXPORT "RoNModBaseRequestUnitSoftCollisionV1"
#define RONMODBASE_REQUEST_COMMERCE_RATE_CEILING_V1_EXPORT "RoNModBaseRequestCommerceRateCeilingV1"
#define RONMODBASE_REQUEST_AI_SPY_PRODUCTION_RATIO_V1_EXPORT "RoNModBaseRequestAiSpyProductionRatioV1"
#define RONMODBASE_REQUEST_CARAVAN_CAPACITY_MULTIPLIER_V1_EXPORT "RoNModBaseRequestCaravanCapacityMultiplierV1"
#define RONMODBASE_REQUEST_CITY_CAPACITY_TABLE_V1_EXPORT "RoNModBaseRequestCityCapacityTableV1"
#define RONMODBASE_REQUEST_AI_CITY_SPACING_V1_EXPORT "RoNModBaseRequestAiCitySpacingV1"
#define RONMODBASE_REQUEST_AI_ECONOMY_DIVISOR_V1_EXPORT "RoNModBaseRequestAiEconomyDivisorV1"
#define RONMODBASE_REQUEST_AI_UNIT_PLANNING_V1_EXPORT "RoNModBaseRequestAiUnitPlanningV1"
#define RONMODBASE_REQUEST_AI_TRAINING_LIMIT_V1_EXPORT "RoNModBaseRequestAiTrainingLimitV1"
#define RONMODBASE_REQUEST_AI_AIRCRAFT_ORDER_FILTER_V1_EXPORT "RoNModBaseRequestAiAircraftOrderFilterV1"
#define RONMODBASE_REQUEST_AI_GATHER_POINT_FILTER_V1_EXPORT "RoNModBaseRequestAiGatherPointFilterV1"
#define RONMODBASE_READ_AI_GATHER_POINT_DIAGNOSTICS_V1_EXPORT "RoNModBaseReadAiGatherPointDiagnosticsV1"
#define RONMODBASE_REQUEST_AUTONOMOUS_TARGETING_V1_EXPORT "RoNModBaseRequestAutonomousTargetingV1"
#define RONMODBASE_REQUEST_ARMY_FLANKING_V1_EXPORT "RoNModBaseRequestArmyFlankingV1"
#define RONMODBASE_REQUEST_ARMY_TARGETING_V1_EXPORT "RoNModBaseRequestArmyTargetingV1"
#define RONMODBASE_REQUEST_ARMY_ADMISSION_V1_EXPORT "RoNModBaseRequestArmyAdmissionV1"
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

typedef struct RONModBaseCaravanCapacityMultiplierClaimV1 {
    uint32_t multiplier;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseCaravanCapacityMultiplierClaimV1;

/* During prepare, request 1 to 99 times the native commerce base, before
   bonuses and caps. Stock uses 1. Equal requests share the first setting.
   A competing multiplier reports its owner. A native overlap reports
   hook_conflict. Accepted settings are required in multiplayer. */
typedef uint32_t (__stdcall *RONModBaseRequestCaravanCapacityMultiplierV1Fn)(
    uint32_t multiplier, RONModBaseCaravanCapacityMultiplierClaimV1* claim);

enum { RONMODBASE_CITY_CAPACITY_LEVELS_V1 = 9 };

typedef struct RONModBaseCityCapacityTableV1 {
    uint16_t base_by_civics[RONMODBASE_CITY_CAPACITY_LEVELS_V1];
} RONModBaseCityCapacityTableV1;

typedef struct RONModBaseCityCapacityClaimV1 {
    RONModBaseCityCapacityTableV1 effective;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseCityCapacityClaimV1;

/* During prepare, request nonzero city bases for civic levels 0 through 8.
   Higher levels use the last entry. Native bonus checks still run.
   Equal tables share the first owner. Conflicts report that owner or the
   earlier native hook. Accepted settings are required in multiplayer. */
typedef uint32_t (__stdcall *RONModBaseRequestCityCapacityTableV1Fn)(
    const RONModBaseCityCapacityTableV1* table, RONModBaseCityCapacityClaimV1* claim);

typedef struct RONModBaseAiCitySpacingClaimV1 {
    uint32_t per_mille;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseAiCitySpacingClaimV1;

/* During prepare, request 1 to 65535 per mille for the native AI city
   spacing. Stock uses 1000. Regional relaxation still runs afterwards.
   Equal requests share ownership. An incompatible request reports the
   accepted factor or the earlier native hook. Multiplayer-required. */
typedef uint32_t (__stdcall *RONModBaseRequestAiCitySpacingV1Fn)(
    uint32_t per_mille, RONModBaseAiCitySpacingClaimV1* claim);

typedef struct RONModBaseAiEconomyDivisorClaimV1 {
    uint32_t cap;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseAiEconomyDivisorClaimV1;

/* During prepare, cap the divisor used for the population component of
   AI economic building scores. Valid caps range from 1 to INT32_MAX.
   INT32_MAX selects stock behaviour. Equal caps share the first owner.
   Conflicts report the effective cap and owner or an earlier native hook.
   Accepted settings are required in multiplayer. */
typedef uint32_t (__stdcall *RONModBaseRequestAiEconomyDivisorV1Fn)(
    uint32_t cap, RONModBaseAiEconomyDivisorClaimV1* claim);

typedef struct RONModBaseAiUnitPlanningLimitsV1 {
    uint32_t base;
    uint32_t per_city_slot;
} RONModBaseAiUnitPlanningLimitsV1;

typedef struct RONModBaseAiUnitPlanningClaimV1 {
    RONModBaseAiUnitPlanningLimitsV1 effective;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseAiUnitPlanningClaimV1;

/* During prepare, request an upper cap for native AI unit planning only:
   base + per_city_slot * max(city slot high-water mark, 1).
   Both terms are in 0..INT32_MAX. The native cap can be lower and the
   host restores it when the planner returns. Equal requests share.
   A conflict reports the earlier owner. Multiplayer-required. */
typedef uint32_t (__stdcall *RONModBaseRequestAiUnitPlanningV1Fn)(
    const RONModBaseAiUnitPlanningLimitsV1* limits, RONModBaseAiUnitPlanningClaimV1* claim);

enum RONModBaseAiTrainingRuleV1 {
    RONMODBASE_AI_TRAINER_COUNT_MULTIPLIER = 0,
    RONMODBASE_AI_TRAINING_BATCH_SIZE = 1
};

typedef struct RONModBaseAiTrainingLimitClaimV1 {
    uint32_t effective;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseAiTrainingLimitClaimV1;

/* During prepare, request an age multiplier for military trainers and docks,
   or a maximum affordable AI training batch size. Values are 1 to 65535.
   Stock uses 1 and 7 respectively. Each rule has independent ownership.
   Equal requests share. Conflicts report the earlier owner or native hook.
   Both rules are multiplayer-required. */
typedef uint32_t (__stdcall *RONModBaseRequestAiTrainingLimitV1Fn)(
    uint32_t rule, uint32_t value, RONModBaseAiTrainingLimitClaimV1* claim);

/* During prepare, filter new native patrol/strafe orders for the requested
   AI fixed-wing type lineage. Aircraft continuations, return orders and
   explicit supported host orders still pass. Different lineages compose.
   The requested lineages enter the multiplayer agreement. */
typedef uint32_t (__stdcall *RONModBaseRequestAiAircraftOrderFilterV1Fn)(
    int32_t aircraft_line, RONModBaseHookConflictV1* conflict);

/* During prepare, prevent adding gather points to the exact building type
   for active AI owners. Different types compose and equal requests share.
   Existing gather points and the native clear operation are unaffected.
   Accepted type IDs enter the multiplayer agreement. */
typedef uint32_t (__stdcall *RONModBaseRequestAiGatherPointFilterV1Fn)(
    int32_t building_type, RONModBaseHookConflictV1* conflict);

/* Local process-lifetime totals for the active shared filter, by owner and exact
   building type. Equal claims count each physical block once. Not reset by new
   worlds/save/load; not synchronized or checkpointed. Call after host startup.
   Returns 1 on success; 0 for inactive/unregistered types or invalid arguments,
   leaving output untouched. output_size must exactly match the V1 structure. */
typedef struct RONModBaseAiGatherPointDiagnosticsV1 {
    uint64_t blocked;
} RONModBaseAiGatherPointDiagnosticsV1;

typedef uint32_t (__stdcall *RONModBaseReadAiGatherPointDiagnosticsV1Fn)(
    int32_t owner, int32_t building_type, RONModBaseAiGatherPointDiagnosticsV1* output,
    uint32_t output_size);

enum RONModBaseAutonomousTargetingRuleV1 {
    RONMODBASE_AUTONOMOUS_TARGETING_SUPPRESS_AI_FIXED_WING = 1
};

/* During prepare, request an autonomous attack-decision rule. The fixed-wing
   rule bypasses Unit::think_attack for actively owned AI fixed-wing units.
   Explicit orders and the other Unit::think branches retain native behavior.
   Equal requests share. The rule is required in multiplayer. */
typedef uint32_t (__stdcall *RONModBaseRequestAutonomousTargetingV1Fn)(
    uint32_t rule, RONModBaseHookConflictV1* conflict);

enum RONModBaseArmyTargetingFlagsV1 {
    RONMODBASE_ARMY_TARGETING_RESERVE_FLANKS = 1
};

typedef struct RONModBaseArmyTargetingSettingsV1 {
    uint32_t radius_tiles;
    uint32_t flags;
} RONModBaseArmyTargetingSettingsV1;

typedef struct RONModBaseArmyTargetingClaimV1 {
    RONModBaseArmyTargetingSettingsV1 effective;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseArmyTargetingClaimV1;

/* During prepare, request weighted target coordination for nearby allied AI
   land armies. The radius is 1 to 4096 map tiles. RESERVE_FLANKS leaves
   every third slot to specialty orders if its AI has three land armies with
   at least 20 units each and the slot itself qualifies. Equal requests share.
   The earlier owner and settings are reported on disagreement. This policy
   changes the simulation and is required in multiplayer. */
typedef uint32_t (__stdcall *RONModBaseRequestArmyTargetingV1Fn)(
    const RONModBaseArmyTargetingSettingsV1* settings, RONModBaseArmyTargetingClaimV1* claim);

typedef struct RONModBaseArmyFlankingSettingsV1 {
    uint32_t cooldown_frames;
    uint32_t defender_radius_tiles;
    uint32_t first_building_type;
    uint32_t weight_count;
    const uint16_t* weights;
    uint32_t fallback_weight;
} RONModBaseArmyFlankingSettingsV1;

typedef struct RONModBaseArmyFlankingClaimV1 {
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseArmyFlankingClaimV1;

/* During prepare, request regional flanking for the same eligible slots as
   RESERVE_FLANKS. Takes precedence over nearby-army coordination for those
   slots. The host copies up to 1024 building weights. A zero weight is
   allowed. The defender radius is 1 to 4096 tiles and the cooldown is
   1 to 864000 simulation frames. Cooldowns are kept with the saved game.
   Equal requests share. Disagreement or a native overlap reports its owner.
   All settings and weights are required in multiplayer. */
typedef uint32_t (__stdcall *RONModBaseRequestArmyFlankingV1Fn)(
    const RONModBaseArmyFlankingSettingsV1* settings, RONModBaseArmyFlankingClaimV1* claim);

enum RONModBaseArmyAdmissionRuleV1 {
    RONMODBASE_ARMY_ADMISSION_EXCLUDE_FIXED_WING = 0,
    RONMODBASE_ARMY_ADMISSION_LOCAL_GATHERING_ONLY = 1
};

typedef struct RONModBaseArmyAdmissionClaimV1 {
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseArmyAdmissionClaimV1;

/* During prepare, request one independent restriction on the native unit
   join path. Equal requests share the hook. An earlier native overlap
   returns its owner. The restrictions are required in multiplayer. */
typedef uint32_t (__stdcall *RONModBaseRequestArmyAdmissionV1Fn)(
    uint32_t rule, RONModBaseArmyAdmissionClaimV1* claim);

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
