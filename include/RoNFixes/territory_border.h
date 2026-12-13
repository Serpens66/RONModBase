#ifndef RONMODBASE_TERRITORY_BORDER_H
#define RONMODBASE_TERRITORY_BORDER_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_TERRITORY_BORDER_OPACITY_V1_EXPORT "RoNModBaseRequestTerritoryBorderOpacityV1"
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

#endif
