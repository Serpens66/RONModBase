#ifndef RONMODBASE_MINIMAP_TERRAIN_H
#define RONMODBASE_MINIMAP_TERRAIN_H

#include <RoNFixes/hook_groups.h>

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

#endif
