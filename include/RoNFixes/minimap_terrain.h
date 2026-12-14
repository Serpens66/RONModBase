#ifndef RONMODBASE_MINIMAP_TERRAIN_H
#define RONMODBASE_MINIMAP_TERRAIN_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_MINIMAP_ZOOM_V1_EXPORT "RoNModBaseRequestMinimapZoomV1"
#define RONMODBASE_REQUEST_MINIMAP_ZOOM_PROJECTION_V1_EXPORT "RoNModBaseRequestMinimapZoomProjectionV1"
#define RONMODBASE_REQUEST_MINIMAP_DRAG_CENTER_V1_EXPORT "RoNModBaseRequestMinimapDragCenterV1"
#define RONMODBASE_REQUEST_MINIMAP_MOUNTAIN_STYLE_V1_EXPORT "RoNModBaseRequestMinimapMountainStyleV1"

enum RONModBaseMinimapMountainStyle {
    RONMODBASE_MINIMAP_MOUNTAINS_FLAT = 1
};

/* During prepare, request flat mountain rendering for the minimap background.
   The main terrain view uses its usual renderer. Equal requests share a
   local patch. An overlapping claim returns CONFLICT and identifies the
   earlier owner if conflict is provided. */
typedef uint32_t (__stdcall *RONModBaseRequestMinimapMountainStyleV1Fn)(uint32_t style,
    RONModBaseHookConflictV1* conflict);

/* During prepare, request local view-box centering during periodic minimap
   drags. Identical requests share the render-loop call. On overlap the
   optional conflict output identifies its earlier owner. The immediate click
   handler and the shared simulation remain under native control. */
typedef uint32_t (__stdcall *RONModBaseRequestMinimapDragCenterV1Fn)(RONModBaseHookConflictV1* conflict);

/* During prepare, request local screen-to-world conversion for the active
   minimap when its camera distance is below its stock distance at the current
   level. The game still computes pixel acceptance and the draw coordinates.
   Equal requests share both sites. On overlap the optional conflict output
   identifies the earlier owner and the entire request is declined. */
typedef uint32_t (__stdcall *RONModBaseRequestMinimapZoomProjectionV1Fn)(RONModBaseHookConflictV1* conflict);

typedef struct RONModBaseMinimapZoomClaimV1 {
    uint32_t maximum_zoom;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseMinimapZoomClaimV1;

/* During prepare, request local wheel zoom with maximum 2, 4 or 8. The first
   accepted limit wins. An equal request shares the group. When an earlier
   request chose a different limit, the output reports its limit and plugin.
   For an overlapping hook, maximum_zoom is zero and hook_conflict identifies
   its site and owner. No zoom path is reserved after a refused request. */
typedef uint32_t (__stdcall *RONModBaseRequestMinimapZoomV1Fn)(uint32_t maximum_zoom, RONModBaseMinimapZoomClaimV1* claim);

#endif
