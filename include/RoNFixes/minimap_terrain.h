#ifndef RONMODBASE_MINIMAP_TERRAIN_H
#define RONMODBASE_MINIMAP_TERRAIN_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_READ_LOCAL_SELECTED_BUILDINGS_V1_EXPORT "RoNModBaseReadLocalSelectedBuildingsV1"
#define RONMODBASE_REGISTER_MINIMAP_CONTROL_V1_EXPORT "RoNModBaseRegisterMinimapControlV1"
#define RONMODBASE_REGISTER_MINIMAP_BLIP_FILTER_V1_EXPORT "RoNModBaseRegisterMinimapBlipFilterV1"
#define RONMODBASE_REQUEST_MINIMAP_BLIP_BUDGET_V1_EXPORT "RoNModBaseRequestMinimapBlipBudgetV1"
#define RONMODBASE_REQUEST_MINIMAP_BOX_SELECTION_V1_EXPORT "RoNModBaseRequestMinimapBoxSelectionV1"
#define RONMODBASE_REQUEST_MINIMAP_ZOOM_V1_EXPORT "RoNModBaseRequestMinimapZoomV1"
#define RONMODBASE_REQUEST_MINIMAP_ZOOM_PROJECTION_V1_EXPORT "RoNModBaseRequestMinimapZoomProjectionV1"
#define RONMODBASE_REQUEST_MINIMAP_DRAG_CENTER_V1_EXPORT "RoNModBaseRequestMinimapDragCenterV1"
#define RONMODBASE_REQUEST_MINIMAP_MOUNTAIN_STYLE_V1_EXPORT "RoNModBaseRequestMinimapMountainStyleV1"

enum RONModBaseMinimapBlipCategory {
    RONMODBASE_MINIMAP_BLIP_UNIT = 1,
    RONMODBASE_MINIMAP_BLIP_BUILDING = 2,
    RONMODBASE_MINIMAP_BLIP_RESOURCE = 3
};

typedef struct RONModBaseMinimapBlipV1 {
    uint32_t size;
    uint32_t category;
    int32_t world_x;
    int32_t world_y;
    int32_t shape;
    int32_t layer;
    int32_t unit_line_id;
    uint32_t has_passengers;
} RONModBaseMinimapBlipV1;

typedef struct RONModBaseMinimapBlipFilterV1 {
    uint32_t size;
    void* context;
    uint32_t (__stdcall *hide)(void* context, const RONModBaseMinimapBlipV1* blip);
} RONModBaseMinimapBlipFilterV1;

/* During prepare, register a local filter for the native unit, building/city,
   and resource/ruin marker calls. The host copies the descriptor and keeps the
   context and callback borrowed for the process. During the minimap rebuild,
   returning nonzero hides the marker and stops calling later filters. A zero
   result passes to the next registered filter, or to zoom, budget and native
   drawing. Event storage is borrowed for the synchronous callback. The line
   ID and passenger field are meaningful only on a unit marker. The line ID
   is -1 when unavailable. On a hook overlap the registration is refused and
   the optional output identifies the owner. */
typedef uint32_t (__stdcall *RONModBaseRegisterMinimapBlipFilterV1Fn)(
    const RONModBaseMinimapBlipFilterV1* filter, RONModBaseHookConflictV1* conflict);

typedef struct RONModBaseMinimapControlV1 {
    uint32_t size;
    const wchar_t* name;
    uint32_t name_length;
    void* context;
    const char* (__stdcall *click)(void* context, int32_t direction);
    uint32_t (__stdcall *hide)(void* context, const RONModBaseMinimapBlipV1* blip);
} RONModBaseMinimapControlV1;

/* During prepare, register a local action for an exact custom minimap button
   name (command ID -1). The caller supplies its UI entry. Click receives +1
   for left and -1 for right on the UI thread. Return NULL to pass, or an ASCII
   notification of up to 127 bytes to consume the click and refresh markers.
   An empty string skips the notification. A handled left click plays the
   local game feedback sound. Return storage must remain valid through the UI dispatch. The optional hide callback shares the
   marker filter service. The host copies the name and descriptor and reserves
   all needed hooks as a group. The first owner of a button name wins.
   The optional conflict output names the competing owner. Local only. */
typedef uint32_t (__stdcall *RONModBaseRegisterMinimapControlV1Fn)(
    const RONModBaseMinimapControlV1* control, RONModBaseHookConflictV1* conflict);

typedef struct RONModBaseLocalSelectedBuildingV1 {
    int32_t object_slot;
    uint32_t object_uid;
    uint64_t generation;
    int32_t type_index;
} RONModBaseLocalSelectedBuildingV1;

typedef struct RONModBaseLocalBuildingSelectionV1 {
    uint64_t world_revision;
    int32_t owner;
    uint32_t count;
} RONModBaseLocalBuildingSelectionV1;

/* During a named minimap click callback on the initialized game thread, copy
   locally owned, active buildings in native selection order. Use type_index
   -1 for any building type. Selectable buildings without a tracked generation
   are skipped. The result count is the full number of matches. The buffer
   receives the first capacity matches, allowing a caller to use a fixed
   selection limit. Use NULL with zero capacity to query only the header.
   A zero return leaves caller storage untouched. A nonzero return includes
   an empty selection. Discard retained selections across world revisions.
   Requires the shared object lifetime tracker. The read itself is local. */
typedef uint32_t (__stdcall *RONModBaseReadLocalSelectedBuildingsV1Fn)(int32_t type_index,
    RONModBaseLocalSelectedBuildingV1* buildings, uint32_t capacity,
    RONModBaseLocalBuildingSelectionV1* selection);

typedef struct RONModBaseMinimapBlipBudgetClaimV1 {
    uint32_t vertices_per_layer;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseMinimapBlipBudgetClaimV1;

/* During prepare, request an 8 to 48000 vertex budget per minimap layer,
   divisible by four. The request also raises the early unit and building
   scan cutoffs, sharing the add-blip hook with zoom. The first budget wins.
   An equal request shares it. A differing budget returns the winning value
   and owner. A native overlap reports its hook in hook_conflict. Local only. */
typedef uint32_t (__stdcall *RONModBaseRequestMinimapBlipBudgetV1Fn)(
    uint32_t vertices_per_layer, RONModBaseMinimapBlipBudgetClaimV1* claim);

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

/* During prepare, request local Shift-drag selection and balanced cursor
   hiding during native minimap camera drags. Identical requests share all
   involved sites. An overlap declines the request and reports its owner. */
typedef uint32_t (__stdcall *RONModBaseRequestMinimapBoxSelectionV1Fn)(RONModBaseHookConflictV1* conflict);

#endif
