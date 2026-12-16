#ifndef RONMODBASE_MINIMAP_TERRAIN_H
#define RONMODBASE_MINIMAP_TERRAIN_H

#include <RoNFixes/hook_groups.h>
#include <RoNFixes/simulation.h>

#define RONMODBASE_REQUEST_LOCAL_COLORED_PINGS_V1_EXPORT "RoNModBaseRequestLocalColoredPingsV1"
#define RONMODBASE_REPLACE_LOCAL_COLORED_PINGS_V1_EXPORT "RoNModBaseReplaceLocalColoredPingsV1"
#define RONMODBASE_LOCAL_COLORED_PING_MAX 32u
#define RONMODBASE_REGISTER_LOCAL_HUD_TICK_V1_EXPORT "RoNModBaseRegisterLocalHudTickV1"
#define RONMODBASE_READ_LOCAL_MAP_VIEW_V1_EXPORT "RoNModBaseReadLocalMapViewV1"
#define RONMODBASE_FOCUS_LOCAL_MAP_VIEW_V1_EXPORT "RoNModBaseFocusLocalMapViewV1"
#define RONMODBASE_READ_LOCAL_MAP_FOG_V1_EXPORT "RoNModBaseReadLocalMapFogV1"
#define RONMODBASE_READ_LOCAL_MAP_TERRAIN_V1_EXPORT "RoNModBaseReadLocalMapTerrainV1"
#define RONMODBASE_REGISTER_MAP_TARGET_INPUT_V1_EXPORT "RoNModBaseRegisterMapTargetInputV1"
#define RONMODBASE_REGISTER_MAP_TARGET_INPUT_V2_EXPORT "RoNModBaseRegisterMapTargetInputV2"
#define RONMODBASE_FIND_LOCAL_BUILDING_NEAR_V1_EXPORT "RoNModBaseFindLocalBuildingNearV1"
#define RONMODBASE_READ_LOCAL_SELECTED_BUILDINGS_V1_EXPORT "RoNModBaseReadLocalSelectedBuildingsV1"
#define RONMODBASE_READ_LOCAL_BUILDING_GARRISON_V1_EXPORT "RoNModBaseReadLocalBuildingGarrisonV1"
#define RONMODBASE_READ_LOCAL_SELECTED_UNITS_V1_EXPORT "RoNModBaseReadLocalSelectedUnitsV1"
#define RONMODBASE_REGISTER_FLOATING_MINIMAP_CONTROL_V1_EXPORT "RoNModBaseRegisterFloatingMinimapControlV1"
#define RONMODBASE_REGISTER_MINIMAP_CONTROL_V1_EXPORT "RoNModBaseRegisterMinimapControlV1"
#define RONMODBASE_REGISTER_MINIMAP_BLIP_FILTER_V1_EXPORT "RoNModBaseRegisterMinimapBlipFilterV1"
#define RONMODBASE_REGISTER_MINIMAP_MARKER_OBSERVER_V1_EXPORT "RoNModBaseRegisterMinimapMarkerObserverV1"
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

enum RONModBaseMinimapMarkerStage {
    RONMODBASE_MINIMAP_MARKER_BEGIN = 1,
    RONMODBASE_MINIMAP_MARKER_POINT = 2,
    RONMODBASE_MINIMAP_MARKER_END = 3
};

typedef struct RONModBaseMinimapMarkerEventV1 {
    uint32_t size;
    uint32_t stage;
    uint64_t world_revision;
    int32_t player;
    uint32_t rebuilt_layers; /* END only. Each bit identifies a regenerated layer. Zero discards the pass. */
    RONModBaseMinimapBlipV1 marker; /* POINT only. */
    uint32_t rgb; /* POINT only. R | G << 8 | B << 16. */
    uint32_t outline_rgb;
} RONModBaseMinimapMarkerEventV1;

typedef struct RONModBaseMinimapMarkerObserverV1 {
    uint32_t size;
    void* context;
    void (__stdcall *observe)(void* context, const RONModBaseMinimapMarkerEventV1* event);
} RONModBaseMinimapMarkerObserverV1;

/* During prepare, register a local observer of markers emitted by the
   active player's native minimap. It receives the ten shared category call
   sites after native visibility selection and before renderer-only filters.
   Events are borrowed and arrive synchronously in BEGIN, POINT*, END order.
   Apply buffered points only to the layers confirmed at END. Cleared layers
   can have no points. Keep untouched layers for the same player and revision.
   The native minimap's scan limits still apply. The observer cannot veto. */
typedef uint32_t (__stdcall *RONModBaseRegisterMinimapMarkerObserverV1Fn)(
    const RONModBaseMinimapMarkerObserverV1* observer, RONModBaseHookConflictV1* conflict);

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

/* Same descriptor and click rules as RegisterMinimapControlV1. Also routes an
   custom button drawn outside the pane over the world view when the normal
   mouse lookup would pick the active main map. Native buttons, modal windows
   and mouse captures keep their normal priority.
   The extra routing sites are reserved together with the ordinary control. */
typedef RONModBaseRegisterMinimapControlV1Fn RONModBaseRegisterFloatingMinimapControlV1Fn;

enum RONModBaseMapTargetSurface {
    RONMODBASE_MAP_TARGET_MAIN = 1,
    RONMODBASE_MAP_TARGET_MINIMAP = 2
};

typedef struct RONModBaseMapTargetInputV1 {
    uint32_t size;
    uint32_t surface;
    int32_t world_x;
    int32_t world_y;
} RONModBaseMapTargetInputV1;

typedef struct RONModBaseMapTargetListenerV1 {
    uint32_t size;
    void* context;
    const char* (__stdcall *target)(void* context, const RONModBaseMapTargetInputV1* input);
} RONModBaseMapTargetListenerV1;

/* During prepare, register for right-button releases on the main map or
   minimap after native mouse capture cleanup. Native options targeting and
   right-click deselection retain priority. The borrowed input provides the
   projected terrain point. Earlier listeners run first. Return NULL to pass,
   or an ASCII message of up to 127 bytes to consume this gesture only.
   An empty response consumes without showing text. A native hook conflict
   rejects the whole registration and reports the earlier owner. Local only. */
typedef uint32_t (__stdcall *RONModBaseRegisterMapTargetInputV1Fn)(
    const RONModBaseMapTargetListenerV1* listener, RONModBaseHookConflictV1* conflict);

enum RONModBaseMapTargetAnchorV2 {
    RONMODBASE_MAP_TARGET_PROJECTED = 0,
    RONMODBASE_MAP_TARGET_NATIVE_POSITION = 1,
    RONMODBASE_MAP_TARGET_NATIVE_OBJECT = 2,
    RONMODBASE_MAP_TARGET_UNAVAILABLE = 3,
};

enum RONModBaseMapTargetCaptureV2 {
    RONMODBASE_MAP_CAPTURE_SELECTION = 1,
    RONMODBASE_MAP_CAPTURE_WITHOUT_GROUP = 2,
    RONMODBASE_MAP_CAPTURE_SELECTION_FOLLOWUPS = 4,
};

typedef struct RONModBaseMapTargetInputV2 {
    uint32_t size;
    uint32_t surface;
    int32_t world_x;
    int32_t world_y;
    uint32_t anchor_kind;
    int32_t anchor_x;
    int32_t anchor_y;
    int32_t target_owner;
    int32_t target_slot;
    uint32_t target_uid;
    uint64_t target_generation;
    uint64_t world_revision;
} RONModBaseMapTargetInputV2;

typedef struct RONModBaseMapTargetListenerV2 {
    uint32_t size;
    void* context;
    uint32_t (__stdcall *arm)(void* context, const RONModBaseMapTargetInputV1* projected);
    const char* (__stdcall *target)(void* context, const RONModBaseMapTargetInputV2* input);
} RONModBaseMapTargetListenerV2;

/* Prepare only. Return SELECTION from arm to accept one gesture, optionally
   with WITHOUT_GROUP or SELECTION_FOLLOWUPS. An armed main-map
   click can use the native command's point or live object anchor. Optional
   follow-ups are limited to that same native click and its current group.
   An armed drag or minimap release uses the projected point. Earlier V1 and
   V2 listeners retain priority. arm may update local listener state. target runs once
   after native classification and may queue a checked order. Object fields
   apply only to NATIVE_OBJECT. A zero generation means native identity was
   checked locally without a lifetime record. UNAVAILABLE must not be used as
   an anchor. The view is borrowed for the callback. The gestures are local.
   The shared lifetime backend contributes to the simulation checksum, so
   successful registration marks the plugin required for multiplayer.
   Consumers own the network classification of orders they submit. */
typedef uint32_t (__stdcall *RONModBaseRegisterMapTargetInputV2Fn)(
    const RONModBaseMapTargetListenerV2* listener, RONModBaseHookConflictV1* conflict);

typedef struct RONModBaseLocalHudTickV1 {
    uint32_t size;
    int32_t graphic_tick;
} RONModBaseLocalHudTickV1;

/* During the local map render on the initialized game thread, including when
   rendering a paused match. The graphic tick can repeat or go backwards.
   Local selection and owned resident reads are available. Return NULL to
   suppress output or a NUL-terminated ASCII message of at most 127 bytes.
   Use plugin-owned storage valid when the host reads it after the callback. */
typedef const char* (__stdcall *RONModBaseLocalHudTickV1Fn)(void* context, const RONModBaseLocalHudTickV1* event);

typedef struct RONModBaseLocalHudListenerV1 {
    uint32_t size;
    void* context;
    RONModBaseLocalHudTickV1Fn tick;
} RONModBaseLocalHudListenerV1;

/* Register during plugin preparation. Subscribers share the host render hook.
   An incompatible prior claim is returned with its owner. Local only. */
typedef uint32_t (__stdcall *RONModBaseRegisterLocalHudTickV1Fn)(
    const RONModBaseLocalHudListenerV1* listener, RONModBaseHookConflictV1* conflict);

typedef struct RONModBaseLocalMapViewV1 {
    uint64_t world_revision;
    int32_t width_cells;
    int32_t height_cells;
    int32_t view_left_x;
    int32_t view_top_y;
    int32_t view_right_x;
    int32_t view_bottom_y;
} RONModBaseLocalMapViewV1;

enum RONModBaseLocalMapViewResult {
    RONMODBASE_LOCAL_MAP_VIEW_OK = 0,
    RONMODBASE_LOCAL_MAP_VIEW_UNAVAILABLE = 1,
    RONMODBASE_LOCAL_MAP_VIEW_INVALID_TARGET = 2,
    RONMODBASE_LOCAL_MAP_VIEW_BUSY = 3
};

/* Only during a registered local HUD callback. Read the main view's two
   projected corners in native world units. Output is unchanged on failure.
   Focus moves the main view to an in-world point in that same revision.
   The first accepted request wins for the current callback pass. Native
   minimap drag, box selection and camera locks take priority. */
typedef uint32_t (__stdcall *RONModBaseReadLocalMapViewV1Fn)(
    RONModBaseLocalMapViewV1* view, uint32_t size);
typedef uint32_t (__stdcall *RONModBaseFocusLocalMapViewV1Fn)(
    uint64_t world_revision, int32_t x, int32_t y);

typedef struct RONModBaseMapRectV1 {
    uint32_t x;
    uint32_t y;
    uint32_t width;
    uint32_t height;
} RONModBaseMapRectV1;
typedef RONModBaseMapRectV1 RONModBaseFogRectV1;

enum RONModBaseLocalFogLevel {
    RONMODBASE_LOCAL_FOG_UNKNOWN = 0,
    RONMODBASE_LOCAL_FOG_TERRITORY = 1,
    RONMODBASE_LOCAL_FOG_EXPLORED = 2,
    RONMODBASE_LOCAL_FOG_VISIBLE = 3
};

#define RONMODBASE_LOCAL_FOG_MAX_SAMPLES_V1 8192u

/* During the local HUD callback, read the current seat's fog for a rectangle
   in fog-grid coordinates (two samples per world cell on either axis). Uses
   the same visibility decisions as the native minimap. Supply a rectangle in
   the current world revision and a row-major buffer of width * height bytes.
   Request at most RONMODBASE_LOCAL_FOG_MAX_SAMPLES_V1 samples at once.
   Uses RONModBaseLocalMapViewResult. On failure leaves output unchanged. */
typedef uint32_t (__stdcall *RONModBaseReadLocalMapFogV1Fn)(
    uint64_t world_revision, const RONModBaseFogRectV1* rect, uint8_t* levels, uint32_t capacity);

enum RONModBaseMapGround {
    RONMODBASE_MAP_GROUND_UNKNOWN = 0,
    RONMODBASE_MAP_GROUND_PLAINS = 1,
    RONMODBASE_MAP_GROUND_FOREST = 2,
    RONMODBASE_MAP_GROUND_MOUNTAIN = 3,
    RONMODBASE_MAP_GROUND_SHALLOW = 4,
    RONMODBASE_MAP_GROUND_OCEAN = 5,
    RONMODBASE_MAP_GROUND_COASTAL_OCEAN = 6
};

typedef struct RONModBaseLocalMapCellV1 {
    uint32_t border_rgb; /* R | G << 8 | B << 16. Meaningful only with a border owner. */
    uint8_t ground;
    uint8_t fog;
    int8_t border_owner; /* -1 when no owner is visible through the native border rule. */
    uint8_t reserved;
} RONModBaseLocalMapCellV1;

#define RONMODBASE_LOCAL_TERRAIN_MAX_CELLS_V1 (RONMODBASE_LOCAL_FOG_MAX_SAMPLES_V1 / 4u)

/* During the local HUD callback, read a bounded rectangle in world cells.
   The fog value is the best visibility across the four native fog samples.
   Unknown cells contain neither ground nor ownership. Forest is sampled
   only in current sight. Owned borders use the stock visibility rule and
   the current team palette. Results are row-major. Uses the same revision,
   capacity, failure and local-scope contract as the fog reader. */
typedef uint32_t (__stdcall *RONModBaseReadLocalMapTerrainV1Fn)(
    uint64_t world_revision, const RONModBaseMapRectV1* rect, RONModBaseLocalMapCellV1* cells, uint32_t capacity);

typedef struct RONModBaseLocalColoredPingV1 {
    int32_t x;
    int32_t y;
    uint32_t rgb; /* R | G << 8 | B << 16 */
} RONModBaseLocalColoredPingV1;

/* During prepare, request the shared hooks for local colored map pings. */
typedef uint32_t (__stdcall *RONModBaseRequestLocalColoredPingsV1Fn)(RONModBaseHookConflictV1* conflict);

/* During local input, HUD or order-turn callbacks. Replace the host's colored
   preview with up to 32 world-space pings for the current local player.
   Pass count zero to clear the preview. Ordinary native pings keep their
   own behavior and color. Returns 1 when the requested preview is published
   in full. This call does not send a network message. */
typedef uint32_t (__stdcall *RONModBaseReplaceLocalColoredPingsV1Fn)(
    const RONModBaseLocalColoredPingV1* points, uint32_t count);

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

/* During a named minimap click, map target or local HUD tick callback, copy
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

typedef struct RONModBaseLocalGarrisonOccupantV1 {
    RONModBaseGarrisonOccupantV1 occupant;
    uint32_t has_orders;
} RONModBaseLocalGarrisonOccupantV1;

/* During the same local callbacks as ReadLocalSelectedBuildingsV1. Read direct
   occupants of an active local building with a current world and generation.
   Uses ReadGarrisonV1 result codes and count/buffer convention. The table can
   include allied occupants. has_orders reflects the native order list. */
typedef uint32_t (__stdcall *RONModBaseReadLocalBuildingGarrisonV1Fn)(
    const RONModBaseLocalBuildingSelectionV1* origin, const RONModBaseLocalSelectedBuildingV1* building,
    RONModBaseLocalGarrisonOccupantV1* occupants, uint32_t capacity, uint32_t* count);

typedef RONModBaseLocalBuildingSelectionV1 RONModBaseLocalUnitSelectionV1;

typedef struct RONModBaseLocalSelectedUnitV1 {
    int32_t object_slot;
    uint32_t object_uid;
    uint64_t generation;
    int32_t type_index;
    int32_t domain;
    uint32_t contained;
} RONModBaseLocalSelectedUnitV1;

/* Same snapshot, capacity, local callback and untouched-on-failure contract
   as the building selection query. Includes active owned units confirmed by
   both native tables with their registered generation, domain and containment.
   Use -1 for any unit type. Local only. */
typedef uint32_t (__stdcall *RONModBaseReadLocalSelectedUnitsV1Fn)(int32_t type_index,
    RONModBaseLocalSelectedUnitV1* units, uint32_t capacity, RONModBaseLocalUnitSelectionV1* selection);

/* Within the same kind of local callback, find a tracked building owned by
   the same player in the same world as a previously captured selection.
   Distance is Manhattan distance in world units, inclusive of the maximum.
   The lowest native slot wins a tie. Use type_index -1 for any building.
   A zero return leaves the result untouched. */
typedef uint32_t (__stdcall *RONModBaseFindLocalBuildingNearV1Fn)(int32_t type_index,
    int32_t world_x, int32_t world_y, uint32_t maximum_distance,
    const RONModBaseLocalBuildingSelectionV1* origin, RONModBaseLocalSelectedBuildingV1* building);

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
