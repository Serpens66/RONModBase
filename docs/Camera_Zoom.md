[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# Shared camera zoom-out limit

Native plugins can request a farther native step in the main game camera. Resolve the [Win32 exports](../include/RoNFixes/camera_zoom.h) from the loaded host. Call `RoNModBaseRequestCameraZoomOutLimitV1` synchronously in `prepare` with level `3` for one extra step or `2` for two. A native mode that already permits level `2` keeps it. The widest accepted request takes effect and all accepted consumers use one host-owned patch. The service leaves camera locking, zoom-in, saved camera presets, and the minimap's own controls to the game and their owners. The camera policy is local to each player.

`OK` reserves the startup plan. `CONFLICT` means an earlier plan owns the same region and `REFUSED` means the request failed preflight. In both cases an optional consumer can report its feature unavailable and continue. A later optional byte or hook group sees the shared camera span as owned by `ronmodbase`. Use `RoNModBaseQueryCameraZoomOutLimitV1` after successful bootstrap for the selected limit. `RoNFixesRequestCameraZoomV1(1)` still reports the existing `farther_zoom` feature status. A proxy that writes before bootstrap must disable its own overlapping patch when using the host service.

The adapter targets the validated Steam EE build `14787288`. It replaces one seven-byte instruction in `Camera::zoom_out` and continues at the native lock-mask test. The complete span is checked before activation. Run the optional `shared_camera_zoom_native` test with a matching `RONMODBASE_GAME_DIR` to exercise the exact game procedure, both levels, both native lock masks and rollback without starting the game.

Capablemite’s Modworks supplied the New Worlds z38 case for native camera level 2. RoNFixes and RON Revived supplied the level 3 compatibility case. [RoNFixes camera documentation](https://github.com/Serpens66/RoNFixes/blob/main/docs/Game_Build_And_Local_Mods.md#camera-zoom) · [RON Revived compatibility reference](https://github.com/anastasescucristian93-max/RON-Revived/tree/7c35c2ab8b46ec54ce5f44c1ea6b0d935bedbf09)

<a name="deutsch"></a>

# Gemeinsame Grenze fürs Herauszoomen

Native Plugins können für die Hauptkamera eine weitere native Zoomstufe anfordern. Lade dazu die [Win32-Exporte](../include/RoNFixes/camera_zoom.h) aus dem bereits geladenen Host. Rufe `RoNModBaseRequestCameraZoomOutLimitV1` synchron in `prepare` mit Stufe `3` für einen oder `2` für zwei weitere Zoomschritte auf. Der native Modus, der Stufe `2` bereits erlaubt, behält sie. Die weiteste akzeptierte Anforderung gilt für alle Verbraucher und RONModBase verwaltet die gemeinsame Patchstelle. Kamerasperren, Heranzoomen, gespeicherte Zoompositionen und eigene Minimap-Steuerungen folgen weiterhin ihren jeweiligen Zuständigkeiten. Diese Option darf zwischen Mehrspielern abweichen.

`OK` reserviert den Eingriff für den Spielstart. `CONFLICT` meldet einen früheren Besitzer der Stelle, `REFUSED` eine fehlgeschlagene Vorprüfung. Ein optionaler Verbraucher kann sein Feature in beiden Fällen als nicht verfügbar melden und fortfahren. Eine später eingereichte optionale Patchgruppe sieht `ronmodbase` als Besitzer dieser Stelle. `RoNModBaseQueryCameraZoomOutLimitV1` liefert nach erfolgreichem Bootstrap die ausgewählte Grenze. `RoNFixesRequestCameraZoomV1(1)` meldet weiterhin den Status des bisherigen Features `farther_zoom`. Ein Proxy, der schon vor dem Bootstrap schreibt, muss seinen überlappenden Eingriff deaktivieren, wenn er den gemeinsamen Dienst verwendet.

Der Adapter gilt für den geprüften Steam-Build `14787288`. Er ersetzt eine sieben Byte lange Instruktion in `Camera::zoom_out` und setzt mit der nativen Prüfung der Sperrmaske fort. Der Host prüft die ganze Spanne vor der Aktivierung. Der optionale Test `shared_camera_zoom_native` prüft mit passendem `RONMODBASE_GAME_DIR` die Originalfunktion, beide Zoomstufen, beide Sperrmasken und die Rücknahme ohne Spielstart.

Capablemite’s Modworks lieferte mit New Worlds z38 den Anwendungsfall für Stufe 2. RoNFixes und RON Revived lieferten den Kompatibilitätsfall für Stufe 3. [RoNFixes-Kameradokumentation](https://github.com/Serpens66/RoNFixes/blob/main/docs/Game_Build_And_Local_Mods.md#kamerazoom) · [RON-Revived-Referenz](https://github.com/anastasescucristian93-max/RON-Revived/tree/7c35c2ab8b46ec54ce5f44c1ea6b0d935bedbf09)
