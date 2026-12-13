[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# RONModBase

RONModBase is the mod host for **Rise of Nations: Extended Edition**, Steam build **14787288** (June 2024). It coordinates native plugins, validates hook plans and reports overlaps. Its standard profile restores the saved local mod state before the first menu loads, resolves separately selected local Solo scripts, preserves the active profile through Reload Assets and compares declared gameplay mods in PlayFab lobbies. Optional services include combining rule fragments and recording observed mod usage. [Compatibility and game build](docs/Game_Build_And_Local_Mods.md) · [Package format](docs/Mod_Packages.md).

## Install and start

1. Download the [RONModBase release package](https://github.com/Serpens66/RONModBase/releases) named **RONModBase-Portable.zip** or [build the package from source](docs/Build_and_Packaging.md) if a binary release is unavailable. Extract the package to a writable folder of your choice. Keep this folder outside the Steam game installation.
2. Start Steam and sign in. On Windows, double-click **Start-RONModBase.cmd**. On Linux, run **Start-RONModBase** from the Proton package. Both look for the supported game build. [Linux requirements and troubleshooting](docs/Linux_Steam_Proton.md).
3. To add the optional [RoNFixes bug fixes](https://github.com/Serpens66/RoNFixes), extract the corresponding add-on archive into the same folder and run **Start-RoNFixes.cmd** on Windows or **Start-RoNFixes** on Linux. Each shortcut selects its own profile.

The regular Steam **Play** button starts the unmodified game. The Windows starter accepts `-Game "D:\Games\Rise of Nations\riseofnations.exe"` to specify a separate matching game path. To choose another INI in the RONModBase folder, use `-Profile filename.ini` on Windows or `-profile filename.ini` on Linux. [Profiles and logs](docs/Portable_Release.md).

### Steam Workshop

Subscribe to ordinary XML and BHS packages through Steam and select them in the game as usual. The Workshop-enabled starter also finds subscribed native add-ons and asks you to approve their content before loading. Native add-ons are still available as local archives. [Workshop setup and package format](docs/Workshop.md).

## Build or write a mod

[Build the Win32 host and package it](docs/Build_and_Packaging.md) or use the [plugin interface](docs/Mod_Packages.md#start-a-native-plugin) to build your own native plugin. See the [runtime contract](docs/Architecture.md), [native hook guide](docs/Native_Hooks.md#english) and [shared context callbacks](docs/Mod_Observation.md#win32-context-callbacks). [Additive rule mods](docs/Additive_Mods.md) cover data-only fragments. For subscription distribution, follow the [native Workshop guide](docs/Workshop.md#author-a-native-package).

RONModBase is released under the [MIT License](LICENSE), with separately licensed [dependencies](third_party/Versions.md).

[In-game mod settings](docs/Mod_Settings.md) cover configurable XML and BHS packages and native startup options.

## Credits

The host and compatibility features originated in [RoNFixes](https://github.com/Serpens66/RoNFixes/tree/ab2f8ce97ca9c96177779953b243b6d46b94d57b), which records the research, reports and individual contributors. MHLoppy and the CBP contributors provided historical launcher-plugin and mod manager cases. Tark and O`Bomb Yo`Momma reported assets from disabled mods. Cristian Anastasescu and Rj Simas supplied the RON Revived camera ownership case, and StackAndPointer supplied the Remastered early-start and extra-nation plugin pilot. [CBP SDK](https://github.com/MHLoppy/CBP-SDK) · [RON Revived](https://github.com/anastasescucristian93-max/RON-Revived/tree/7c35c2ab8b46ec54ce5f44c1ea6b0d935bedbf09) · [Remastered](https://github.com/StackAndPointer/Rise-of-Nations-Remastered-Edition/tree/8046ba4f19deb56c0cbf6807f41e58ffd5095c4f).

---

<a name="deutsch"></a>

# RONModBase

RONModBase ist die Mod-Basis für **Rise of Nations: Extended Edition**, Steam-Build **14787288** (Juni 2024). Sie koordiniert native Plugins, prüft Hook-Pläne und meldet Überschneidungen. Das Standardprofil übernimmt den gespeicherten Zustand lokaler Mods vor dem ersten Menü, findet separat ausgewählte lokale Solo-Skripte, behält beim Neuladen der Assets das Profil bei und gleicht deklarierte spielrelevante Mods in PlayFab-Lobbys ab. Optional kann die Basis Regelteilmods kombinieren und beobachtete Dateizugriffe protokollieren. [Kompatibilität und Spielbuild](docs/Game_Build_And_Local_Mods.md) · [Paketformat](docs/Mod_Packages.md#deutsch).

## Installieren und starten

1. Lade das [RONModBase-Release](https://github.com/Serpens66/RONModBase/releases) **RONModBase-Portable.zip** herunter. Falls noch kein Binärpaket verfügbar ist, [baue es aus dem Quellcode](docs/Build_and_Packaging.md#deutsch). Entpacke das Paket in einen eigenen beschreibbaren Ordner außerhalb der Steam-Spielinstallation.
2. Öffne Steam und melde dich an. Öffne unter Windows **Start-RONModBase.cmd**, unter Linux **Start-RONModBase** aus dem Proton-Paket. Beide Starter suchen den unterstützten Spielbuild. [Linux-Voraussetzungen und Fehlerbehebung](docs/Linux_Steam_Proton.md#deutsch).
3. Für die optionalen [RoNFixes-Spielfixes](https://github.com/Serpens66/RoNFixes) entpacke das passende Zusatzpaket in denselben Ordner. Öffne unter Windows **Start-RoNFixes.cmd**, unter Linux **Start-RoNFixes**. Jeder Starter wählt sein Profil.

Die normale Steam-Schaltfläche **Spielen** startet das Originalspiel. Mit `-Game "D:\Spiele\Rise of Nations\riseofnations.exe"` kannst du dem Windows-Starter eine andere passende Spiel-EXE übergeben. Wähle eine andere INI im RONModBase-Ordner mit `-Profile datei.ini` unter Windows oder `-profile datei.ini` unter Linux. [Profile und Logs](docs/Portable_Release.md#deutsch).

### Steam Workshop

Gewöhnliche XML- und BHS-Pakete abonnierst du über Steam und wählst sie wie gewohnt im Spiel. Der Workshop-fähige Starter erkennt auch abonnierte native Zusatzpakete und fragt vor dem Laden nach deiner Freigabe. Du kannst native Zusatzpakete weiterhin aus lokalen Archiven installieren. [Workshop-Einrichtung und Paketformat](docs/Workshop.md#deutsch).

### Mod-Einstellungen

[Mod-Einstellungen im Spiel](docs/Mod_Settings.md#deutsch) ermöglichen konfigurierbare XML- und BHS-Pakete und Startwerte für native Plugins.

## Selbst bauen oder Mods erstellen

[Bauanleitung für Win32 und Release-Pakete](docs/Build_and_Packaging.md#deutsch) · [Plugin-Schnittstelle](docs/Mod_Packages.md#native-plugins) · [Laufzeitvertrag](docs/Architecture.md#deutsch) · [Native Hooks und Buildwechsel](docs/Native_Hooks.md#deutsch) · [Gemeinsame Kontext-Callbacks](docs/Mod_Observation.md#kontext-callbacks) · [Additive Regelmods](docs/Additive_Mods.md#deutsch). Für die Verteilung per Abo gilt der [Leitfaden für native Workshop-Pakete](docs/Workshop.md#native-pakete-erstellen).

RONModBase steht unter der [MIT-Lizenz](LICENSE). Die [Abhängigkeiten](third_party/Versions.md#deutsch) behalten ihre jeweiligen Lizenzen.

## Credits

Die Basis stammt aus [RoNFixes](https://github.com/Serpens66/RoNFixes/tree/ab2f8ce97ca9c96177779953b243b6d46b94d57b). Dort sind die ursprünglichen Beiträge und Nachweise verzeichnet. MHLoppy und das CBP-Team lieferten Praxisbeispiele für Launcher-Plugins und den Mod Manager. Tark und O`Bomb Yo`Momma meldeten geladene Dateien aus deaktivierten Mods. Cristian Anastasescu und Rj Simas lieferten den RON-Revived-Fall zur Kamerazuständigkeit, StackAndPointer den Remastered-Pilotfall zu Spielstart und zusätzlicher Nation. [CBP SDK](https://github.com/MHLoppy/CBP-SDK) · [RON Revived](https://github.com/anastasescucristian93-max/RON-Revived/tree/7c35c2ab8b46ec54ce5f44c1ea6b0d935bedbf09) · [Remastered](https://github.com/StackAndPointer/Rise-of-Nations-Remastered-Edition/tree/8046ba4f19deb56c0cbf6807f41e58ffd5095c4f).
