[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# RONModBase mod packages

Keep the native package structure and native `info.xml` wherever the game expects it. Put `ronfixes-info.xml` at the package root for RONModBase metadata. This file carries the same conventions for Workshop and local copies. It does not choose which files the engine will load. See the [package examples](../examples/mod-packages/) and [additive rules](Additive_Mods.md).

### Manifest

~~~xml
<ROOT format="2">
  <INFO id="example.more_farms" name="More farms" version="1.0.0"
        description="Seven farms per city." networkMode="1"/>
  <AFFECTS>
    <CONTEXT id="quick-battle"/>
    <CONTEXT id="campaign.ctw"/>
  </AFFECTS>
  <DEPENDENCIES>
    <MOD id="example.base_rules" minimumVersion="1.0.0" maximumVersion="2.0.0"/>
  </DEPENDENCIES>
</ROOT>
~~~

- `id` is a stable lowercase ASCII identifier. Start with a letter. Digits, dots, underscores and hyphens are allowed. Use a creator or organisation prefix. `version` is SemVer. The workshop item and a local copy may carry the same ID. Select one copy at a time.
- `networkMode="0"` declares a local presentation mod. It may be absent or have a different version on another peer. `networkMode="1"` declares content that all participants need. The mode is required. A disagreement about the same ID's mode is reported even when the version matches.
- `AFFECTS` describes the areas a mod is intended to change. Examples include `quick-battle`, `multiplayer`, `scenario`, `editor`, `campaign`, `campaign.ctw`, `save` and `replay`. Authors can add their own IDs. The tags never permit or block a mode, assign load order or promise compatibility.
- `DEPENDENCIES` is optional. Each `MOD` identifies a package and can give inclusive version bounds. A client-side dependency can vary within those bounds. A dependency does not move a package up or down the selected order.
- `INFO` also accepts `author`, `workshopId` (a positive decimal item ID) and `website`. An optional formatted `DESCRIPTION` supports the tags documented for additive mods.

### Inspect, compare and archive

Run `RONModBaseMods.exe` next to the installed RONModBase launcher. Give it only the packages selected for the configuration you want to inspect, in the intended order. It reads files on disk, validates dependencies and reports overlapping relative paths. Its ordered package snapshot represents those explicit inputs. The program does not infer a live game's active package list or asset winner.

~~~powershell
.\RONModBaseMods.exe inspect .\mods\MoreFarms --context quick-battle
.\RONModBaseMods.exe capture .\match.ronmods .\mods\MoreFarms --context multiplayer
.\RONModBaseMods.exe compare .\match.ronmods .\peer.ronmods
~~~

`RONModBaseMods.exe fingerprint .\match.ronmods` prints a versioned digest of the declared gameplay inputs. This is the transport-independent value for a peer exchange. Local-only packages and the separate save/replay attachment are excluded.

Pass several peer snapshots to `compare` for one report. Each report section identifies its peer, and any gameplay difference makes the command return 2.

For a useful comparison, supply the additional gameplay inputs present in the session:

- `--file LOGICAL_NAME FILE` records the SHA-256 of a selected scenario, BHS script or resolved rule file. Use the same slash-separated logical name on each machine.
- `--setting ID VALUE` records a synchronized gameplay option using the same stable ID and canonical value on each peer. Keep local preferences outside the snapshot.
- `--feature ID CONTRACT` records a relevant active RONModBase or external feature and the version of its behavior contract. The status API can tell a native mod what RONModBase installed locally.
- `--artifact FILE` binds the snapshot to the final save or replay file. `verify-artifact SNAPSHOT FILE` checks that association. Capture after the game finishes writing the artifact. The tool holds the file open against concurrent writes and renames while hashing it, leaves its contents intact and creates an immutable sidecar at the path you supply to `capture`.

The comparison detects missing or extra networked packages, versions, mode disagreements, selected order, dependency contracts, changed package files and the declared session inputs. It reports differences in both directions. Result codes are `0` for a match, `2` for a difference and `1` for invalid input or an I/O failure. Unsynchronized UI preferences and client-side package versions do not change the networked package fingerprint. Put gameplay changes and optional cosmetic changes in separate packages if you want to vary the cosmetics independently. Review entries that overlap across client-side and networked packages.

The Workshop Mod Details button shows the extended description and falls back to the description in a normal `info.xml`. The package tool compares explicit selections and final artifacts independently of game mode. [Engine observation](Mod_Observation.md) also records confirmed file use and can associate those observations with a native save or replay.

### Exchange fingerprints in a multiplayer lobby

The standard profile enables `multiplayer_fingerprint=true` for PlayFab lobbies on EE Steam build `14787288`. Other profiles can set it under `[fixes]`. RONModBase inventories declared `NetworkMode=1` packages from the local game mod folder and detected Workshop libraries at process startup. It includes loaded required DLLs and DLLs that supply an active required feature or a required setting. The installation fingerprint includes their IDs, versions, content and required configuration. Local presentation packages are outside this comparison.

The lobby chat distinguishes a conflicting installation, a conflicting session, an old protocol, a missing confirmation and a local inspection error. A mod conflict lists up to four distinct affected mods with their names, IDs or Workshop IDs and the main reason for each. Further differences appear in the launcher log, whose full path is shown in the game. With older clients or an incomplete remote mod list, compare the local inventories from both players' logs. Quickmatch shows the rejection reason and the log filename, then shows the path in sections while the search window is visible. Detailed peer inventories are sent only during confirmed conflicts and cleared once compatibility returns. Vanilla clients, older protocol versions and profiles with the fingerprint disabled cannot enter a match whose host uses the standard RONModBase profile.

The session fingerprint also binds the game registry's activation, package contents and load order. Active data packages without a ModBase declaration are treated as required. Restart the game after replacing package files in place so the loaded resources and fingerprint are collected in the same process. Individual scenarios, scripts and saves outside packages continue through native transfer. Use a snapshot for additional file contracts. Mods can supply a `Match.ronmods` next to `Match.ini` for additional synchronized inputs. Use `--file LOGICAL_NAME FILE`, `--setting ID VALUE` or `--feature ID CONTRACT` when generating it, then use equivalent declarations on each participating client.

The host publishes a proposal for the current challenge, roster and session fingerprint. Each client votes after verifying its view. The host commits after all votes are visible and waits for each required participant to acknowledge the commit. The PlayFab properties carry the digests, nonces and votes. RONModBase requires a current agreement at the covered Steam start transitions. Automatic transitions wait for up to 15 seconds for missing evidence and reject an incompatible protocol, confirmed mismatch or local inspection failure immediately. The launcher distinguishes `network_entry=matched` and `network_entry=rejected`. This check applies to the Steam multiplayer paths for build `14787288`.

### Start a native plugin

For local distribution, put one top-level folder named after the stable package ID in the ZIP. Put `ronmodbase-mod.ini` and the `plugins/` folder in it. The player extracts the ZIP into `patch-mods/` and enables it in the launcher. Start with the [native Workshop example](Workshop.md#author-a-native-package), rename the manifest for local distribution, and keep the same package ID across both sources. [RoNFixes](https://github.com/Serpens66/RoNFixes) is a working packaging example.

See [format 4 rules and live status](Launcher_Rules.md) for new native packages.

Optional keys in `[package]` include `name` for the display name and `requires` or `conflicts` for comma-separated package IDs. These declarations apply to package selection. Use the SDK's feature requirements and declared dependencies for plugin preparation order. For a local ZIP, set `github=OWNER/REPO` for version checks against stable SemVer tags such as `v1.2.3`. Set `homepage` to an HTTPS Nexus Mods or ModDB project page to offer a browser link. Workshop format 1 accepts its original keys. Use format 2 for optional display and compatibility data. Workshop updates come from Steam, and subscriptions declaring package requirements or conflicts must start through the Mod Manager.

A trusted, installed Win32 DLL can opt into the launcher's startup and managed reload. For a profile named `RONModBase.ini`, place `example.dll` in the `plugins` directory next to that INI and add the following section to the profile.

~~~ini
[plugins]
example=true
~~~

Use the supplied `AllesAus.ini` as a starting point for an isolated plugin test. The `[plugins]` section selects the installed DLLs and `[fixes]` configures compatibility services and plugin options. Enable `game_restart=true` under `[fixes]` to reapply the same profile after Reload Assets. Keep the provider DLL and its configured ID together in the profile's `plugins` directory.

Use the [V1 C header](../include/RoNFixes/plugins.h) and export the undecorated `RoNFixesGetPluginV1`. Its identifier must match the configured DLL name. Use lowercase ASCII letters, digits and underscores. Supply the plugin version and the same NetworkMode semantics as a data package. RONModBase records these declarations at startup.

Keep the DLL entry point and the descriptor function free of game changes. During `prepare`, check the target build and submit each startup hook through `submit_hook`, supplying the loaded target image, RVA, complete expected bytes and callback. RONModBase copies the hook description and checks the combined plans for byte mismatches and overlaps. It installs the hooks centrally, then calls `start` while the game entry point is still suspended. Plugin callbacks and storage for the original trampoline must remain valid while the hook is active. The plugin stays loaded through process exit.

Both stages return zero for success. When bootstrap fails, the host rolls back its hooks before calling the optional `abort` callback for plugin cleanup. The process is released only after all selected plugins start successfully.

Use `feature_enabled` during a stage to read a Boolean option from `[fixes]`. A plugin with several features lists their IDs in the descriptor's null-terminated `features` array and supplies a `feature_status` callback. Use globally unique feature IDs. The descriptor supplies the default network mode. Export `RoNFixesGetPluginNetworkModeV1` to declare individual feature modes. The fingerprint includes the DLL digest and effective required features, including features supplied by a bundle. See the [extension contract](Architecture.md#feature-status-api-v1) for the export and the native settings contract. Peer compatibility can be checked offline by comparing snapshots.

Set `required_feature` if the plugin needs a feature that is already active when its preparation begins. An optional `exclusive_capability` reserves a service such as `extra_nation` for one provider. RONModBase rejects competing claims. A shared hook site needs one adapter that owns the site and defines the order of its callbacks. Declare mutually exclusive changes in the package so the player can choose in the launcher. [Preparation order and hook groups](Native_Hooks.md#preparation-order-and-optional-hook-groups)

[Configure XML, BHS and native startup settings](Mod_Settings.md).

### Local native plugin assets

A local package under `patch-mods/` can include XML and TGA files in `plugin-assets/<plugin-id>/`. The ID must match a declared entry in `[plugins]`. During managed startup the launcher copies the reviewed files to `plugins/<plugin-id>/` next to the plugin DLL and retains their relative paths for the session. Paths and file digests are part of package approval. Keep the tree within 512 entries and relative paths within 180 characters. Use ASCII letters, digits, dot, space, underscore and hyphen in names. The launcher checks the tree for reparse points, case aliases and Windows device names.

The staged asset directory is for native plugin use. For gameplay data, use the relevant RONModBase claim so the accepted data participate in the multiplayer fingerprint.

### Prepare a native rules file

Build a complete rules file from explicit fragments and a chosen base. Supply the packages in merge order. For an overlapping attribute the later fragment wins, and the tool prints the winning package ID and final value. The output path is explicit and existing different content is protected.

~~~powershell
.\RONModBaseMods.exe build-rules .\Vanilla\rules.xml .\MyPackage\Data\rules.xml .\mods\MoreFarms
~~~

Use the resulting `Data/rules.xml` as a normal RoN asset. The native package layout and how the game selects that package determine its use in each mode. The command can prepare the same data for a regular override package without relying on the existing additive Solo hook.

Use `combine-xml` to prepare a complete local XML combination from two or more directories in load order. The first path is the game directory containing the base `Data` files. The second is the destination mod directory, such as a staging folder outside the game. The command writes a new package and applies the same default conflict suggestions as the Workshop dialog.

~~~powershell
.\RONModBaseMods.exe combine-xml .\Game .\Staging "My combination" .\ModA .\ModB
~~~

<a name="deutsch"></a>

# RONModBase-Modpakete

Die native Paketstruktur und `info.xml` bleiben dort, wo das Spiel sie erwartet. RONModBase liest seine Metadaten aus `ronfixes-info.xml` im Paketstamm. Das Format gilt für lokale Ordner und Workshop-Kopien. Die Datei weist dem Spiel keine zusätzlichen Dateipfade zu. [Paketbeispiele](../examples/mod-packages/) · [Additive Regeln](Additive_Mods.md)

- `id` ist eine dauerhafte ASCII-Kennung in Kleinbuchstaben, etwa `example.more_farms`. Nach dem ersten Buchstaben sind Ziffern, Punkte, Unterstriche und Bindestriche erlaubt. Lokale und abonnierte Kopien dürfen dieselbe ID tragen. Pro Auswahl ist eine Kopie zulässig. `version` verwendet SemVer.
- `networkMode` ist Pflicht. `0` bedeutet rein lokal und erlaubt unterschiedliche Versionen je Teilnehmer. `1` bedeutet, dass alle Teilnehmer den wirksamen Inhalt brauchen. Unterschiedliche Modi derselben ID werden auch bei gleicher Version gemeldet.
- `AFFECTS` beschreibt betroffene Bereiche wie Kampagne, CtW, Szenario, Editor, Multiplayer, Save oder Replay. Eigene Kennungen sind möglich. Diese Angaben verändern die Modauswahl des Spiels nicht und sperren keine Spielmodi.
- `DEPENDENCIES` erlaubt optionale, inklusive Versionsgrenzen. Fehlende Pakete, Zyklen und ungültige Kombinationen meldet der Validator. Die angegebene Reihenfolge bleibt sichtbar und wird nicht automatisch umsortiert.

## Prüfung und Austausch

Mit `RONModBaseMods.exe inspect` prüfst du eine ausdrücklich ausgewählte Liste von Paketordnern und siehst überlappende Pfade. `capture` schreibt die Auswahl in eine lokale Snapshot-Datei. `compare` vergleicht zwei solcher Dateien und nennt Abweichungen. Die Beispielbefehle und Optionen stehen im [englischen Abschnitt](#inspect-compare-and-archive). Ein separat ausgewähltes BHS-Skript, wirksame Regeln, synchronisierte Host-Einstellungen und aktive Gameplay-Funktionen können als zusätzliche Eingaben erfasst werden.

Mit `build-rules` lassen sich Regelfragmente vor dem Spielstart in eine vollständige native `Data/rules.xml` schreiben. So kann dieselbe Datei über die normale RoN-Paketauflösung genutzt werden. Der Befehl meldet Konflikte und schützt vorhandene Dateien mit anderem Inhalt.

Mit `--artifact` lässt sich die Momentaufnahme an den fertig geschriebenen Spielstand oder Replay binden. `verify-artifact` prüft die Dateizuordnung. Die Snapshot-Datei liegt getrennt vom Spielstand. Der Vergleich wirkt auf die expliziten Eingaben. Die [Engine-Beobachtung](Mod_Observation.md) kann tatsächlich beobachtete Dateizugriffe automatisch einem Save oder Replay zuordnen.

### Automatischer Lobby-Abgleich

Das Standardprofil vergleicht in PlayFab-Lobbys deklarierte `NetworkMode=1`-Pakete und geladene native Pflicht-DLLs einschließlich ihrer wirksamen Pflichtfeatures und Pflichtoptionen. Der Lobbychat meldet abweichende Versionen oder Inhalte. In diesem Fall gleiche die Pflichtmods ab und starte RoN neu. Eine fehlende oder inkompatible RONModBase-Bestätigung sperrt den Start im Standardprofil. Der Lobbychat nennt den Sperrgrund und zeigt bis zu vier verschiedene betroffene Mods mit Name, Mod-ID oder Workshop-ID und jeweiligem Grund. Weitere Abweichungen stehen im Launcher-Protokoll. Das Spiel zeigt den vollständigen Dateipfad an. Liefert ein Mitspieler keine vollständige Modliste, lassen sich die lokalen Inventare in den Protokollen beider Spieler vergleichen. Quickmatch zeigt den Sperrgrund und den Dateinamen des Protokolls. Solange das Suchfenster geöffnet bleibt, folgen die Pfadabschnitte. Detaillierte Modlisten werden nur bei bestätigten Konflikten gesendet und nach deren Ende wieder entfernt.

Bei vollständig teilnehmenden Clients stimmt die Lobby vor dem Start über den aktuellen Fingerabdruck ab. Der berücksichtigt auch Aktivierung, Inhalt und Reihenfolge der Pakete im Spiel. Aktive Datenmods ohne Kennzeichnung gelten als Pflichtinhalt. Starte das Spiel nach Änderungen an Paketdateien am selben Pfad neu. Eine gleichnamige `.ronmods`-Datei neben der Profil-INI ist für zusätzliche synchronisierte Inhalte optional. [Genauer Ablauf](#exchange-fingerprints-in-a-multiplayer-lobby)

## Native Plugins

Lege zur lokalen Verteilung einen Ordner mit der stabilen Paket-ID ins ZIP. Der Ordner enthält `ronmodbase-mod.ini` und `plugins/`. Spieler entpacken das ZIP nach `patch-mods/` und aktivieren es im Starter. Verwende das [Workshop-Beispiel](Workshop.md#native-pakete-erstellen) als Vorlage und benenne das lokale Manifest entsprechend. Beide Quellen desselben Mods verwenden dieselbe Paket-ID. [RoNFixes](https://github.com/Serpens66/RoNFixes) zeigt die Paketierung in einem eigenständigen Projekt.

Lokale Patch-Pakete können unter `plugin-assets/<plugin-id>/` XML- und TGA-Dateien für ein deklariertes Plugin mitliefern. Der Launcher prüft relative Pfade und Inhalte bei der Paketfreigabe. Beim Start stellt er die Dateien mitsamt Unterordnern unter `plugins/<plugin-id>/` neben der freigegebenen DLL bereit. Für den Mehrspielerabgleich meldet das Plugin spielrelevante Daten weiter über die zuständigen Host-Dienste. [Dateivertrag und englische Anleitung](#local-native-plugin-assets)

Verwende für neue native Pakete die [Regeln im Format 4](Launcher_Rules.md).

Unter `[package]` stehen optional `name` für den Anzeigenamen und `requires` oder `conflicts` für kommagetrennte Paket-IDs. Diese Angaben gelten für die Paketauswahl. Für die Vorbereitungsreihenfolge der Plugins gelten die Voraussetzungen im SDK und die deklarierten Abhängigkeiten. In einem lokalen ZIP ermöglicht `github=OWNER/REPO` die Versionsprüfung anhand stabiler SemVer-Tags wie `v1.2.3`. Unter `homepage` kannst du die HTTPS-Adresse einer Seite auf Nexus Mods oder ModDB angeben. Workshop-Format 1 akzeptiert seine bisherigen Felder. Workshop-Manifeste mit optionalen Anzeige- und Kompatibilitätsangaben verwenden Format 2. Steam liefert Workshop-Updates. Abos mit Paketabhängigkeiten oder Konfliktangaben werden über den Mod-Manager gestartet.

Eine vertrauenswürdige Win32-DLL kann über `[plugins]` im Profil für den Spielstart und „Assets neu laden“ aktiviert werden. Bei `example=true` lädt RONModBase die Datei `plugins/example.dll` relativ zur verwendeten INI. Ein Plugin kann über `exclusive_capability` einen Dienst wie `extra_nation` für einen einzigen Anbieter reservieren. [V1-Header](../include/RoNFixes/plugins.h) · [Ablauf und Profilbeispiel](#start-a-native-plugin) · [Vorbereitungsreihenfolge und optionale Hook-Gruppen](Native_Hooks.md#vorbereitungsreihenfolge-und-optionale-hook-gruppen)

Beim Vorbereiten prüft das Plugin seinen Zielbuild und reicht seine Start-Hooks über `submit_hook` ein. Der Host prüft alle Pläne gemeinsam auf Byteabweichungen und Überschneidungen. Dann installiert er die Hooks und ruft `start` auf. Bei einem Fehler nimmt der Host die Hooks vor dem optionalen Aufräumaufruf `abort` zurück. Erst nach erfolgreichem Bootstrap gibt der Launcher das Spiel frei.

Verwende `AllesAus.ini` als Ausgangspunkt für einen isolierten Plugin-Test. Unter `[plugins]` wählst du installierte DLLs. `[fixes]` enthält die Einstellungen für Kompatibilitätsdienste und Plugins. Mit `game_restart=true` unter `[fixes]` behält „Assets neu laden“ das aktive Profil bei. Ein Plugin kann seine Optionen per `feature_enabled` lesen. Gruppen geben ihre global eindeutigen IDs im nullterminierten Feld `features` an und melden den Zustand über `feature_status`. Der Deskriptormodus ist die Voreinstellung. Der Export `RoNFixesGetPluginNetworkModeV1` kann einzelne Features abweichend kennzeichnen. In den Installationsfingerabdruck fließen der DLL-Hash und die wirksamen Pflichtfeatures ein, einschließlich der Features aus einem Gesamtmodul. [Erweiterungsvertrag](Architecture.md#deutsch)
