[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# Run RONModBase

1. Download the Windows ZIP or the Linux Steam Proton archive from [RONModBase Releases](https://github.com/Serpens66/RONModBase/releases). Extract it into one writable folder outside the Steam game installation.
2. Open Steam and sign in. Double-click **Start-RONModBase.cmd** on Windows or **Start-RONModBase** on Linux. RONModBase verifies the June 2024 game build (Steam build 14787288). [Linux requirements](Linux_Steam_Proton.md).
3. Choose **Play** in the Mod Manager. Steam's regular **Play** button starts the game without RONModBase.

On Windows you can also double-click `RONModBaseLauncher.exe` in the complete package. With no arguments it uses the same PowerShell starter as the CMD file. The starter checks Steam for Rise of Nations: Extended Edition from June 2024 (build 14787288). If no compatible installation is found, the message lists the detected Steam builds. The starter does not change the Steam branch.

## Install, switch or remove a patch mod

In the manager select **Open patch mods folder**. Extract the [RoNFixes ZIP](https://github.com/Serpens66/RoNFixes/releases) there so that `patch-mods/serp.ronfixes/ronmodbase-mod.ini` exists. Refresh the list and enable RoNFixes. To remove it, disable it first, then move the `serp.ronfixes` folder out of `patch-mods` while the game is closed. For [native Workshop mods](Workshop.md), subscribe in Steam and enable the downloaded package in this same list. Manage ordinary XML and BHS Workshop content in the game.

## Language and settings

The Windows launcher follows the Windows display language. The Linux starter uses the message locale. Both support German and otherwise default to English. To choose English for one launch, run `Start-RONModBase.cmd -Language en` on Windows or `RONMODBASE_LANG=en ./Start-RONModBase` on Linux. Use `de` for German. The manager and launch report follow this choice. The game has its own language setting.

Starting with 0.3.1, the settings folder under `%LOCALAPPDATA%\RONModBase\Launcher` uses a 20-character ID per installation. The standard profile uses `Features.ini`. After updating, select your local mods and settings again and review their approvals. Old settings folders are left untouched.

## Quick start and updates

Choose **Play directly next time** to start after a short countdown. Use **Manage mods** or press Esc during the countdown to open the full manager. The manager stores this preference in `Launcher.ini` in the user settings folder. **Open settings folder** takes you there. To turn the countdown off in the file, set `quick_start=false` under `[launcher]`.

Choose **Check all for updates** to check GitHub releases for RONModBase and supported mods. You can also select a package and choose **Check selected for update**. Open the release page to get the ZIP. Close the game and the manager before updating. For a patch mod, replace its complete folder in `patch-mods`. For a RONModBase update, unpack the new base into the same folder and carry over your own fixes and other overrides from a backup of `RONModBase.ini`. The selection is stored separately from the release. You will be asked to approve changed mod files.

## Use an older profile

A previous installation with `RoNFixes.ini` and its own plug-in DLLs can still start that profile using the older shortcut, `-Profile RoNFixes.ini` on Windows or `-profile RoNFixes.ini` on Proton. To move to the manager, install the new RoNFixes ZIP, enable it, and copy any deliberate RoNFixes `[fixes]` overrides to `RONModBase.ini`. For example, copy a multiplayer fix you explicitly disabled. Leave the base's options to its own profile. Keep the old explicit profile if you need custom per-DLL selections. Managed packages supply their own list of DLLs.

Use `-Game` on Windows to point to a separate matching game executable. Windows logs are in `logs` beside the profile. See the [Proton guide](Linux_Steam_Proton.md) for Linux logs.

---

<a name="deutsch"></a>

# RONModBase verwenden

1. Lade auf der Seite der [RONModBase-Releases](https://github.com/Serpens66/RONModBase/releases) das Windows-ZIP oder das Linux-Archiv für Steam und Proton herunter. Entpacke es in einen beschreibbaren Ordner außerhalb der Steam-Spielinstallation.
2. Öffne Steam und melde dich an. Doppelklicke unter Windows auf **Start-RONModBase.cmd** oder unter Linux auf **Start-RONModBase**. RONModBase prüft den Spielbuild von Juni 2024 (Steam-Build 14787288). [Linux-Voraussetzungen](Linux_Steam_Proton.md#deutsch).
3. Klicke im Mod-Manager auf **Spielen**. Steams reguläre Schaltfläche **Spielen** startet das Spiel ohne RONModBase.

Unter Windows kannst du im vollständigen Paket auch `RONModBaseLauncher.exe` doppelklicken. Ohne Argumente verwendet die EXE denselben PowerShell-Starter wie die CMD-Datei. Der Starter prüft, ob Rise of Nations: Extended Edition vom Juni 2024 (Build 14787288) in Steam installiert ist. Falls keine passende Installation vorliegt, nennt die Meldung die erkannten Steam-Builds. Der Steam-Branch bleibt unverändert.

## Patch-Mods installieren, wechseln oder entfernen

Wähle im Manager **Patch-Mods-Ordner öffnen**. Entpacke das [RoNFixes-ZIP](https://github.com/Serpens66/RoNFixes/releases) dort, sodass `patch-mods/serp.ronfixes/ronmodbase-mod.ini` existiert. Aktualisiere die Liste und aktiviere RoNFixes. Zum Entfernen deaktiviere es zuerst. Verschiebe dann bei geschlossenem Spiel den Ordner `serp.ronfixes` aus `patch-mods`. [Native Workshop-Mods](Workshop.md#deutsch) abonnierst du über Steam und aktivierst das heruntergeladene Paket anschließend in derselben Liste. Gewöhnliche XML- und BHS-Workshop-Inhalte verwaltest du im Spiel.

## Sprache und Einstellungen

Der Windows-Starter folgt der Windows-Anzeigesprache, der Linux-Starter der Sprache für Systemmeldungen. Beide verwenden Deutsch oder andernfalls Englisch. Für einen Start auf Englisch verwende unter Windows `Start-RONModBase.cmd -Language en`, unter Linux `RONMODBASE_LANG=en ./Start-RONModBase`. Mit `de` wählst du Deutsch. Die Auswahl gilt auch für den Manager und den Startbericht. Die Sprache des Spiels bleibt unabhängig davon.

Ab 0.3.1 verwendet der Einstellungsordner unter `%LOCALAPPDATA%\RONModBase\Launcher` eine Kennung mit 20 Zeichen pro Installation. Das Standardprofil verwendet `Features.ini`. Wähle deine lokalen Mods und Einstellungen nach dem Update erneut und prüfe die Freigaben. Alte Einstellungsordner bleiben unberührt.

## Schnellstart und Updates

Wähle **Künftig direkt spielen**, um nach einem kurzen Countdown zu starten. Während des Countdowns öffnest du den Manager über **Mods verwalten** oder mit Esc. Der Manager speichert diese Einstellung in `Launcher.ini` im persönlichen Einstellungsordner. **Einstellungsordner öffnen** führt dich dorthin. In der Datei schaltest du den Countdown mit `quick_start=false` unter `[launcher]` aus.

Über **Alle auf Updates prüfen** prüfst du GitHub-Releases für RONModBase und unterstützte Mods. Für einen einzelnen Eintrag wähle **Auswahl auf Update prüfen**. Auf der Release-Seite findest du das ZIP. Beende Spiel und Manager vor dem Aktualisieren. Ersetze bei einem Patch-Mod den gesamten Unterordner in `patch-mods`. Für ein Update von RONModBase entpacke die Basis in denselben Ordner und übernimm eigene Fix-Schalter und andere Anpassungen aus einer Sicherung deiner `RONModBase.ini`. Die Mod-Auswahl liegt getrennt von den Release-Dateien. Geänderte Mod-Dateien gibst du beim nächsten Start erneut frei.

## Ein älteres Profil weiterverwenden

Eine vorhandene Installation mit `RoNFixes.ini` und den zugehörigen Plugin-DLLs kann dieses Profil weiterhin über die ältere Verknüpfung oder mit `-Profile RoNFixes.ini` unter Windows beziehungsweise `-profile RoNFixes.ini` unter Proton starten. Für den Umstieg installiere und aktiviere das neue RoNFixes-ZIP. Übernimm bewusst geänderte RoNFixes-Werte aus `[fixes]` in deine `RONModBase.ini`, etwa einen bewusst ausgeschalteten Mehrspielerfix. Die Optionen der Basis verwaltet ihr eigenes Profil. Wenn du einzelne DLLs wie bisher über `[plugins]` auswählst, verwende dein bisheriges Profil weiter. Ein verwaltetes Paket liefert seine eigene DLL-Liste.

Unter Windows kannst du mit `-Game` eine separate passende Spiel-EXE auswählen. Windows-Protokolle liegen in `logs` neben dem Profil. Die [Proton-Anleitung](Linux_Steam_Proton.md#deutsch) beschreibt den Linux-Protokollpfad.
