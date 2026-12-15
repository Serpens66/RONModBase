#ifndef RONMODBASE_WORLD_GENERATION_H
#define RONMODBASE_WORLD_GENERATION_H

#include <RoNFixes/hook_groups.h>
#include <stddef.h>

#define RONMODBASE_REGISTER_WORLD_GENERATOR_V1_EXPORT "RoNModBaseRegisterWorldGeneratorV1"
#define RONMODBASE_REQUEST_LARGE_WORLD_RESOURCE_ASSIGNMENT_V1_EXPORT "RoNModBaseRequestLargeWorldResourceAssignmentV1"
#define RONMODBASE_REQUEST_EDGE_CANAL_GUARD_V1_EXPORT "RoNModBaseRequestEdgeCanalGuardV1"
#define RONMODBASE_REQUEST_GATHER_EDGE_REFRESH_V1_EXPORT "RoNModBaseRequestGatherEdgeRefreshV1"
#define RONMODBASE_REQUEST_GENERATED_GROUND_V1_EXPORT "RoNModBaseRequestGeneratedGroundV1"
#define RONMODBASE_READ_GENERATED_MOUNTAIN_DIAGNOSTICS_V1_EXPORT "RoNModBaseReadGeneratedMountainDiagnosticsV1"
#define RONMODBASE_REQUEST_GENERATED_FOREST_FILTER_V1_EXPORT "RoNModBaseRequestGeneratedForestFilterV1"
#define RONMODBASE_REGISTER_GENERATED_OIL_POLICY_V1_EXPORT "RoNModBaseRegisterGeneratedOilPolicyV1"
#define RONMODBASE_FOREST_FILTER_BYTES 32u
#define RONMODBASE_GENERATED_OIL_LAND 1u
#define RONMODBASE_GENERATED_OIL_PRESENT 2u
#define RONMODBASE_GENERATED_OIL_BLOCKED 4u
#define RONMODBASE_GENERATED_OIL_ROCK_OR_MOUNTAIN 8u /* Rock or mountain (native flags 0x18). */
#define RONMODBASE_GENERATED_OIL_ROUGH 16u        /* Rock, mountain, forest or cliff. */
#define RONMODBASE_GENERATED_GROUND_COAST 1u
#define RONMODBASE_GENERATED_GROUND_RIVER 2u
#define RONMODBASE_GENERATED_GROUND_PRESERVE_BEACH 4u
#define RONMODBASE_GENERATED_GROUND_PRESERVE_FOOTPRINT 8u
#define RONMODBASE_GENERATED_GROUND_PERSIST 16u
#define RONMODBASE_GENERATED_GROUND_CLEAR_HIDDEN_TREES 32u
#define RONMODBASE_GENERATED_GROUND_CLEAR_ORPHANED_FOREST_BLOCKS 64u
#define RONMODBASE_GENERATED_GROUND_CLEAR_ROCK_TREES 128u
#define RONMODBASE_MOUNTAIN_TEXTURE_COUNT 256u

typedef struct RONModBaseMountainRangeCountsV1 {
    uint32_t usable;
    uint32_t forest_marked;
    uint32_t tree_marked;
    uint32_t other_region;
    uint32_t no_rock;
} RONModBaseMountainRangeCountsV1;

typedef struct RONModBaseGeneratedMountainDiagnosticsV1 {
    uint64_t world_serial;
    uint32_t cleared_forest_blocks;
    uint32_t cleared_tree_tiles;
    /* Nearby clear land's planned texture subtype. The last row has no matching subtype. */
    RONModBaseMountainRangeCountsV1 before[RONMODBASE_MOUNTAIN_TEXTURE_COUNT + 1];
    RONModBaseMountainRangeCountsV1 after[RONMODBASE_MOUNTAIN_TEXTURE_COUNT + 1];
} RONModBaseGeneratedMountainDiagnosticsV1;

/* During the active simulation callback, copy the first cleanup report for
   this generated world. Returns one on success or zero without writing. */
typedef uint32_t (__stdcall *RONModBaseReadGeneratedMountainDiagnosticsV1Fn)(
    RONModBaseGeneratedMountainDiagnosticsV1* out, uint32_t size);

typedef struct RONModBaseGatherEdgeRefreshClaimV1 {
    uint32_t interval_frames;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseGatherEdgeRefreshClaimV1;

/* During prepare, request an additive native refresh of gather-edge flags.
   The host runs it before simulation observers on frame zero and multiples
   of the positive interval. Equal requests share one routine. A conflict
   returns the earlier interval and owner or the overlapping native claim.
   This changes gameplay and enters the multiplayer agreement. */
typedef uint32_t (__stdcall *RONModBaseRequestGatherEdgeRefreshV1Fn)(
    uint32_t interval_frames, RONModBaseGatherEdgeRefreshClaimV1* claim);

typedef struct RONModBaseWorldGenerationContextV1 {
    uint32_t size;
    uint32_t width;
    uint32_t height;
    uint32_t players;
    uint32_t random_draw; /* The EE mixed multiply-high draw at [0, INT_MAX). */
    uint32_t fertile_count;
    const wchar_t* tileset;
    uint32_t tileset_length;
} RONModBaseWorldGenerationContextV1;

typedef struct RONModBaseWorldStartV1 {
    int32_t x;
    int32_t y;
} RONModBaseWorldStartV1;

typedef struct RONModBaseWorldGenerationOutputV1 {
    uint32_t size;
    uint32_t cells;
    uint8_t* regions;          /* Row-major, 0 for native water, land IDs 1 through 31. */
    uint8_t* fertile_textures; /* Row-major, all entries below fertile_count. */
    RONModBaseWorldStartV1* starts;
} RONModBaseWorldGenerationOutputV1;

/* Fill every output entry, then return 1 to request publication. Return 0 to
   retain the original generator without advancing its random state.
   Arrays are owned by the host and valid only during the callback.
   The callback runs synchronously on the map-generation thread. */
typedef uint32_t (__stdcall *RONModBaseGenerateWorldV1Fn)(void* user,
    const RONModBaseWorldGenerationContextV1* context, const RONModBaseWorldGenerationOutputV1* output);

typedef struct RONModBaseWorldGeneratorV1 {
    uint32_t size;
    void* user;
    RONModBaseGenerateWorldV1Fn generate;
} RONModBaseWorldGeneratorV1;

/* Register during plugin preparation. The first accepted owner controls the
   New World generator slot. The rule is required for multiplayer. */
typedef uint32_t (__stdcall *RONModBaseRegisterWorldGeneratorV1Fn)(
    const RONModBaseWorldGeneratorV1* generator, RONModBaseHookConflictV1* conflict);

/* During prepare, request one conversion rule. Each rule has a shared group.
   On tiles with valid generated ground, COAST and RIVER choose the biome
   subtype and PRESERVE_BEACH and PRESERVE_FOOTPRINT suppress the native
   subtype rewrite at their respective callers. A miss runs the native path.
   These rules require multiplayer agreement. An overlap reports its earlier
   owner and leaves this rule inactive. PERSIST uses the shared simulation
   save extension and takes effect after native loading. Saved checkpoints
   require compatible tileset data, dimensions and the PERSIST rule.
   CLEAR_HIDDEN_TREES removes tree markers from nonforested generated land
   during map construction. Native terrain and construction blocks are kept.
   CLEAR_ORPHANED_FOREST_BLOCKS clears unmarked blocks recorded as created
   by the native forest writer during generation. CLEAR_ROCK_TREES removes
   forest and tree markers inside generated rock ranges before the first
   simulation step and reruns the native gather-edge marking. */
typedef uint32_t (__stdcall *RONModBaseRequestGeneratedGroundV1Fn)(uint32_t rule,
    RONModBaseHookConflictV1* conflict);

/* For the exact tileset name, mask bit (subtype & 7) in byte (subtype >> 3) removes the forest flag
   from generated land before native forest smoothing. The host copies
   32 bytes during preparation and unions masks from accepted requests.
   No effect without an active generation plan. Required in multiplayer. */
typedef uint32_t (__stdcall *RONModBaseRequestGeneratedForestFilterV1Fn)(
    const wchar_t* name, uint32_t name_length, const uint8_t* subtype_mask, uint32_t bytes,
    RONModBaseHookConflictV1* conflict);

typedef struct RONModBaseGeneratedOilCellV1 {
    uint8_t subtype; /* Generated fertile subtype. */
    uint8_t flags;   /* RONMODBASE_GENERATED_OIL_* flags. */
} RONModBaseGeneratedOilCellV1;

typedef struct RONModBaseGeneratedOilContextV1 {
    uint32_t size;
    uint32_t width;
    uint32_t height;
    uint32_t cell_count;
    const RONModBaseGeneratedOilCellV1* cells; /* Row-major. */
    uint32_t start_count;
    const RONModBaseWorldStartV1* starts;      /* World tile coordinates. */
} RONModBaseGeneratedOilContextV1;

typedef struct RONModBaseGeneratedOilChangeV1 {
    uint32_t cell;
    uint32_t present; /* 0 removes existing oil, 1 adds oil. */
} RONModBaseGeneratedOilChangeV1;

/* Return the number of ordered changes in the borrowed output array. Each cell
   can appear once. Any invalid edit refuses the entire result. Called during
   map generation after terrain transitions and before ordinary resource placement.
   Use deterministic policy logic on the supplied data. */
typedef uint32_t (__stdcall *RONModBaseChooseGeneratedOilV1Fn)(void* user,
    const RONModBaseGeneratedOilContextV1* context, RONModBaseGeneratedOilChangeV1* changes, uint32_t capacity);

typedef struct RONModBaseGeneratedOilPolicyV1 {
    uint32_t size;
    void* user;
    RONModBaseChooseGeneratedOilV1Fn choose;
} RONModBaseGeneratedOilPolicyV1;

/* Register during preparation. The first owner per exact tileset name wins.
   Policies for different names share the host's map generation hook.
   Multiplayer requires agreement. The host copies the descriptor. */
typedef uint32_t (__stdcall *RONModBaseRegisterGeneratedOilPolicyV1Fn)(const wchar_t* name, uint32_t length,
    const RONModBaseGeneratedOilPolicyV1* policy, RONModBaseHookConflictV1* conflict);

/* Call during prepare. Share the native edge-canal guard for Nile Delta, Sea
   Power and East Meets West. The stock operation requires a live square grid
   between 3 and 100 tiles per side. Other grids skip only this operation.
   An overlapping hook refuses all three call sites. The policy changes map
   generation and is included in the required multiplayer agreement. */
/* Skip the regional nearest-start assignment pass on worlds wider than 100 tiles. Multiplayer-required. */
typedef uint32_t (__stdcall *RONModBaseRequestLargeWorldResourceAssignmentV1Fn)(RONModBaseHookConflictV1* conflict);

typedef uint32_t (__stdcall *RONModBaseRequestEdgeCanalGuardV1Fn)(RONModBaseHookConflictV1* conflict);

#endif
