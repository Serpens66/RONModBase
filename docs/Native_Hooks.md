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

Use the [river search SDK](../include/RoNFixes/river_search.h) to request a work budget per native river list. The host installs the budget and the native output-buffer guards together. Equal requests share one implementation. On a conflict, the API reports the accepted budget and owner or the plugin that owns the overlapping site. The host records the budget in the multiplayer fingerprint. Mods can read the latest list’s work and exits on the game thread.

The [world coordinate SDK](../include/RoNFixes/world_coordinates.h) accepts minimum sizes for the signed native lookup table. Accepted requests share the rules rebuild, and the largest accepted floor enters the multiplayer agreement. The loaded rules can still require a larger table. The game-thread query reports the actual live capacity. Mods that depend on a larger extent should query it before admitting a world. Invalid rules or an allocation failure keep the old table and enter the native rules error path.

Use the [integer random range SDK](../include/RoNFixes/random_ranges.h) to request a process-wide mapping of the engine’s integer draws. The mixed multiply-high mapping orders the signed bounds, preserves native seed advancement and supports the full signed range. Equal requests share two byte guards. An earlier overlapping claim takes precedence and is reported to the requester. The mapping enters the multiplayer agreement. This behavior was verified against Capablemite’s New Worlds z38 release.

Use the [territory border opacity service](../include/RoNFixes/territory_border.h) to request the main alpha of regular territory border strips. The first accepted value wins and subsequent callers receive that value and its owner. An overlapping native claim reports its owner. The [minimap terrain service](../include/RoNFixes/minimap_terrain.h) can replace the minimap background’s 3D mountain pass with the native flat mountain renderer. Equal requests share one patch, and an earlier overlapping claim is reported. Both are local rendering settings. The behaviors come from Capablemite’s New Worlds z38 release.

The [territory border SDK](../include/RoNFixes/territory_border.h) also shares the z38 correction for recycling temporary border nodes in rasters with more than 65,536 cells. The host claims both index writes, the cleanup reader and the original cleanup entry as a group. An overlapping native claim reports the earlier owner. The option is local.

Mods can also request full-width coordinates for regular territory-border splines through the same SDK. RONModBase shares the vertex, walk and spline hooks between callers. It restores the source coordinates of each drawn point and uses the native height sampler when the active grid covers the point. The same source coordinates feed the native owner, visibility and cap checks at the ends when the active border raster covers the map. Earlier overlapping claims are reported. This local option covers regular strips. Morph animation has a separate data path.

The territory-border SDK also accepts a shared cache request. The host sizes the local raster for both dimensions and preserves full raster indices during ownership staging and transition processing. Animation still uses the native byte coordinates and remains available where all corners fit. Other ownership changes appear immediately in the regular display. The first overlapping claim blocks the complete request and reports its owner.

The wide morph request extends transition queues, control points, alignment, interpolation and mask cleanup together. It reuses active cache, strip geometry, node recycling and rectangular terrain services. Any missing prerequisites are reserved with the morph group. A refused request preserves every previously accepted service. The option remains local.

The [terrain SDK](../include/RoNFixes/terrain.h) shares New Worlds z38's mountain-placement optimization and terrain-transition batch limit. Mountain placement reserves the shortcut and the original distance dependencies together, keeps native terrain validation, and enters the multiplayer agreement. The local transition limit is inclusive and the first value wins. Repeating it shares the render hook. A conflicting request receives the earlier owner and, when available, the accepted limit.

The terrain SDK also provides a local correction for rectangular terrain grids. It uses independent width and height in the native normal/tangent build and validates live buffers before the native build or world-coordinate lookup. Callers share one group and receive the earlier owner on an overlap.

`RoNModBaseRequestPathSearchBudgetV1` in [path_search_budget.h](../include/RoNFixes/path_search_budget.h) accepts fixed work limits for the main block and tile searches during plugin preparation. Each class can be claimed independently. An identical request shares the existing limit, while a different value returns the current owner. Mods can retry a two-class request for the remaining class alone. The shared hook leaves unit, river and caravan budgets in their own native paths. The selected values are required multiplayer configuration.

The separate `RoNModBaseRequestTerrainPickingV1` in [terrain.h](../include/RoNFixes/terrain.h) adapts mouse-to-world projection to the two live map axes and checks the four native height samples for each candidate. Call it during plugin preparation. Multiple requests share the same water, land and ray-intersection hooks. If an earlier owner overlaps any of the guarded sites, the whole request reports `CONFLICT` and other hook groups can continue. This local input service preserves the native probe order and water intersection. Its positive land bound is at least the stock 140-tile bound and reaches 512 tiles on a 495-tile axis.

The same SDK shares the local wide mountain point index adapter. Its startup plan claims the writers, reader and native cleanup points together. The adapter retains the exact wide values separately from native 16-bit faces and validates the associated point array before use. This covers the renderer behavior of Capablemite’s New Worlds z38.

Use [the XML path subscription](../include/RoNFixes/xml_paths.h) to offer a path for a native XML read. The host calls subscribers in plugin priority order after native content resolution and before the locale probe. The first accepted path is copied by the host. Later subscribers see its plugin ID and path and can skip their conflicting contribution. Requests with no accepted path use the engine's resolution. Additive rule fragments use this same adapter. A provider of gameplay XML must include its effective content in the multiplayer agreement, including any locale-suffixed files the engine can select.

Use the [tooltip value SDK](Dynamic_Tooltips.md) to fill native `$NUMBERn` and `$STRINGn` positions for a building or wonder help key. An occupied position reports the provider's plugin ID. During prepare a plugin can explicitly replace that provider with `force`. Tooltip providers affect local presentation.

`RoNModBaseClaimXmlPathsV1` reserves an entire set of exact XML paths during preparation. A conflicting claim reports the candidate and the earlier owner and leaves the rest of the submitted set free. Static reservations take precedence over dynamic subscriptions. The host holds the claimed source files read-only, records the logical paths and content digests for multiplayer, and loads the exact claimed file without the native language suffix. A leading `./` remains part of the logical key. This allows different rules for map generation and editor paths that otherwise resolve to the same stock filename.

Use the [city capture SDK](../include/RoNFixes/city_capture.h) to check a proposed city transfer or observe a completed one. The callback data contains players, their city and object indices, decoded coordinates, and the transfer source. The first veto in plugin priority order wins. The shared adapter installs the required combat, scenario and spell refusal paths together. Observer-only subscriptions require just the success adapter. Veto providers are included in multiplayer agreement. The building room query reports the stock building range as available, full, or unknown. It neither reserves memory nor classifies an unaudited layout.

The [building SDK](../include/RoNFixes/buildings.h) reports completed buildings and walls after the native activation returns. It includes the owner, object slot and creation identifier, actual type, native coordinates and whether the completion came from work, a scenario script or the hurry command. The first-work site check has its own subscription. A policy can request one native retry with slot `-1` for gather codes 9–13. A separate observer sees the original, retry and effective codes. Policy providers are included in multiplayer agreement.

`RoNModBaseSubscribeConstructionWorkV1` exposes each eligible worker's proposed contribution before the engine validates the site and applies native progress rules. The event includes copied site and worker identities. The first positive replacement different from the native amount wins. Later providers see the owner and effective amount, and observers receive the final argument. Replacement policies are network-required. Observe-only subscriptions can remain local.

`RoNModBaseQueryBuildingCityV1` returns the owning player's current city slot for a verified building identity during a simulation callback. It returns `-1` for an unassigned building, a standalone wall or an unavailable identity.

Use the [economy SDK](../include/RoNFixes/economy.h) to share the native per-city and per-oil-well income contributions and individual production queue work. The native income calculation runs before replacement. The queue retains its native limits and completion logic. The first valid change in plugin priority order wins. Later providers and observers receive the owner and effective values. The host checks and reserves all new hook sites for a subscription together. Providers of replacement policies enter the multiplayer inventory.

The [simulation SDK](../include/RoNFixes/simulation.h) delivers the synchronized frame counter before gameplay work and after any native restore. The territory query copies primary region, terrain and ownership for the world grid and the active city slots of the eight player lists. The query is available only in the frame callback. Features using these events to change gameplay must declare a network requirement and define how their state is recovered after load or rejoin.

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

Der [Dienst für Gebietsgrenzen](../include/RoNFixes/territory_border.h) nimmt Anfragen für die Deckkraft regulärer Grenzstreifen an. Der erste Wert gewinnt. Nachfolgende Verbraucher erhalten Wert und Besitzer. Der [Minimap-Dienst](../include/RoNFixes/minimap_terrain.h) ersetzt auf Wunsch den 3D-Bergdurchlauf des Hintergrunds durch die native Farbfläche. Gleiche Anfragen teilen den Eingriff. Bei einer Überlappung melden beide Dienste den früheren Besitzer. Beide Einstellungen sind lokal und stammen aus Capablemites New-Worlds-Release z38.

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

`RoNModBaseSubscribeConstructionWorkV1` meldet die geplante Arbeit eines Arbeiters vor der nativen Standortprüfung und Fortschrittsrechnung. Das Ereignis kopiert die Identität von Baustelle und Arbeiter. Der erste vom Original abweichende positive Betrag gewinnt. Nachfolgende Anbieter sehen den Besitzer der Änderung und den wirksamen Betrag. Beobachter erhalten das endgültige Argument. Änderungsregeln sind mehrspielerpflichtig, reine Beobachter dürfen lokal laufen.

`RoNModBaseQueryBuildingCityV1` liefert im Simulationscallback für eine bestätigte Gebäudeidentität die zugehörige Stadt in der Liste des Besitzers. Der Wert `-1` steht für ein Gebäude ohne Stadt, eine eigenständige Mauer oder eine nicht verfügbare Identität.

Über das [Wirtschafts-SDK](../include/RoNFixes/economy.h) teilen sich Mods die nativen Einkommensbeiträge von Städten und Ölquellen sowie die Arbeit an einzelnen Produktionsaufträgen. Der Einkommensersatz folgt auf die native Berechnung. Die Schwellen und Abschlussregeln der Warteschlange bleiben nativ. Die erste gültige Änderung in Plugin-Prioritätsreihenfolge gewinnt. Weitere Anbieter und Beobachter sehen ihren Besitzer und die wirksamen Werte. Der Host prüft und reserviert alle neu benötigten Stellen eines Abonnements gemeinsam. Änderungsregeln gehen in den Multiplayer-Abgleich ein.

Das [Simulations-SDK](../include/RoNFixes/simulation.h) meldet den synchronisierten Frame nach einer möglichen Wiederherstellung und vor der Spielverarbeitung. Der Gebietssnapshot kopiert primäre Region, Gelände und Besitzer der Weltzellen sowie aktive Stadtslots aus den acht Spielerlisten. Er ist im Frame-Callback verfügbar. Verbraucher mit einer Spielregel deklarieren die Mehrspielerpflicht und legen fest, wie ihr Zustand nach Laden oder Rejoin wiederhergestellt wird.

`RoNModBaseSubscribeSimulationRulesV1` reserviert die benötigten Frame-, Bau-, Wirtschafts- und optionalen Speicher-Hooks gemeinsam. Bei einem Konflikt meldet der Host Besitzer und Stelle des früheren Eingriffs. Er schreibt den Modzustand als benannte, versionierte Datensätze hinter die nativen Spielstandsdaten. Vor der Wiederherstellung prüft er sämtliche Teilnehmer. Bei älteren Spielständen spult er den Stream zurück und setzt die Teilnehmer zurück. Beim Schließen der aktiven Welt löscht er den Zustand. Das Schema geht in den Multiplayer-Abgleich und der gespeicherte Inhalt in die native Multiplayer-Prüfsumme ein. Schreibcallbacks müssen deterministisch und frei von Seiteneffekten sein. Für Replays mit eingebettetem Spielstand ist dieselbe wirksame Modkonfiguration erforderlich.

Das bisherige `submit_hook` bleibt strikt. Beanspruchen ein älteres Plugin und eine optionale Gruppe dieselbe Stelle, erhält das ältere Plugin die höhere Priorität, damit die optionale Gruppe auf den Konflikt reagieren kann. Für konkurrierendes Verhalten bleibt die Priorität maßgeblich. Gemeinsames Verhalten läuft über den Dienst des Adapters, dem die Stelle gehört.

## SDK und Abnahme

Erweitere die ABI additiv und prüfe Auswirkungen auf bestehende Verbraucher, einschließlich Thread, Reihenfolge, Standardwerte, Lebensdauer, Fehler und gespeicherter Formate. Nutze bestehende Ereignisse vor Polling und halte inaktive Pfade günstig. Tests prüfen öffentliche Verträge, Fehlerpfade und kombinierte Installation. Spieltests belegen die betroffenen Pfade getrennt von synthetischen Win32-Fixtures. Klassifiziere im Multiplayer gemeinsame Simulation, Daten und Netzwerkverhalten als Pflichtinhalt. Bei unklarer Wirkung gilt der Pflichtmodus. [Prüfanleitung](Validation.md#deutsch) · [Quellen](#sources-of-the-operating-rules)
