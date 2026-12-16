[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# Game version, asset loading, and local mods

RONModBase supports the x86 version of Rise of Nations Extended Edition, Steam build **14787288** (June 2024, version `00.2024.06.2000`). Use your own Steam installation of the game. Production code checks the full SHA-256 hash, PE machine type, and CodeView GUID and age. Network modules have their own identity checks. Compatibility requires these checks in addition to the file path and version name. [EXE identity](../src/game/ee2024/build.hpp). The optional [LAA start](Large_Address_Aware.md) accepts one separately pinned header-only derivative, retains the original and keeps both actual hashes distinct.

## Mod status at startup

The EXE loads resources while building the early menu. Workshop initialization reads the saved mod settings later, so a disabled local mod can supply menu XML or a texture. The hook calls the existing status reader before the game loads startup assets and writes its first rules backup. The local packages use their saved relative order for this phase. Before Workshop discovery, the hook restores the initial scan ranks so the game can merge the complete local and Workshop list using its own status reader. The build identity check and the original control bytes restrict this adapter to the documented path. [Source and hook plan](../src/fixes/local_mod_startup/).

In the Windows test, the disabled entry used the original menu files after restart. A separate Workshop control run loaded the enabled rules from an active mod. To test a new implementation, use a menu image with a distinct marker and a single rule value.

## Reload Assets and the successor process

“Reload Assets” ends the running game instance and requests a restart. The adapter passes the native restart request to the launcher, which starts the next process through the same bootstrap. The launcher sets up shared memory at startup and waits for native cleanup before starting the successor. With `game_restart=false` under `[fixes]`, the game handles the restart itself and the successor runs without RONModBase. The exit code alone is insufficient to trigger a managed restart. [Game adapter](../src/fixes/game_restart/) · [Launcher](../src/launcher/).

The Windows test observed the old texture still being shown while the Mod Manager was open after disabling its package. The bottom button changed to “Reload Assets”. After that action, the new process showed the original files and the launcher confirmed that the fixes were active.

## Separate solo script selection

The BHS selection dialog needs the actual local mod entry. A local Workshop ID of `0` leaves too little information to resolve the path later. The hook associates the selected local path with the entry while the game builds the list. The context confines the change to solo BHS selection. [Source and hook plan](../src/fixes/local_mod_scripts/).

The Windows test loaded a local script using the separate script selector and observed its marker. For a control, use two packages with the same relative BHS filename and different visible markers.


---

<a name="deutsch"></a>

# Spielversion, Dateiladen und lokale Mods

RONModBase unterstützt die x86-Fassung von Rise of Nations Extended Edition, Steam-Build **14787288** (Juni 2024, Version `00.2024.06.2000`). Das Spiel wird über eine eigene Steam-Installation bereitgestellt. Die Produktion prüft vollständige SHA-256, PE-Maschine und CodeView-GUID/Age. Netzwerkmodule haben eigene Identitätsprüfungen. Pfade und Versionsnamen allein bestimmen keine Kompatibilität. [EXE-Identität](../src/game/ee2024/build.hpp). Der optionale [LAA-Start](Large_Address_Aware.md#optional-größerer-adressraum-laa) lässt ein separat festgeschriebenes Header-Derivat zu, erhält das Original und führt beide tatsächlichen Hashes getrennt.

## Modstatus beim Start

Die EXE lädt beim Aufbau des frühen Menüs bereits Ressourcen, bevor die spätere Workshop-Initialisierung die gespeicherten Mod-Schalter auswertet. Eine deaktivierte lokale Mod kann deshalb Menü-XML oder eine Textur liefern. Der Hook ruft den vorhandenen Statusleser vor den ersten Ressourcen und der ersten Regelsicherung auf. Lokale Pakete verwenden in dieser Phase ihre gespeicherte relative Reihenfolge. Vor der Workshop-Suche setzt der Hook die ursprünglichen Scanränge zurück, damit das Spiel den vollständigen lokalen und Workshop-Bestand mit seinem eigenen Statusleser zusammenführt. Die Release-Build-Prüfung und die unveränderten Kontrollbytes begrenzen diesen Adapter auf den dokumentierten Ablauf. [Quellen und Hookplan](../src/fixes/local_mod_startup/).

Unter Windows zeigte der deaktivierte Eintrag nach einem Neustart wieder die Original-Menüdateien. Ein separater Workshop-Kontrolllauf lud die freigegebenen Regeln einer aktiven Mod. Eine neue Implementierung kann diese beiden Fälle mit einem klar unterscheidbaren Menübild und einem einzelnen Regelwert prüfen.

## Reload Assets und Nachfolgeprozess

„Reload Assets“ beendet die laufende Spielinstanz und veranlasst einen Neustart. Der Adapter übergibt die native Neustartanforderung an den Launcher, der den nächsten Prozess wieder durch denselben Bootstrap startet. Der Launcher richtet beim Start gemeinsamen Speicher ein und wartet vor dem Start des Folgeprozesses auf die native Bereinigung. Bei `game_restart=false` unter `[fixes]` übernimmt das Spiel den Neustart selbst und der Folgeprozess läuft ohne RONModBase. Der Exitcode allein löst keinen verwalteten Neustart aus. [Spieladapter](../src/fixes/game_restart/) · [Launcher](../src/launcher/).

Unter Windows zeigte der noch offene Mod Manager nach dem Deaktivieren weiter die Testtextur. Die untere Schaltfläche wechselte zu „Assets neu laden“. Danach zeigte der neue Prozess die Originaldateien und der Launcher bestätigte die aktiven Fixes.

## Separates Solo-Skript

Für den BHS-Auswahldialog ist der tatsächliche Eintrag der lokalen Mod maßgeblich. Eine lokale Workshop-ID `0` reicht zur späteren Pfadauflösung nicht aus. Der Hook bindet den gewählten lokalen Pfad während des Listenaufbaus an den Eintrag. Der Kontext beschränkt die Änderung auf den Solo-BHS-Pfad. [Quellen und Hookplan](../src/fixes/local_mod_scripts/).

Der Windows-Spieltest lud ein lokales Skript aus der separaten Skriptauswahl und beobachtete dessen Marker. Zur Gegenprobe lassen sich zwei Pakete mit demselben relativen BHS-Namen und unterschiedlichen sichtbaren Markern verwenden.
