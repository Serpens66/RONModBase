#ifndef RONMODBASE_WORLD_REGION_H
#define RONMODBASE_WORLD_REGION_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_READ_REGION_CLAMP_DIAGNOSTICS_V1_EXPORT "RoNModBaseReadRegionClampDiagnosticsV1"

typedef struct RONModBaseRegionClampDiagnosticsV1 {
    uint64_t count;
    int32_t requested_tile_x;
    int32_t requested_tile_y;
    int32_t effective_tile_x;
    int32_t effective_tile_y;
    int32_t tile_width;
    int32_t tile_height;
    int32_t region;
    uint32_t reserved;
} RONModBaseRegionClampDiagnosticsV1;

/* Process-local count and last clamp. The coordinates and dimensions are
   native TCoords (four tiles per world cell). A zero count means no request
   was clamped. Returns 1 on success, 0 for an invalid pointer or size. */
typedef uint32_t (__stdcall *RONModBaseReadRegionClampDiagnosticsV1Fn)(
    RONModBaseRegionClampDiagnosticsV1* snapshot, uint32_t size);

#endif
