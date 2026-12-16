#ifndef RONMODBASE_TERRITORY_BORDER_H
#define RONMODBASE_TERRITORY_BORDER_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_TERRITORY_BORDER_OPACITY_V1_EXPORT "RoNModBaseRequestTerritoryBorderOpacityV1"
#define RONMODBASE_REQUEST_TERRITORY_BORDER_WIDTH_V1_EXPORT "RoNModBaseRequestTerritoryBorderWidthV1"

typedef struct RONModBaseTerritoryBorderWidthClaimV1 {
    float multiplier; /* Zero when an earlier physical hook owns the readers. */
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseTerritoryBorderWidthClaimV1;

/* During prepare, request a finite positive multiplier for the native positive
   breadth of regular and animated territory borders. The first accepted value
   wins; equal values share both readers. 1.0 reserves the unmodified readers.
   Native basis, field edits, rebuild flags, saves and territory simulation are
   unchanged. Zero/negative/nonfinite native bases keep their original value.
   Local presentation only; no multiplayer match or checkpoint is required.
   On OK/CONFLICT the claim reports the accepted multiplier and owner. A
   physical overlap reports multiplier zero and its owner/site. Invalid
   multipliers return REFUSED; calls outside prepare return UNAVAILABLE. */
typedef uint32_t (__stdcall *RONModBaseRequestTerritoryBorderWidthV1Fn)(
    float multiplier, RONModBaseTerritoryBorderWidthClaimV1* claim);
#define RONMODBASE_REQUEST_WIDE_BORDER_CLEANUP_V1_EXPORT "RoNModBaseRequestWideBorderCleanupV1"
#define RONMODBASE_REQUEST_WIDE_BORDER_CACHE_V1_EXPORT "RoNModBaseRequestWideBorderCacheV1"
#define RONMODBASE_REQUEST_WIDE_BORDER_MORPH_V1_EXPORT "RoNModBaseRequestWideBorderMorphV1"
#define RONMODBASE_REQUEST_WIDE_BORDER_GEOMETRY_V1_EXPORT "RoNModBaseRequestWideBorderGeometryV1"
#define RONMODBASE_TERRITORY_BORDER_OPACITY_UNKNOWN UINT32_MAX

typedef struct RONModBaseTerritoryBorderOpacityClaimV1 {
    uint32_t opacity;
    char owner[64];
} RONModBaseTerritoryBorderOpacityClaimV1;

/* During prepare, request an opacity from 0 to 255 for the main color of
   regular territory border strips. Native visibility, ocean-end opacity and
   morph strips keep their existing behavior. This is a local graphics option.
   The first accepted value wins and equal requests share the same patch.
   On OK or CONFLICT, the optional claim describes the value and first owner.
   An overlapping native claim reports UNKNOWN and the owner of the site. */
typedef uint32_t (__stdcall *RONModBaseRequestTerritoryBorderOpacityV1Fn)(uint32_t opacity,
    RONModBaseTerritoryBorderOpacityClaimV1* claim);

/* During prepare, request full-width raster indices for recycling temporary
   territory border nodes. Equal requests share three local hooks and an
   original entry guard.
   An overlapping claim returns CONFLICT and identifies the earlier owner
   when conflict is supplied. */
typedef uint32_t (__stdcall *RONModBaseRequestWideBorderCleanupV1Fn)(RONModBaseHookConflictV1* conflict);

/* During prepare, request full coordinates for regular territory border
   splines when a map dimension reaches 256 tiles. The host checks that both
   dimensions fit within 511 tiles. Height uses the active native height grid.
   Owner, visibility and cap masks at the ends use full coordinates when the
   active border raster covers both map dimensions. This is a local graphics
   option. Equal requests share one hook group. An overlapping claim returns CONFLICT
   and identifies the earlier owner when conflict is supplied. */
typedef uint32_t (__stdcall *RONModBaseRequestWideBorderGeometryV1Fn)(RONModBaseHookConflictV1* conflict);

/* During prepare, request an ownership render cache that covers rectangular
   worlds and stores full raster indices. Territory simulation and the network
   inventory follow their existing contracts. With the native byte-pair
   animation, a transition that can emit corners above 255 is shown immediately.
   The wide morph service enables those animations. Equal requests share one hook
   group. An overlapping claim identifies the earlier owner on CONFLICT. */
typedef uint32_t (__stdcall *RONModBaseRequestWideBorderCacheV1Fn)(RONModBaseHookConflictV1* conflict);

/* During prepare, request full coordinates for animated border transitions.
   RONModBase reserves the transition path and any of its shared prerequisites
   that are still missing as one group. Existing accepted requests are reused.
   This local option covers active render grids up to 511 tiles per axis.
   Earlier overlapping claims are reported on CONFLICT. */
typedef uint32_t (__stdcall *RONModBaseRequestWideBorderMorphV1Fn)(RONModBaseHookConflictV1* conflict);

#endif
