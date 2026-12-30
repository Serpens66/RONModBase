[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# RONModBase

RONModBase is the mod host for **Rise of Nations: Extended Edition**, Steam build **14787288** (June 2024). It coordinates native plugins, validates hook plans and reports overlaps. Its standard profile restores the saved local mod state before the first menu loads, resolves separately selected local Solo scripts, preserves the active profile through Reload Assets and compares declared gameplay mods in PlayFab lobbies. The standard profile also enables the in-game settings editor, XML combinations and the Workshop check. Only diagnostics are off. Both XML combinations and the Workshop check must match across players. [Compatibility and game build](docs/Game_Build_And_Local_Mods.md) · [Package format](docs/Mod_Packages.md).

## Install and start

1. Download the Windows ZIP or Linux Steam Proton archive from [RONModBase Releases](https://github.com/Serpens66/RONModBase/releases). Extract it into a writable folder outside the Steam game installation. You can also [build it from source](docs/Build_and_Packaging.md).
2. Open Steam and sign in. Double-click **Start-RONModBase.cmd** on Windows or **Start-RONModBase** on Linux. Click **Play** in the Mod Manager. [Linux requirements and troubleshooting](docs/Linux_Steam_Proton.md).
3. For optional [RoNFixes](https://github.com/Serpens66/RoNFixes/releases), use **Add mods → Open mods folder** in the manager. Extract the RoNFixes ZIP there, refresh the list and enable RoNFixes.

Steam's regular **Play** button starts the unmodified game. See the [portable guide](docs/Portable_Release.md) for quick start, updates, older profiles and logs.

### Steam Workshop

Subscribe to ordinary XML and BHS packages through Steam and select them in the game as usual. The Workshop-enabled starter also finds subscribed native add-ons and asks you to approve their content before loading. Native add-ons are still available as local archives. [Workshop setup and package format](docs/Workshop.md).

[Optional larger address space (LAA)](docs/Large_Address_Aware.md) uses an exactly validated sibling executable and leaves the original intact. The setting defaults off and must match in multiplayer.

## Build or write a mod

[Build the Win32 host and package it](docs/Build_and_Packaging.md) or use the [plugin interface](docs/Mod_Packages.md#start-a-native-plugin) to build your own native plugin. See the [runtime contract](docs/Architecture.md), [native hook guide](docs/Native_Hooks.md#english) and [shared context callbacks](docs/Mod_Observation.md#win32-context-callbacks). [Additive rule mods](docs/Additive_Mods.md) cover data-only fragments. For subscription distribution, follow the [native Workshop guide](docs/Workshop.md#author-a-native-package).

RONModBase is released under the [MIT License](LICENSE), with separately licensed [dependencies](third_party/Versions.md).

[Startup recovery](docs/Startup_Recovery.md) · [Named presets](docs/Named_Presets.md)

[In-game mod settings](docs/Mod_Settings.md) cover configurable XML and BHS packages and native startup options.

## Credits

The host and compatibility features originated in [RoNFixes](https://github.com/Serpens66/RoNFixes/tree/ab2f8ce97ca9c96177779953b243b6d46b94d57b), which records the research, reports and individual contributors. MHLoppy and the CBP contributors provided historical launcher-plugin and mod manager cases. Tark and O`Bomb Yo`Momma reported assets from disabled mods. Cristian Anastasescu and Rj Simas supplied the RON Revived camera ownership case, and StackAndPointer supplied the Remastered early-start and extra-nation plugin pilot. [CBP SDK](https://github.com/MHLoppy/CBP-SDK) · [RON Revived](https://github.com/anastasescucristian93-max/RON-Revived/tree/7c35c2ab8b46ec54ce5f44c1ea6b0d935bedbf09) · [Remastered](https://github.com/StackAndPointer/Rise-of-Nations-Remastered-Edition/tree/8046ba4f19deb56c0cbf6807f41e58ffd5095c4f).

---

<a name="deutsch"></a>

# RONModBase

RONModBase ist die Mod-Basis für **Rise of Nations: Extended Edition**, Steam-Build **14787288** (Juni 2024). Sie koordiniert native Plugins, prüft Hook-Pläne und meldet Überschneidungen. Das Standardprofil übernimmt den gespeicherten Zustand lokaler Mods vor dem ersten Menü, findet separat ausgewählte lokale Solo-Skripte, behält beim Neuladen der Assets das Profil bei und gleicht deklarierte spielrelevante Mods in PlayFab-Lobbys ab. Auch der Einstellungseditor im Spiel, XML-Kombinationen und die Workshop-Prüfung sind standardmäßig aktiv. Nur die Diagnose ist aus. XML-Kombinationen und Workshop-Prüfung müssen bei allen Mitspielern gleich eingestellt sein. [Kompatibilität und Spielbuild](docs/Game_Build_And_Local_Mods.md) · [Paketformat](docs/Mod_Packages.md#deutsch).

## Installieren und starten

1. Lade das Windows-ZIP oder das Linux-Archiv für Steam und Proton aus den [RONModBase-Releases](https://github.com/Serpens66/RONModBase/releases) herunter. Entpacke es in einen beschreibbaren Ordner außerhalb der Steam-Spielinstallation. Du kannst RONModBase auch [aus dem Quellcode bauen](docs/Build_and_Packaging.md#deutsch).
2. Öffne Steam und melde dich an. Doppelklicke unter Windows auf **Start-RONModBase.cmd** oder unter Linux auf **Start-RONModBase**. Klicke im Mod-Manager auf **Spielen**. [Linux-Voraussetzungen und Fehlerbehebung](docs/Linux_Steam_Proton.md#deutsch).
3. Für [RoNFixes](https://github.com/Serpens66/RoNFixes/releases) klicke im Manager auf **Mods hinzufügen → Mod-Ordner öffnen**. Entpacke das RoNFixes-ZIP dort, aktualisiere die Liste und aktiviere RoNFixes.

Steams reguläre Schaltfläche **Spielen** startet das Originalspiel. Der [Leitfaden](docs/Portable_Release.md#deutsch) beschreibt den Schnellstart, Updates, ältere Profile und Protokolle.

### Steam Workshop

Gewöhnliche XML- und BHS-Pakete abonnierst du über Steam und wählst sie wie gewohnt im Spiel. Der Workshop-fähige Starter erkennt auch abonnierte native Zusatzpakete und fragt vor dem Laden nach deiner Freigabe. Du kannst native Zusatzpakete weiterhin aus lokalen Archiven installieren. [Workshop-Einrichtung und Paketformat](docs/Workshop.md#deutsch).

### Mod-Einstellungen

[Startwiederherstellung](docs/Startup_Recovery.md#deutsch) · [Benannte Vorlagen](docs/Named_Presets.md#deutsch)

[Mod-Einstellungen im Spiel](docs/Mod_Settings.md#deutsch) ermöglichen konfigurierbare XML- und BHS-Pakete und Startwerte für native Plugins.

[Optional größerer Adressraum (LAA)](docs/Large_Address_Aware.md#optional-größerer-adressraum-laa) nutzt eine exakt geprüfte zusätzliche EXE und erhält das Original. Der Schalter ist standardmäßig aus und muss im Mehrspieler übereinstimmen.

## Selbst bauen oder Mods erstellen

[Bauanleitung für Win32 und Release-Pakete](docs/Build_and_Packaging.md#deutsch) · [Plugin-Schnittstelle](docs/Mod_Packages.md#native-plugins) · [Laufzeitvertrag](docs/Architecture.md#deutsch) · [Native Hooks und Buildwechsel](docs/Native_Hooks.md#deutsch) · [Gemeinsame Kontext-Callbacks](docs/Mod_Observation.md#kontext-callbacks) · [Additive Regelmods](docs/Additive_Mods.md#deutsch). Für die Verteilung per Abo gilt der [Leitfaden für native Workshop-Pakete](docs/Workshop.md#native-pakete-erstellen).

RONModBase steht unter der [MIT-Lizenz](LICENSE). Die [Abhängigkeiten](third_party/Versions.md#deutsch) behalten ihre jeweiligen Lizenzen.

## Credits

Die Basis stammt aus [RoNFixes](https://github.com/Serpens66/RoNFixes/tree/ab2f8ce97ca9c96177779953b243b6d46b94d57b). Dort sind die ursprünglichen Beiträge und Nachweise verzeichnet. MHLoppy und das CBP-Team lieferten Praxisbeispiele für Launcher-Plugins und den Mod Manager. Tark und O`Bomb Yo`Momma meldeten geladene Dateien aus deaktivierten Mods. Cristian Anastasescu und Rj Simas lieferten den RON-Revived-Fall zur Kamerazuständigkeit, StackAndPointer den Remastered-Pilotfall zu Spielstart und zusätzlicher Nation. [CBP SDK](https://github.com/MHLoppy/CBP-SDK) · [RON Revived](https://github.com/anastasescucristian93-max/RON-Revived/tree/7c35c2ab8b46ec54ce5f44c1ea6b0d935bedbf09) · [Remastered](https://github.com/StackAndPointer/Rise-of-Nations-Remastered-Edition/tree/8046ba4f19deb56c0cbf6807f41e58ffd5095c4f).
