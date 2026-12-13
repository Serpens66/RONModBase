#ifndef RONMODBASE_TERRAIN_H
#define RONMODBASE_TERRAIN_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_FAST_MOUNTAIN_PLACEMENT_V1_EXPORT "RoNModBaseRequestFastMountainPlacementV1"
#define RONMODBASE_REQUEST_WIDE_MOUNTAIN_POINT_INDICES_V1_EXPORT "RoNModBaseRequestWideMountainPointIndicesV1"
#define RONMODBASE_REQUEST_TERRAIN_PICKING_V1_EXPORT "RoNModBaseRequestTerrainPickingV1"
#define RONMODBASE_REQUEST_RECTANGULAR_TERRAIN_SURFACE_V1_EXPORT "RoNModBaseRequestRectangularTerrainSurfaceV1"
#define RONMODBASE_REQUEST_TERRAIN_TRANSITION_BUDGET_V1_EXPORT "RoNModBaseRequestTerrainTransitionBudgetV1"
#define RONMODBASE_TERRAIN_TRANSITION_BUDGET_UNKNOWN UINT32_MAX

/* During prepare, request the conservative mountain-placement shortcut.
   The native terrain check still decides placement. The host reserves the
   shortcut and the original code it relies on together, reports an earlier
   conflicting owner, and records successful requests for multiplayer. */
typedef uint32_t (__stdcall *RONModBaseRequestFastMountainPlacementV1Fn)(RONModBaseHookConflictV1* conflict);

/* During prepare, request full indices for mountain geometry in the native
   renderer. The host tracks full indices for near and far faces during
   terrain generation and discards them when native terrain buffers reset.
   Equal requests share one local group. On CONFLICT the optional output
   describes the earlier owner and overlapping site. */
typedef uint32_t (__stdcall *RONModBaseRequestWideMountainPointIndicesV1Fn)(RONModBaseHookConflictV1* conflict);

typedef struct RONModBaseTerrainTransitionBudgetClaimV1 {
    uint32_t limit;
    char owner[64];
} RONModBaseTerrainTransitionBudgetClaimV1;

/* During prepare, request 0 to 65511 existing vertices per terrain transition
   batch before the next patch is skipped. The limit includes the current
   count, so exactly limit vertices still permits one patch. This is local.
   Equal requests share a hook. On OK or CONFLICT, the optional claim gives
   the winning limit and owner. An overlapping native claim reports UNKNOWN. */
typedef uint32_t (__stdcall *RONModBaseRequestTerrainTransitionBudgetV1Fn)(uint32_t limit,
    RONModBaseTerrainTransitionBudgetClaimV1* claim);

/* During prepare, request rectangular bounds for the native full terrain
   normal/tangent build and the world-coordinate samplers. The host checks
   active render buffers before entering the native loops. This local option
   shares one hook group and reports an earlier overlapping owner on CONFLICT. */
typedef uint32_t (__stdcall *RONModBaseRequestRectangularTerrainSurfaceV1Fn)(RONModBaseHookConflictV1* conflict);

/* During prepare, request local mouse-to-terrain projection with separate
   limits for the active world axes and checked rectangular height sampling.
   All callers share one hook group. An overlap returns the earlier owner and
   leaves this group unapplied. The selected coordinates still use the native
   command format. This service does not change the supported generation sizes. */
typedef uint32_t (__stdcall *RONModBaseRequestTerrainPickingV1Fn)(RONModBaseHookConflictV1* conflict);

#endif
