[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# Native hooks and build changes

## Ownership and dependencies

Check installed SDK features, the host's hook plans, and the relevant consumer plans before adding a site. Send a private plugin hook through the [plugin host](../include/RoNFixes/plugins.h). A shared site has one adapter owned by RONModBase or one designated plugin. Other consumers use its versioned service. Keep consumer-specific policy and configuration with the consumer. Declare hard dependencies and test the mod with those dependencies alone.

A call through a live function entry accepts the detours at that entry. A consumer that reads code, relies on a pristine span, or jumps into a continuation also has a byte compatibility requirement. Document such reads separately from writes. Review both when a new hook overlaps either kind of dependency. The host's current registry covers its own installed hooks. A shared site needs a defined callback contract, including thread, order, nesting, state, failure, and how the original result and any replacement compose.

## Build-specific evidence

Complete the feature-specific vanilla audit before choosing a site or changing the native behavior. Trace relevant original callers, branches, inputs, outputs, side effects, lifetime and cleanup. Record module SHA-256, machine and CodeView GUID plus Age, the resolved RVA, expected live bytes and relocation treatment, and which original instructions run before or after the callback. Distinguish a function entry from a call instruction. Document incoming edges, continuation, calling convention, register and flag assumptions, stack and object lifetime. Keep raw research and game files outside the public repository.

Compute addresses as loaded module base plus audited RVA. Use fixed RVAs on an identified build and compare the actual live bytes. This path requires no runtime pattern scan. Unknown builds remain ineligible. For a build update, verify the new module identity and repeat the feature-specific audit. A signature can locate a candidate for review. Independently confirm control flow, boundaries, ABI, data layouts, and derived targets before admitting that build. Revalidate the actual pinned hook backend when it changes.

## Install, observe and remove

Prepare the complete startup plan and validate the full guarded intervals. On overlap, startup fails with both owners and the overlapping half-open span. Immediately before activation the host compares live bytes again. It checks the generated patch's destination, padding and continuation, and records the actual displaced byte range. If activation fails, the host rolls back unpublished changes and verifies restoration. Startup fails before the game's entry point is released.

Keep published hooks, enabling state and trampolines valid for process lifetime. Disable behavior logically through the adapter. A quiescent DLL unload is a separate audited case. The host retains a reference to the DLL until clean group removal. On a foreign overwrite it leaves the observed bytes alone and retains the reference. Byte patches submitted through the group SDK use the same ownership, live-byte and lifetime rules. The host restores each touched page's protection and verifies the applied or restored bytes.

Resolve `RoNModBaseQueryNativeHooksV1` from the already loaded host using the [C header](../include/RoNFixes/native_hooks.h). Query a loaded module base and a half-open RVA range. The copied records include the owner, feature, type, guarded range and displaced range. The hook list is a point-in-time snapshot. An empty result gives no claim about hooks installed outside the host. An undersized buffer reports how many entries the query found. A retry takes a fresh snapshot.

`RoNModBaseCheckNativeHooksV1` compares saved patch bytes against live spans. It returns a mismatch count and logs each newly observed disagreement. When mod observation is active and a context hook publishes an entry, the automatic check runs before context Pre callbacks. Use the explicit check independently when observation is disabled or an observation hook can no longer be reached. The check is read-only.

Some host plans also reserve original bytes that an optimization depends on or bypasses. Queries report these ranges as `RONMODBASE_HOOK_GUARD` with zero displaced bytes. They participate in ownership and integrity checks. Activation and removal leave those bytes in place.

## World generator

[Register a producer](../include/RoNFixes/world_generation.h) during plugin preparation. The host offers the New World generator slot after native map and region cleanup. One owner is selected by plugin priority. The producer receives the active tileset, dimensions, player count and a tentative game RNG draw. It fills host-owned arrays for regions, fertile textures and player starts. The host validates the layout, commits one RNG draw on success and applies textures during native terrain generation. A refused layout leaves the RNG and cleared map available to the original generator. The accepted owner enters the multiplayer inventory. The current generator requires the verified mixed multiply-high integer mapping.

[Request a generated-ground rule](../include/RoNFixes/world_generation.h) during plugin preparation to use the published biome grid in coastal land conversion, riverbank updates, the beach conversion pass or object-footprint updates. Each rule reserves a separate native hook group and has its own multiplayer inventory entry. Equivalent requests share the same hooks. On a conflict, the earlier owner is reported. The grid belongs to the current world and is cleared on wipe or initialization. Without an active biome entry the rule uses the original terrain subtype.

The `PERSIST` rule uses the shared simulation save and checksum hooks. The versioned host record contains the tileset name, subtype count, dimensions and biome grid. The reader validates the record and binds it to the loaded world before returning from the shared load wrapper. A legacy save without the record uses native fallbacks. Terrain transitions built inside the native load retain their initial overlays. Mods that use a saved biome grid must agree on this rule and the tileset data.

[Request a generated forest filter](../include/RoNFixes/world_generation.h) during plugin preparation. Each request supplies an exact tileset name and a 256-bit mask of fertile subtype indices. The host unions masks for the same tileset, copies the mask before returning, changes only the forest flag on planned land, then forwards the original smoothing call. Without an active generation plan the call stays native. An overlapping native claim reports its earlier owner. The accepted requests enter the multiplayer inventory because native smoothing can draw from the shared RNG.

The `CLEAR_HIDDEN_TREES` generated-ground rule is optional. It uses native world setters to clear hidden tree cells on generated land after terrain transitions and again after the engine adjusts blocking, before native region construction. Native structural and construction blocks are kept. The later hook has its own reservation. If the site is already owned, the host reports the owner and leaves the rule disabled. The rule enters the multiplayer inventory because it changes pathing.

The [gather-edge refresh request](../include/RoNFixes/world_generation.h) adds native gather-access marks at a fixed simulation-frame interval. It uses the shared simulation frame dispatcher and runs before plugin frame observers. Equal intervals share the rule. A conflicting interval or native reservation reports the earlier owner. The rule enters the multiplayer agreement.

The `CLEAR_ORPHANED_FOREST_BLOCKS` rule observes the shared native block setter during generation. It records free cells that the native forest writer blocks. Other writes through the setter cancel the attribution. The host clears surviving orphaned blocks on open generated land after terrain transitions and before resources are placed. An earlier owner of the setter or the guarded forest call can prevent activation. This rule enters the multiplayer inventory.

[Register a generated oil policy](../include/RoNFixes/world_generation.h) during plugin preparation. Priority selects the first policy for each exact tileset name. Conflicting requests return that owner. The shared map-generation adapter provides a read-only snapshot of subtypes, oil, coarse terrain, blocked path cells and the accepted player starts after native terrain transitions. The host validates the complete ordered list before forwarding edits to the native oil writer. No matching policy or generation plan leaves native oil placement in place. The selected owner enters the multiplayer inventory.

## Terrain blend rules

[Request a shared terrain blend rule](../include/RoNFixes/terrain.h) during plugin preparation. `COAST_ANY_FERTILE` allows transitions between coastal tiles and every fertile subtype and preserves the engine's directional results. The engine also uses those results during terrain validation, so an accepted request enters the multiplayer inventory. Equal requests share one group. An overlapping claim returns the earlier owner.

The named neighbor rule in the same header registers an exact tileset name during preparation. It expands same-category matches and chooses a fertile terrain overlay from the active world when a suitable neighbor exists. Other names use their existing paths. All registered names share the compatibility and overlay hooks, and accepted names are included in the multiplayer fingerprint.

## Minimap marker budget

Call `RoNModBaseRequestMinimapBlipBudgetV1` from [minimap_terrain.h](../include/RoNFixes/minimap_terrain.h) during plugin preparation. A request sets the local vertex budget for each of the five marker layers and raises three stock scan cutoffs as one group. Zoom can share the same native marker entry in either registration order. Equal limits share the accepted setting. A competing limit returns the winning value and plugin. An overlapping native claim reports its owner and leaves the requesting group inactive.

## Minimap marker filters

During plugin preparation, use `RoNModBaseRegisterMinimapBlipFilterV1` from [minimap_terrain.h](../include/RoNFixes/minimap_terrain.h). The renderer calls the registered filters in plugin load order for each of the ten native unit, building/city and resource/ruin marker sources. Each event supplies its category, world coordinates, native shape and layer. Unit markers also carry a line ID when available and a passenger flag. A filter may hide the marker locally. The first veto stops callbacks for that marker. A marker that passes can still be clipped by the shared zoom and vertex budget. Hook reservation is atomic and reports earlier owners.

Register an exact custom minimap button through `RoNModBaseRegisterMinimapControlV1` in the same header. The host routes left and right clicks by button name and reports the earlier owner on a competing name. A control can register a marker filter in the same transaction. Returning a notification consumes the click and rebuilds the marker buffers. Returning null passes the click to the game. The mod provides the XML button and any assets.

## Embark search radius

Call `RoNModBaseRequestEmbarkSearchRadiusV1` from [shared_fixes.h](../include/RoNFixes/shared_fixes.h) during preparation. The first accepted floor reserves the native pre-cast room check for land units that turn into transports. A larger `UNIT_BOARD_DISTANCE` from the active rules remains effective. Equal requests share a reservation. A different value or overlapping hook reports the earlier owner. The host includes the accepted floor in the multiplayer inventory.

Use `RoNModBaseRequestEmbarkRetryV1` from the same header to request a cooldown of 1–32 simulation frames after a failed room check. It shares the native adapter with the floor and has its own first-owner claim. The host reserves the object-lifetime and save adapters along with the retry policy. A refusal leaves any accepted radius floor active. The cooldown enters the multiplayer inventory. Extended saves preserve outstanding failures and their object identities. Older saves without a lifetime checkpoint use the native search each time.

## Building training outcomes

[Subscribe during preparation](../include/RoNFixes/buildings.h) to receive the outcome of each native building training call. The event includes the source building's identity and position, the requested unit type, the original return value and the unit slot when known. A unit that remains garrisoned can still be a successful result. A discard is identified from the original death branch after an exit attempt. The entry and discard sites form one optional reservation. Observers share that reservation and run in plugin priority order after the original trainer returns. Local messages follow the first valid text for the owning console. An earlier native reservation reports its owner.

## Airbase aircraft roster

[Request the local aircraft roster](../include/RoNFixes/shared_fixes.h) during preparation. The shared filter keeps only aircraft. A nonzero aircraft type can use the third row as a display-only replacement while no helicopters occupy it. The first accepted nonzero type owns that row. The service reports the owning plugin on a disagreement, and the aircraft-only filter can still be requested separately. The chosen type must have a stable icon identity across upgrades. This service leaves simulation and multiplayer agreement unchanged.

## Building garrison types

[Request a garrison rule](../include/RoNFixes/shared_fixes.h) during preparation for an exact building type and movement domain. Equal requests share one reservation. A different behavior returns the accepted owner, and an overlapping native reservation reports its owner. An allowance for ground or sea units at an Airbase also reserves its aircraft-only exit order. The original owner, capacity and command checks still apply. The effective rule enters the multiplayer agreement.

## Unit exit placement

[Request a fallback radius](../include/RoNFixes/shared_fixes.h) during plugin preparation. The host claims the last native placement search along each of three unit exit paths together. The original search runs first. On failure, a positive radius requests a deterministic search of the active terrain grid. The search prefers clear land, retains separate sea and air rules and leaves the native failure and output coordinates if no candidate qualifies. Zero reserves the original calls without overwriting them. Equal radii share the reservation. A different radius or another native reservation reports the earlier owner. The effective radius enters multiplayer agreement.

## Unit soft collision

Use `RoNModBaseRequestUnitSoftCollisionV1` from [shared_fixes.h](../include/RoNFixes/shared_fixes.h) during preparation. The host can reserve the native same-group relationship or enable the same-owner relationship. This only changes eligibility for the existing soft collision branch. The native action, saved search, order and blocker checks still run. Equal requests share one reservation. A different relationship or overlapping native claim reports its owner. The effective relationship enters multiplayer agreement.

## Commerce rate ceiling

Call `RoNModBaseRequestCommerceRateCeilingV1` from [shared_fixes.h](../include/RoNFixes/shared_fixes.h) during preparation. The host claims the nine native calculation, interest and display instructions together. The first accepted ceiling wins and enters the required multiplayer inventory. Equal requests share it. A competing value or already owned native instruction is reported to the requesting mod. Keep commerce technology tiers in the additive XML layer.

## AI spy production ratio

During preparation, call `RoNModBaseRequestAiSpyProductionRatioV1` from [shared_fixes.h](../include/RoNFixes/shared_fixes.h). The setting changes the native comparison between combat strength and the combined count of existing and queued spies. The first accepted value wins. Mods that request the same value share the decision site. A competing value returns its owner. An overlapping native reservation reports its hook rather than accepting a partial rule. The host includes the accepted ratio in the required multiplayer inventory.

## Tree variant profiles

Call `RoNModBaseRegisterTreeVariantsV1` from [tree_visuals.h](../include/RoNFixes/tree_visuals.h) during plugin preparation. A profile identifies an exact tileset name and up to 32 non-overlapping fertile terrain subtype ranges. Each range names the donor tileset. The host copies these inputs. The first accepted profile for a tileset owns that name, and a competing registration reports the owner. The host reserves the shared renderer and lifecycle hooks as one group. An unresolved donor or an unlisted subtype uses the active tileset’s trees. This service is local to each peer’s renderer.

## Smoke trail underlay guard

[Request the shared guard](../include/RoNFixes/terrain.h) during plugin preparation. It skips submissions above 8,000 vertices through the native empty-batch branch and preserves the geometry for later draw passes. This local guard shares one group across plugins. An overlapping claim returns the earlier owner.

## Replay command handlers

Use [the C SDK](../include/RoNFixes/replay_commands.h) to register a replay command during plugin preparation. A command kind belongs to one plugin. The owner can register several versions. Plugin priority governs the first claim. On conflict, the result names the earlier owner, so the submitting plugin can keep its independent features enabled.

Register after the plugin's other required groups have been accepted. The first accepted request reserves the host’s shared decoder and replay reader together. Check `replay_archive` after startup for the effective status. The host resolves the gameplay inventory from the active profile and includes accepted kinds and versions in the owning plugin's gameplay fingerprint. The validator must be pure. The execution callback receives the native seat and stamp only for commands declared by an admitted replay. Format 4 also requires `mod_observation` for the file-read checks. Live command emission and network forwarding use separate contracts.

## Priority and optional hook groups

Set per-plugin priorities in the profile. Use the DLL's descriptor ID, without the file extension.

```ini
[plugin_priority]
my_map_tools=20
my_camera=10
```

Higher signed integer values prepare, start and register context callbacks first. The default is zero. Ties keep the existing discovery order. An entry does not enable a plugin. Preserve the order required by declared dependencies. The effective order of network-required plugins is part of the multiplayer fingerprint.

An opt-in plugin exports `RoNModBasePrepareHookGroupsV1` from the [hook group SDK](../include/RoNFixes/hook_groups.h). Submit the hooks and byte patches needed by one feature together. The host checks both kinds against earlier accepted spans. On overlap the call returns the candidate index and the earlier owner's plugin, feature, site and span. The plugin can report the feature unavailable and still submit independent groups. A late submission receives the same conflict information for installed sites. Multiple independent late groups can coexist on one image, and one removal rolls back all the plugin's groups on that image. The host validates live bytes and prepares every accepted startup group before activating any of them.

A legacy `submit_hook` remains strict. If a legacy plugin and an optional group need the same site, give the legacy plugin the earlier position so the optional plugin can respond to its claim. Separate priority is still needed for mutually exclusive behavior, while shared behavior should go through the owning adapter's service.

Use [the shared fix API](../include/RoNFixes/shared_fixes.h) to request a host-owned engine correction during prepare. Requests for the same fix use one patch group. The command UID fix preserves the full 16-bit creation identifier in four receive paths. The mining fix uses the native nearest-geography search at both cached-index reads. Mods requesting these fixes declare the effective features as network-required.

`RONMODBASE_FIX_CLAMPED_REGION_LOOKUP` clamps the two tile coordinates to the live map bounds before the original region lookup. Split-tile selection and the signed region result stay native. A missing grid returns the engine's unassigned region value, zero. Mods requesting this fix declare it network-required.

The same header exposes `RoNModBaseRequestTerritoryBudgetV1`. The first accepted block budget is applied to both native comparisons. Later requests can share that value or receive a conflict and its reserved value. The host includes the effective budget in each successful requester's multiplayer fingerprint. The native unlimited full rebuild continues to use its original sentinel.

The [main path search SDK](../include/RoNFixes/path_search_budget.h) accepts fixed block and tile limits or one shared frame quota. Either earlier fixed claim prevents a quota. A quota prevents both fixed classes. Equal quotas share one native group, and conflicts report the earlier policy owner or overlapping hook. The quota counts only admitted native simulation work on the game thread. The host claims the necessary A*, command, frame, script and recovery adapters together. Its versioned record carries spent grants through recovery. Effective requests enter the multiplayer agreement.

The same path search header exposes a per-frame caravan road budget. It tracks completed candidate work on all native exits, keeps the configured minimum per search and uses the existing simulation work and recovery adapters. Identical policies share one group. An earlier budget or native hook claim is reported. The caravan rule is independent of the block/tile path policy, road publication and road heuristics. The effective allowance and minimum enter the multiplayer agreement.

The path search header also exposes a separate continuation policy for caravan unit work. It accepts a per-frame attempt limit and an optional number of tracked deferred trees with expiry. A caravan already holding a native search tree can continue when the tracking slots are full. The host observes native tree cleanup, tracks only live caravan slots, and checkpoints the attempt count. The first accepted policy wins and equal requests share one native group. The effective terms enter the multiplayer agreement.

The [shared fix SDK](../include/RoNFixes/shared_fixes.h) accepts boat collision rules keyed by native type or family. The earliest matching rule preserves or skips detection initiated by that sea unit. Equal requests share a reservation, and competing behavior for the same selector reports its earlier owner. Rules, priorities and their order enter the multiplayer agreement.

Use the [river search SDK](../include/RoNFixes/river_search.h) to request a work budget per native river list. The host installs the budget and the native output-buffer guards together. Equal requests share one implementation. On a conflict, the API reports the accepted budget and owner or the plugin that owns the overlapping site. The host records the budget in the multiplayer fingerprint. Mods can read the latest list’s work and exits on the game thread.

The [world coordinate SDK](../include/RoNFixes/world_coordinates.h) accepts minimum sizes for the signed native lookup table. Accepted requests share the rules rebuild, and the largest accepted floor enters the multiplayer agreement. The loaded rules can still require a larger table. The game-thread query reports the actual live capacity. Mods that depend on a larger extent should query it before admitting a world. Invalid rules or an allocation failure keep the old table and enter the native rules error path.

Use the [integer random range SDK](../include/RoNFixes/random_ranges.h) to request a process-wide mapping of the engine’s integer draws. The mixed multiply-high mapping orders the signed bounds, preserves native seed advancement and supports the full signed range. Equal requests share two byte guards. An earlier overlapping claim takes precedence and is reported to the requester. The mapping enters the multiplayer agreement. This behavior was verified against Capablemite’s New Worlds z38 release.

Use the [territory border opacity service](../include/RoNFixes/territory_border.h) to request the main alpha of regular territory border strips. The first accepted value wins and subsequent callers receive that value and its owner. An overlapping native claim reports its owner. The [minimap terrain service](../include/RoNFixes/minimap_terrain.h) can replace the minimap background’s 3D mountain pass with the native flat mountain renderer. Equal requests share one patch, and an earlier overlapping claim is reported. The same header exposes a shared request for held minimap dragging. It centers the current visible region under the pointer and leaves the separate button-down path intact. Equal requests share one hook, and an earlier overlapping claim is reported. All three are local settings. The behaviors come from Capablemite’s New Worlds z38 release.

`RoNModBaseRequestMinimapZoomProjectionV1` in the same header is a local service for mods that move the minimap camera closer than its native distance. It supplies coordinates from the active rendered projection to both the getter and the direct camera path. The game retains its own pixel acceptance, draw point and synchronized command forwarding. An overlapping claim declines both sites and identifies the earlier owner.

`RoNModBaseRequestMinimapZoomV1` in the same header requests local wheel zoom up to 2×, 4× or 8×. During prepare the first accepted limit wins. The resulting wheel, camera, layer, marker and picking adapters are shared. A conflicting limit reports the effective limit and requesting plugin. An overlapping native claim reports its owner and declines the complete zoom request. The independent projection adapter can be shared with a zoom request already accepted during preparation.

`RoNModBaseRequestMinimapBoxSelectionV1` in the same header requests local Shift-drag unit selection and cursor handling for ordinary minimap camera drags. Active scenario selection restrictions and target modes keep their native input. Minimap zoom and box selection share one reinitialization hook in either preparation order. A claim that conflicts with an earlier native owner declines the whole request and identifies the owner.

The [territory border SDK](../include/RoNFixes/territory_border.h) also shares the z38 correction for recycling temporary border nodes in rasters with more than 65,536 cells. The host claims both index writes, the cleanup reader and the original cleanup entry as a group. An overlapping native claim reports the earlier owner. The option is local.

Mods can also request full-width coordinates for regular territory-border splines through the same SDK. RONModBase shares the vertex, walk and spline hooks between callers. It restores the source coordinates of each drawn point and uses the native height sampler when the active grid covers the point. The same source coordinates feed the native owner, visibility and cap checks at the ends when the active border raster covers the map. Earlier overlapping claims are reported. This local option covers regular strips. Morph animation has a separate data path.

The territory-border SDK also accepts a shared cache request. The host sizes the local raster for both dimensions and preserves full raster indices during ownership staging and transition processing. Animation still uses the native byte coordinates and remains available where all corners fit. Other ownership changes appear immediately in the regular display. The first overlapping claim blocks the complete request and reports its owner.

The wide morph request extends transition queues, control points, alignment, interpolation and mask cleanup together. It reuses active cache, strip geometry, node recycling and rectangular terrain services. Any missing prerequisites are reserved with the morph group. A refused request preserves every previously accepted service. The option remains local.

The [terrain SDK](../include/RoNFixes/terrain.h) shares New Worlds z38's mountain-placement optimization and terrain-transition batch limit. Mountain placement reserves the shortcut and the original distance dependencies together, keeps native terrain validation, and enters the multiplayer agreement. The local transition limit is inclusive and the first value wins. Repeating it shares the render hook. A conflicting request receives the earlier owner and, when available, the accepted limit.

The terrain SDK also provides a local correction for rectangular terrain grids. It uses independent width and height in the native normal/tangent build and validates live buffers before the native build or world-coordinate lookup. Callers share one group and receive the earlier owner on an overlap.

`RoNModBaseRequestPathSearchBudgetV1` in [path_search_budget.h](../include/RoNFixes/path_search_budget.h) accepts fixed work limits for the main block and tile searches during plugin preparation. Each class can be claimed independently. An identical request shares the existing limit, while a different value returns the current owner. Mods can retry a two-class request for the remaining class alone. The shared hook leaves unit, river and caravan budgets in their own native paths. The selected values are required multiplayer configuration.

`RoNModBaseRequestPathTreeCacheV1` in [path_tree_cache.h](../include/RoNFixes/path_tree_cache.h) enables a shared index for native main, caravan and river search trees. Request it during plugin preparation. The host reserves the lookup, insertion and cleanup hooks as one group and reports the earlier owner on an overlap. The original routines still mutate the tree. The index is populated from a known-empty tree, reads the live tombstone and parent, and releases entries before the engine recycles nodes. If a tree is untracked, evicted or over the memory budget, the engine traverses it normally. `RoNModBaseReadPathTreeCacheStatsV1` returns copied diagnostics. The option participates in multiplayer agreement pending cross-client verification.

The separate `RoNModBaseRequestTerrainPickingV1` in [terrain.h](../include/RoNFixes/terrain.h) adapts mouse-to-world projection to the two live map axes and checks the four native height samples for each candidate. Call it during plugin preparation. Multiple requests share the same water, land and ray-intersection hooks. If an earlier owner overlaps any of the guarded sites, the whole request reports `CONFLICT` and other hook groups can continue. This local input service preserves the native probe order and water intersection. Its positive land bound is at least the stock 140-tile bound and reaches 512 tiles on a 495-tile axis.

The same SDK shares the local wide mountain point index adapter. Its startup plan claims the writers, reader and native cleanup points together. The adapter retains the exact wide values separately from native 16-bit faces and validates the associated point array before use. This covers the renderer behavior of Capablemite’s New Worlds z38.

Use [the XML path subscription](../include/RoNFixes/xml_paths.h) to offer a path for a native XML read. The host calls subscribers in plugin priority order after native content resolution and before the locale probe. The first accepted path is copied by the host. Later subscribers see its plugin ID and path and can skip their conflicting contribution. Requests with no accepted path use the engine's resolution. Additive rule fragments use this same adapter. A provider of gameplay XML must include its effective content in the multiplayer agreement, including any locale-suffixed files the engine can select.

Use the [tooltip value SDK](Dynamic_Tooltips.md) to fill native `$NUMBERn` and `$STRINGn` positions for a building or wonder help key. An occupied position reports the provider's plugin ID. During prepare a plugin can explicitly replace that provider with `force`. Tooltip providers affect local presentation.

`RoNModBaseClaimXmlPathsV1` reserves an entire set of exact XML paths during preparation. A conflicting claim reports the candidate and the earlier owner and leaves the rest of the submitted set free. Static reservations take precedence over dynamic subscriptions. The host holds the claimed source files read-only, records the logical paths and content digests for multiplayer, and loads the exact claimed file without the native language suffix. A leading `./` remains part of the logical key. This allows different rules for map generation and editor paths that otherwise resolve to the same stock filename.

Use the [city capture SDK](../include/RoNFixes/city_capture.h) to check a proposed city transfer or observe a completed one. The callback data contains players, their city and object indices, decoded coordinates, and the transfer source. The first veto in plugin priority order wins. The shared adapter installs the required combat, scenario and spell refusal paths together. Observer-only subscriptions require just the success adapter. Veto providers are included in multiplayer agreement. The building room query reports the stock building range as available, full, or unknown. It neither reserves memory nor classifies an unaudited layout.

`RoNModBaseSubscribeCityCaptureRefusalV1` observes the winning veto before the transfer or spell follows its native rejection path. The event names the deciding plugin and the receiving player. The host displays the first valid message for that player locally. This subscription adds no native patch and may coexist with other capture policies.

`RoNModBaseRequestCityCaptureSpellNamesV1` reserves the two local message lookups for Assimilate and Bribe together. The adapter resolves the name from the target owner's city list and gives the original formatter its active city entry. When the entry cannot be resolved, native spell execution continues without formatting that local message. This request is independent of veto policy and may vary locally.

The [building SDK](../include/RoNFixes/buildings.h) reports completed buildings and walls after the native activation returns. It includes the owner, object slot and creation identifier, actual type, native coordinates and whether the completion came from work, a scenario script or the hurry command. The first-work site check has its own subscription. A policy can request one native retry with slot `-1` for gather codes 9–13. A separate observer sees the original, retry and effective codes. Policy providers are included in multiplayer agreement.

`RoNModBaseSubscribeConstructionDiagnosticV1` in [buildings.h](../include/RoNFixes/buildings.h) observes first-work rejections after any construction policy has selected and run a retry. The event includes the original, retry and effective results. Local mines can supply a read-only mountain and mining-list snapshot. The observer shares the construction-site check with policy providers and may emit a local message. Observer registration does not change the required gameplay inventory.

`RoNModBaseSubscribePlacementCheckV1` in [buildings.h](../include/RoNFixes/buildings.h) observes native tile and territory refusals for the local player. The tile path reports the confirmed blocking slot when the engine looked up an object. The territory path reports its native code and footprint breakdown before later rules decide the final outcome. The sources can be requested independently, and an earlier physical reservation is returned to the subscriber. All observers receive the event. The first valid local notification in priority order is displayed.

`RoNModBaseSubscribeConstructionWorkV1` exposes each eligible worker's proposed contribution before the engine validates the site and applies native progress rules. The event includes copied site and worker identities. The first positive replacement different from the native amount wins. Later providers see the owner and effective amount, and observers receive the final argument. Replacement policies are network-required. Observe-only subscriptions can remain local.

`RoNModBaseQueryBuildingCityV1` returns the owning player's current city slot for a verified building identity during a simulation callback. It returns `-1` for an unassigned building, a standalone wall or an unavailable identity.

Use the [economy SDK](../include/RoNFixes/economy.h) to share the native per-city and per-oil-well income contributions and individual production queue work. The native income calculation runs before replacement. The queue retains its native limits and completion logic. The first valid change in plugin priority order wins. Later providers and observers receive the owner and effective values. The host checks and reserves all new hook sites for a subscription together. Providers of replacement policies enter the multiplayer inventory.

[Command package observation](../include/RoNFixes/command_packages.h) shares the game’s package executor among mods. The before callback sees the native payload before decoding. The after callback receives the original frame, stamp, player and entry length after normal delivery. Each callback runs on the calling thread in plugin priority order. The observation includes immediate execution and carries no simulation admission guarantee. A feature can reserve up to 64 dependent hooks in the game executable in the same request. The host either reserves them and subscribes the observer or returns the conflict with the earlier owner. A shared package hook is reported at index equal to the companion count.

The [simulation SDK](../include/RoNFixes/simulation.h) delivers the synchronized frame counter before gameplay work and after any native restore. The territory query copies primary region, terrain and ownership for the world grid and the active city slots of the eight player lists. The query is available only in the frame callback. Features using these events to change gameplay must declare a network requirement and define how their state is recovered after load or rejoin.

`RoNModBaseReadSimulationUnitsV1` copies active units from the eight regular player lists during that same callback. The snapshot contains owner, slot, unsigned native UID, type and decoded world position. It reports whether each position lies outside the half-open native world bounds. The caller can request only outside units, query the count first, or copy all matches. Observation uses the existing frame adapter and can run locally.

`RoNModBaseReadRegionClampDiagnosticsV1` from [world_region.h](../include/RoNFixes/world_region.h) reads the process-local count and last completed clamp from the existing region-lookup adapter. It copies the requested and effective tile coordinates, map dimensions in tiles and native region result. In-bounds requests and unavailable grids leave the snapshot alone. The observer is local. The fix that changes the lookup result remains multiplayer-required.

`RoNModBaseQueueSimulationMessageV1` from [simulation.h](../include/RoNFixes/simulation.h) accepts a short copied message during a simulation-frame callback. The host displays accepted messages locally after callback dispatch, in submission order, for the current console player. The local queue has eight entries per dispatch and shares the existing frame adapter.

`RoNModBaseSubscribeSimulationRulesV1` reserves the frame, construction, economy and optional saved-state hooks as one request. A native overlap reports the earlier owner and site. For saved state, the host uses named versioned records in a block after the native save data. It validates all participants before restoration. An older save without the block rewinds the stream and resets subscribers. The host clears state at live world close, fingerprints the state schema and mixes the serialized contents into the native multiplayer checksum. Restore callbacks must apply a validated record or reset, and write callbacks must be deterministic and side-effect free. Saved replays require the same effective mod configuration.

## SDK compatibility and verification

Preserve existing exports, layouts, conventions, lifetimes, return meanings, defaults, side effects, and persisted formats when extending the SDK. Review multiplayer requirements for each plugin, feature, and option. Shared simulation, shared data and shared networking behavior require matching content. Treat uncertain effects as required until verified. Prefer existing events over polling. Keep dormant hook paths cheap and dispatch callbacks outside registry locks. Check the original path, repeat use, rollback, and combination with other adapters. Exercise public behavior with synthetic Win32 fixtures and record separate game evidence for actual native contracts. [Validation](Validation.md#english)

## Sources of the operating rules

- The Stronghold mod workspace supplied the audit-first, build identity and process-lifetime patch rules.
- Ensrick and the APIShared maintainers and contributors supplied the single-owner model for native sites, callback pairing, declaration of dependencies, and immutable snapshots. [APIShared revision 8a720701ab72285ad60425e317b13156815ccf18](https://github.com/SHCDE-APIShared/APIShared/tree/8a720701ab72285ad60425e317b13156815ccf18)
- Rawra and the Script Extender contributors supplied examples of shared native detours, target resolution and event dispatch. The reviewed fork was revision `3c1455ecbdc97dabe75bfc05e1d0ddbe1bfa07ff`. [Script Extender upstream](https://gitlab.com/rawra-stronghold-crusader/shcde-script-extender)

---

<a name="deutsch"></a>

# Native Hooks und Buildwechsel


Das [SDK für die Hauptpfadsuche](../include/RoNFixes/path_search_budget.h) akzeptiert feste Block- und Tile-Grenzen oder ein gemeinsames Simulationskontingent. Ein früherer Anspruch auf eine feste Grenze verhindert das gesamte Kontingent. Ein früher angenommenes Kontingent reserviert beide Klassen. Identische Anforderungen teilen eine Hook-Gruppe. Bei einem Konflikt meldet der Host den früheren Anspruch oder die überlappende Stelle. Ein versionierter Save-Datensatz bewahrt verbrauchte Zuschläge für den Wiederanlauf. Die wirksamen Anforderungen gehören zum Multiplayer-Abgleich.

## Zuständigkeit und Adressen

Prüfe zuerst die vorhandenen SDK-Dienste und Hook-Pläne. Ein einzelner Mod reicht seinen Hook beim Host ein. Bei gemeinsamem Bedarf bekommt die Stelle einen Besitzer, dessen versionierter Dienst Aufrufreihenfolge, Thread, Zustand und Fehlerverhalten regelt. Die einzelnen Mods behalten ihre Fachlogik und deklarieren ihre Abhängigkeiten. Ein Aufruf über den Live-Einstieg akzeptiert dort installierte Detours. Wer Originalbytes prüft oder in eine Fortsetzung springt, dokumentiert die erwartete Bytespanne als zusätzliche Abhängigkeit.

Schließe vor der Wahl einer Stelle den featurebezogenen Vanilla-Audit ab. Erfasse Modul-Hash, Machine, CodeView-GUID und Age, RVA und Live-Bytewache, Relokationen, alle relevanten Kontrollflusskanten, Fortsetzung, Aufrufkonvention, Stack, Register, Flags und Zustandslebensdauer. Feste RVAs sind nach vollständiger Buildprüfung zulässig. Adresse = geladene Modulbasis + RVA. Der bekannte Build braucht keinen Pattern-Scan. Unbekannte Builds bleiben gesperrt. Eine Signatur kann Kandidaten für spätere Audits liefern. Sie ersetzt die Prüfung von Kontrollfluss, ABI und Datenlayout nicht.

## Installation und Integrität

Der Host prüft alle geschützten Spannen, bevor er die Start-Hooks veröffentlicht. Ein Konflikt verhindert die Freigabe des Spiels und benennt beide Besitzer und die überlappende Spanne. Direkt vor Aktivierung vergleicht der Host die Live-Bytes erneut. Nach Aktivierung prüft er Sprungziel, Füllbytes und Fortsetzung und erfasst die tatsächlich verdrängte Spanne.

Veröffentlichte Hooks und Trampoline bleiben bis Prozessende gültig. Einstellungen schalten ihr Verhalten logisch um. Physische Rücknahme ist auf fehlgeschlagene Installation vor Veröffentlichung und auditierte, ruhende DLL-Entladepfade beschränkt. Der Host hält die DLL bis zur erfolgreichen Rücknahme. Bei fremder Änderung verweigert er die Rücknahme, behält die Referenz und protokolliert den Befund. Direkte Byte-Patches über das Gruppen-SDK folgen denselben Regeln für Zuständigkeit, Live-Bytes und Lebensdauer. Der Host stellt den ursprünglichen Schutz jeder betroffenen Seite wieder her und prüft das Ergebnis.

Die [Win32-Abfragen](../include/RoNFixes/native_hooks.h) liefern eine kopierte Liste nach Modulbasis und halb offener RVA-Spanne und prüfen gespeicherte Patchbytes gegen den laufenden Prozess. Die Integritätsprüfung meldet neue Befunde und schreibt keinen Code. Sie läuft auch beim Eintritt in einen erreichbaren Kontext-Hook vor den Pre-Callbacks, wenn die Mod-Beobachtung aktiv ist. Ist die Beobachtung ausgeschaltet oder der Hook unerreichbar, kann die Prüfung separat aufgerufen werden. Die Liste enthält die vom Host verwalteten Hooks.

## PrioritÃ¤t und optionale Hook-Gruppen

Die Sektion `[plugin_priority]` im Profil ordnet DLLs anhand ihrer Plugin-ID ohne Dateiendung. Bei `my_map_tools=20` und `my_camera=10` läuft `my_map_tools` zuerst durch Vorbereitung, Start und Registrierung von Kontext-Callbacks. Die Priorität ist eine vorzeichenbehaftete Ganzzahl mit Standardwert null. Gleichstände behalten die bisherige Reihenfolge. Der Eintrag aktiviert kein Plugin. Die Reihenfolge muss deklarierte Abhängigkeiten einhalten. Die wirksame Reihenfolge der netzwerkpflichtigen Plugins geht in den Multiplayer-Fingerabdruck ein.

Ein Plugin kann `RoNModBasePrepareHookGroupsV1` aus dem [Hook-Gruppen-SDK](../include/RoNFixes/hook_groups.h) exportieren. Es reicht die Hooks und Byte-Patches eines Features gemeinsam ein. Bei einer Überlappung meldet der Host den Index des betroffenen Eintrags, den früheren Besitzer, dessen Feature, Stelle und Spanne. Das Plugin kann das betroffene Feature daraufhin als nicht verfügbar melden und unabhängige Gruppen einreichen. Eine späte Einreichung erhält dieselben Angaben für installierte Stellen. Vor der Aktivierung prüft der Host die Live-Bytes und bereitet alle angenommenen Startgruppen vor.

Über [die Schnittstelle für gemeinsame Fixes](../include/RoNFixes/shared_fixes.h) können Mods in `prepare` eine vom Host verwaltete Spielkorrektur anfordern. Anfragen für denselben Fix verwenden eine gemeinsame Patchgruppe. Die Korrektur der Befehlskennung erhält in vier Empfangspfaden die vollen 16 Bit der Erzeugungskennung. Die Minenkorrektur verwendet beim Lesen beider zwischengespeicherter Indizes die native Umgebungssuche. Anfragende Mods melden die wirksamen Features als mehrspielerpflichtig.

`RONMODBASE_FIX_CLAMPED_REGION_LOOKUP` begrenzt beide Tile-Koordinaten auf die aktuelle Karte und ruft die native Regionsabfrage auf. Die Engine entscheidet weiterhin über die Region geteilter Tiles und den vorzeichenbehafteten Rückgabewert. Ohne gespeichertes Kartenraster liefert der Adapter die unzugewiesene Regionsnummer null. Anfragende Mods melden den Fix als mehrspielerpflichtig.

`RoNModBaseRequestTerritoryBudgetV1` aus demselben Header reserviert einen gemeinsamen Wert für beide Vergleiche der laufenden Gebietsberechnung. Spätere Mods teilen denselben Wert oder erhalten einen Konflikt mitsamt dem reservierten Wert. RONModBase nimmt den wirksamen Wert für jeden erfolgreichen Anfrager in den Multiplayer-Fingerabdruck auf. Der vollständige native Neuaufbau verwendet weiterhin seinen unbegrenzten Modus.

Über das [SDK für die Flusssuche](../include/RoNFixes/river_search.h) können Mods ein Arbeitsbudget pro nativer Flussliste anfordern. RONModBase reserviert das Budget und die Schutzstellen für die Pfadausgabe gemeinsam. Gleiche Anfragen teilen einen Eingriff. Bei einem Konflikt meldet die API den reservierten Wert und seinen Besitzer oder das Plugin an der überlappenden Hook-Stelle. Der wirksame Wert geht in den Multiplayer-Abgleich ein. Auf dem Spielthread können Mods Arbeit und Abbrüche der letzten Flussliste abfragen.

Über das [SDK für ganzzahlige Zufallsbereiche](../include/RoNFixes/random_ranges.h) lässt sich eine Abbildung für alle ganzzahligen Ziehungen der Engine reservieren. Sie sortiert die vorzeichenbehafteten Grenzen, erhält die native Fortschreibung des Seeds und unterstützt den gesamten 32-Bit-Intervallbereich. Gleiche Anfragen teilen zwei Byte-Eingriffe. Bei Überschneidung hat die frühere Reservierung Vorrang und wird dem anfragenden Mod gemeldet. Die Abbildung geht in den Multiplayer-Abgleich ein. Als Vergleich diente Capablemites New-Worlds-Release z38.

Der [Dienst für Gebietsgrenzen](../include/RoNFixes/territory_border.h) nimmt Anfragen für die Deckkraft regulärer Grenzstreifen an. Der erste Wert gewinnt. Nachfolgende Verbraucher erhalten Wert und Besitzer. Der [Minimap-Dienst](../include/RoNFixes/minimap_terrain.h) ersetzt auf Wunsch den 3D-Bergdurchlauf des Hintergrunds durch die native Farbfläche. Gleiche Anfragen teilen den Eingriff. Bei einer Überlappung melden beide Dienste den früheren Besitzer. Über denselben Header können Mods den gemeinsamen Dienst zum Zentrieren beim Ziehen auf der Minikarte anfordern. Er richtet den sichtbaren Kartenausschnitt beim Ziehen auf den Zeiger aus. Der Klick beim Drücken läuft weiter über seinen eigenen Spieleinstieg. Gleiche Anfragen teilen einen Hook, bei einer Überlappung wird der frühere Besitzer gemeldet. Die drei lokalen Einstellungen stammen aus Capablemites New-Worlds-Release z38.

`RoNModBaseRequestMinimapZoomProjectionV1` im selben Header ist ein lokaler Dienst für Mods, die die Minikartenkamera näher heranzoomen. Getter und direkter Kamerapfad lesen Weltkoordinaten aus der gezeichneten Projektion. Pixelprüfung, Draw-Punkt und synchronisierte Befehlsweitergabe laufen weiter über das Spiel. Bei einer Überlappung lehnt der Host beide Stellen ab und meldet den früheren Besitzer.

`RoNModBaseRequestMinimapZoomV1` im selben Header fordert optional lokalen Mausrad-Zoom bis 2×, 4× oder 8× an. Die erste angenommene Obergrenze gewinnt. Verbraucher teilen die Eingriffe für Mausrad, Kamera, Darstellung und Klickprojektion. Bei einer abweichenden Grenze meldet der Host die wirksame Grenze und den früheren Verbraucher. Bei einer überlappenden Hook-Stelle meldet er deren Besitzer und lehnt die gesamte Zoom-Anfrage ab. Der Projektionsdienst lässt sich auch unabhängig anfordern und von einer Zoom-Anfrage mitnutzen.

`RoNModBaseRequestMinimapBoxSelectionV1` im selben Header fordert lokale Einheitenauswahl per Umschalt-Ziehen und die Cursorbehandlung bei normalen Minikarten-Kameradrags an. Zielsuchmodi und Szenario-Sperren behalten ihren nativen Eingabepfad. Minikarten-Zoom und Auswahlbox teilen den Eingriff zur Neuinitialisierung in beiden Ladereihenfolgen. Bei einer Überschneidung wird die gesamte Anfrage abgelehnt und der frühere Besitzer gemeldet.

Über das [Koordinaten-SDK](../include/RoNFixes/world_coordinates.h) können Mods Mindestgrößen für beide Seiten der vorzeichenbehafteten Lookup-Tabelle anfordern. RONModBase bündelt den Regel-Neuaufbau. Der größte akzeptierte Mindestwert geht in den Multiplayer-Abgleich ein. Die geladenen Regeln können weiterhin eine größere Tabelle verlangen. Die Abfrage auf dem Spielthread meldet die tatsächlich verfügbare Kapazität. Mods mit größeren Welten prüfen diesen Wert vor der Freigabe ihrer Welt. Bei ungültigen Regeln oder fehlendem Speicher bleibt die alte Tabelle erhalten und die Regeln nehmen den nativen Fehlerpfad.

Über das [Grenz-SDK](../include/RoNFixes/territory_border.h) können Mods auch die lokale z38-Korrektur für das Aufräumen temporärer Grenzknoten in Rastern über 65.536 Zellen anfordern. RONModBase reserviert beide Schreibstellen, den Leser und den unveränderten Einstieg der Aufräumroutine gemeinsam. Bei einem Konflikt meldet die API den früheren Besitzer.

Über dasselbe SDK können Mods vollständige Koordinaten für reguläre Grenzstreifen anfordern. RONModBase bündelt die Hooks für Vertex, Kontur und Spline. Es stellt für jeden gezeichneten Punkt seine ursprünglichen Koordinaten wieder her und liest die Höhe aus dem nativen Raster, sofern dieses den Punkt abdeckt. Wenn das aktive Grenzraster beide Kartendimensionen abdeckt, erhalten die nativen Besitz-, Sicht- und Maskenprüfungen an den Enden dieselben vollständigen Koordinaten. Überschneidungen melden den früheren Besitzer. Die Grafikoption gilt lokal für reguläre Grenzstreifen. Animierte Grenzübergänge verwenden einen eigenen Datenpfad.

Das SDK nimmt auch eine gemeinsame Anfrage für den lokalen Grenzcache an. RONModBase berücksichtigt beide Kartenseiten bei der Rastergröße und erhält die vollen Rasterindizes beim Vormerken von Besitzwechseln. Die native Animation bleibt verfügbar, wo alle Ecken als Byte darstellbar sind. Weitere Besitzwechsel erscheinen sofort in der regulären Darstellung. Bei einer Überschneidung wird die vollständige Anfrage zurückgewiesen und der frühere Besitzer gemeldet.

Die Anfrage für breite Grenzanimationen erweitert Übergangspunkte, Ausrichtung, Interpolation und Maskenbereinigung gemeinsam. RONModBase nutzt bereits aktive Dienste für den Grenzcache, reguläre Streifen, temporäre Knoten und rechteckige Terrainraster. Fehlende Voraussetzungen werden gemeinsam mit dem Animationspfad reserviert. Wenn ein früherer Besitzer Vorrang hat, bleiben bereits akzeptierte Dienste aktiv. Die Option gilt lokal.

Das [Gelände-SDK](../include/RoNFixes/terrain.h) stellt Regeln aus New Worlds z38 bereit. Die schnellere Bergplatzierung reserviert den Eingriff und die vorausgesetzten Originalbytes gemeinsam. `RONMODBASE_HOOK_GUARD` meldet solche unverändert reservierten Bereiche mit null verdrängten Bytes. Die Geländeprüfung bleibt nativ und die Bergregel wird im Multiplayer abgeglichen. Der lokale Vertex-Grenzwert für Geländeübergänge ist inklusiv. Gleiche Werte teilen denselben Hook. Bei Konflikten liefert der Dienst den früheren Besitzer und gegebenenfalls seinen Wert.

Für rechteckige Terrainraster stellt das SDK eine lokale Korrektur bereit. Sie reicht Breite und Höhe getrennt an Normalen- und Tangentenaufbau weiter und prüft die aktiven Puffer vor der nativen Berechnung oder Koordinatenabfrage. Verbraucher teilen eine Hook-Gruppe. Bei Überschneidungen erhalten sie den früheren Besitzer.

Das Gelände-SDK stellt auch die lokalen vollen Bergpunktindizes bereit. Der Host reserviert Schreiber, Leser und die Aufräumstellen gemeinsam. Der Adapter speichert die vollständigen Werte separat von den nativen 16-Bit-Flächen und prüft vor der Verwendung die Zuordnung zum Punktarray.

Über [das XML-Pfadabonnement](../include/RoNFixes/xml_paths.h) können Plugins einen Pfad für einen nativen XML-Zugriff vorschlagen. RONModBase ruft sie nach der nativen Paketauflösung und vor der Sprachdateisuche in Plugin-Prioritätsreihenfolge auf. Der Host kopiert den ersten akzeptierten Pfad. Spätere Teilnehmer sehen den Pfad und die Plugin-ID und können ihren konkurrierenden Beitrag auslassen. Ohne angenommenen Pfad verwendet die Engine ihre eigene Auflösung. Additive Regelpakete verwenden denselben Adapter. Anbieter spielrelevanter XML-Daten müssen die wirksamen Inhalte einschließlich auswählbarer Sprachdateien in den Multiplayer-Abgleich einbeziehen.

`RoNModBaseClaimXmlPathsV1` reserviert beim Vorbereiten eine Gruppe exakter XML-Pfade. Bei Konflikten meldet der Host den Kandidaten und den bisherigen Besitzer. Der Rest der eingereichten Gruppe bleibt frei. Feste Reservierungen haben Vorrang vor dynamischen Abonnements. Der Host hält die beanspruchten Dateien schreibgeschützt offen, nimmt logische Pfade und Inhaltsprüfsummen in den Multiplayer-Abgleich auf und lädt die beanspruchte Datei ohne Sprachsuffix. Ein führendes `./` bleibt Teil des logischen Namens. So lassen sich etwa Kartengenerierung und Editor beim selben ursprünglichen Dateinamen getrennt behandeln.

Das [SDK für Stadteroberungen](../include/RoNFixes/city_capture.h) liefert eine Vorabprüfung und ein Erfolgssignal. Beide übergeben den Auslöser, die beteiligten Spieler, Stadt- und Gebäudeslots sowie native Koordinaten als Werte. Das erste Veto in Plugin-Prioritätsreihenfolge entscheidet. Der Adapter installiert dazu die Rückgabepfade für Kampf, Szenarien und Zauber gemeinsam. Reine Beobachter nutzen den Erfolgsadapter. Anbieter einer Vorabprüfung gehen in den Multiplayer-Abgleich ein. Die Gebäudeabfrage erkennt verfügbare und volle Vanilla-Listen. Bei abweichendem oder inkonsistentem Layout meldet sie einen unbekannten Zustand.

Das [Gebäude-SDK](../include/RoNFixes/buildings.h) meldet fertiggestellte Gebäude und Mauern nach der nativen Aktivierung. Es gibt Besitzer, Objektplatz, Erzeugungskennung, wirksamen Typ, native Koordinaten und den Auslöser Arbeit, Szenarioskript oder Sofortbau zurück. Die Standortprüfung beim ersten Baufortschritt hat ein eigenes Abonnement. Eine Regel kann für Sammelcodes 9–13 genau eine native Wiederholung mit Slot `-1` anfordern. Beobachter sehen Originalcode, Ergebnis der Wiederholung und den wirksamen Code. Anbieter einer solchen Regel gehen in den Multiplayer-Abgleich ein.

`RoNModBaseSubscribeCityCaptureRefusalV1` meldet das entscheidende Veto, bevor die Übernahme oder der Zauber den nativen Ablehnungszweig nimmt. Das Ereignis nennt den verantwortlichen Mod und den vorgesehenen Empfänger. Der Host zeigt diesem Spieler die erste gültige Nachricht lokal an. Die Anmeldung nutzt den vorhandenen Adapter.

`RoNModBaseRequestCityCaptureSpellNamesV1` reserviert beide Stadtzugriffe der lokalen Meldungen für Assimilate und Bribe gemeinsam. Der Adapter löst den Stadtnamen beim bisherigen Besitzer auf. Bei einem ungültigen Eintrag überspringt das Spiel die Textausgabe und führt den Zauber nativ fort. Die Einstellung ist lokal und unabhängig von einem Übernahmeveto.

`RoNModBaseSubscribeConstructionWorkV1` meldet die geplante Arbeit eines Arbeiters vor der nativen Standortprüfung und Fortschrittsrechnung. Das Ereignis kopiert die Identität von Baustelle und Arbeiter. Der erste vom Original abweichende positive Betrag gewinnt. Nachfolgende Anbieter sehen den Besitzer der Änderung und den wirksamen Betrag. Beobachter erhalten das endgültige Argument. Änderungsregeln sind mehrspielerpflichtig, reine Beobachter dürfen lokal laufen.

`RoNModBaseQueryBuildingCityV1` liefert im Simulationscallback für eine bestätigte Gebäudeidentität die zugehörige Stadt in der Liste des Besitzers. Der Wert `-1` steht für ein Gebäude ohne Stadt, eine eigenständige Mauer oder eine nicht verfügbare Identität.

Über das [Wirtschafts-SDK](../include/RoNFixes/economy.h) teilen sich Mods die nativen Einkommensbeiträge von Städten und Ölquellen sowie die Arbeit an einzelnen Produktionsaufträgen. Der Einkommensersatz folgt auf die native Berechnung. Die Schwellen und Abschlussregeln der Warteschlange bleiben nativ. Die erste gültige Änderung in Plugin-Prioritätsreihenfolge gewinnt. Weitere Anbieter und Beobachter sehen ihren Besitzer und die wirksamen Werte. Der Host prüft und reserviert alle neu benötigten Stellen eines Abonnements gemeinsam. Änderungsregeln gehen in den Multiplayer-Abgleich ein.

Die [Paketbeobachtung](../include/RoNFixes/command_packages.h) teilt den nativen Paketeinstieg zwischen Mods. Vor der Verarbeitung liefert sie die ursprünglichen Bytes samt Frame, Stempel und Spieler. Nach regulärer Rückkehr meldet sie dieselben Eingangsdaten ohne Nutzdatenzeiger. Die Callbacks laufen in Plugin-Prioritätsreihenfolge auf dem aufrufenden Thread. Der Dienst umfasst unmittelbare Befehlsausführung und garantiert keine Zulassung zur gemeinsamen Simulation. Bis zu 64 abhängige Hooks im Spielmodul können mit angemeldet werden. Eine Verweigerung lässt die gesamte Anmeldung unverändert und meldet bei einem Konflikt den früheren Besitzer.

Das [Simulations-SDK](../include/RoNFixes/simulation.h) meldet den synchronisierten Frame nach einer möglichen Wiederherstellung und vor der Spielverarbeitung. Der Gebietssnapshot kopiert primäre Region, Gelände und Besitzer der Weltzellen sowie aktive Stadtslots aus den acht Spielerlisten. Er ist im Frame-Callback verfügbar. Verbraucher mit einer Spielregel deklarieren die Mehrspielerpflicht und legen fest, wie ihr Zustand nach Laden oder Rejoin wiederhergestellt wird.

`RoNModBaseReadSimulationUnitsV1` kopiert im selben Callback aktive Einheiten der acht regulären Spielerlisten. Der Snapshot enthält Besitzer, Slot, native vorzeichenlose UID, Typ und dekodierte Weltposition. Koordinaten ab der oberen Weltgrenze gelten bereits als außerhalb. Verbraucher können nur diese Treffer oder alle Einheiten abfragen und vorher die benötigte Anzahl ermitteln. Die Abfrage nutzt den vorhandenen Frame-Hook und darf lokal verwendet werden.

`RoNModBaseReadRegionClampDiagnosticsV1` aus [world_region.h](../include/RoNFixes/world_region.h) liefert die Anzahl und letzte abgeschlossene Begrenzung aus der bestehenden Regionsabfrage. Die Kopie enthält ursprüngliche und wirksame Tile-Koordinaten, die Kartengröße in Tiles und die native Regionsnummer. Gültige Abfragen und fehlende Raster erzeugen keinen Eintrag. Die Diagnose ist lokal. Der Regionsfix gehört zum Multiplayer-Abgleich.

`RoNModBaseSubscribeSimulationRulesV1` reserviert die benötigten Frame-, Bau-, Wirtschafts- und optionalen Speicher-Hooks gemeinsam. Bei einem Konflikt meldet der Host Besitzer und Stelle des früheren Eingriffs. Er schreibt den Modzustand als benannte, versionierte Datensätze hinter die nativen Spielstandsdaten. Vor der Wiederherstellung prüft er sämtliche Teilnehmer. Bei älteren Spielständen spult er den Stream zurück und setzt die Teilnehmer zurück. Beim Schließen der aktiven Welt löscht er den Zustand. Das Schema geht in den Multiplayer-Abgleich und der gespeicherte Inhalt in die native Multiplayer-Prüfsumme ein. Schreibcallbacks müssen deterministisch und frei von Seiteneffekten sein. Für Replays mit eingebettetem Spielstand ist dieselbe wirksame Modkonfiguration erforderlich.

Das bisherige `submit_hook` bleibt strikt. Beanspruchen ein älteres Plugin und eine optionale Gruppe dieselbe Stelle, erhält das ältere Plugin die höhere Priorität, damit die optionale Gruppe auf den Konflikt reagieren kann. Für konkurrierendes Verhalten bleibt die Priorität maßgeblich. Gemeinsames Verhalten läuft über den Dienst des Adapters, dem die Stelle gehört.

## SDK und Abnahme

Erweitere die ABI additiv und prüfe Auswirkungen auf bestehende Verbraucher, einschließlich Thread, Reihenfolge, Standardwerte, Lebensdauer, Fehler und gespeicherter Formate. Nutze bestehende Ereignisse vor Polling und halte inaktive Pfade günstig. Tests prüfen öffentliche Verträge, Fehlerpfade und kombinierte Installation. Spieltests belegen die betroffenen Pfade getrennt von synthetischen Win32-Fixtures. Klassifiziere im Multiplayer gemeinsame Simulation, Daten und Netzwerkverhalten als Pflichtinhalt. Bei unklarer Wirkung gilt der Pflichtmodus. [Prüfanleitung](Validation.md#deutsch) · [Quellen](#sources-of-the-operating-rules)
