[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# Run RONModBase

1. Download the Windows ZIP or the Linux Steam Proton archive from [RONModBase Releases](https://github.com/Serpens66/RONModBase/releases). Extract it into one writable folder outside the Steam game installation.
2. Open Steam and sign in. Double-click **Start-RONModBase.cmd** on Windows or **Start-RONModBase** on Linux. RONModBase verifies the June 2024 game build (Steam build 14787288). [Linux requirements](Linux_Steam_Proton.md).
3. Choose **Play** in the Mod Manager. Steam's regular **Play** button starts the game without RONModBase.

On Windows you can also double-click `RONModBaseLauncher.exe` in the complete package. With no arguments it uses the same PowerShell starter as the CMD file. The starter checks Steam for Rise of Nations: Extended Edition from June 2024 (build 14787288). If no compatible installation is found, the message lists the detected Steam builds. The starter does not change the Steam branch.

## Optional Steam launch on Windows

For stock EE 14787288 with local_mod_startup enabled, the launcher can accept the Steam lobby argument at startup. To try the integration, save your previous Steam launch options and substitute the actual path to the launcher from this build in the game's launch options.

    "D:\Mods\RONModBase\RONModBaseLauncher.exe" --steam %command%

This routes ordinary Play through the manager too. Restore your previous options to undo it. The adapter accepts riseofnations.exe or patriots.exe with no arguments or a single `+connect_lobby ID`. The portable starter still verifies the game. A direct lobby launch with an installed Workshop package passed a two-PC test using a verified Steam lobby ID. Steam's own invitation UI and command substitution still need end-to-end testing.

## Install, switch or remove a patch mod

In the manager select **+ → Open mods folder**. Extract the [RoNFixes ZIP](https://github.com/Serpens66/RoNFixes/releases) there so that `patch-mods/serp.ronfixes/ronmodbase-mod.ini` exists. Refresh the list and enable RoNFixes. To remove it, disable it first, then move the `serp.ronfixes` folder out of `patch-mods` while the game is closed. For [native Workshop mods](Workshop.md), subscribe in Steam and enable the downloaded package in this same list. Manage ordinary XML and BHS Workshop content in the game.

## Choose what to play

**Small screens.** The launcher adapts to the available space. Drag the window border to resize it. If the compact view still needs more room, scrollbars appear. Use Tab and Shift+Tab to move between controls. The view scrolls to follow the keyboard focus.

**Categories and groups.** A category checkbox toggles all matching settings. During a search, it only affects matches. A dash means some settings are on. Click once to enable the remaining settings, then again to disable all. Enabling preserves your choice between alternatives. Use the arrow to collapse or expand the list.

Indented settings belong to a group. The group checkbox always affects the entire group. For example, turn off just **AI air army cleanup** in the AI air raids group. The other twelve settings stay on and the group shows **Custom**. Required dependencies still apply. Click a setting to see which groups enable it and what it needs.

**Multiplayer.** The description tells you whether a setting must match across players or can be chosen individually. Use **Shared settings** and **Personal settings** to filter the list. A group can include shared settings even when you can choose the group switch independently.

1. Tick a mod you trust on the left. Use **+** to open the mods folder and **F5** to refresh the list.
2. Click a setting’s checkbox or press **Space** to toggle it. A tick means enabled. Blue highlighting marks rows selected for a batch action. Use **Edit…** under **Mod settings** for numeric values. Technical details and links to related settings appear below the description.
3. Select a category by its name, **Ctrl+click** individual rows or **Shift+click** a range. **Ctrl+A** selects search matches. **Selection → All gameplay settings** selects the normal switches for this mod. Choose **Enable** or **Disable** on the selection bar. Hidden selections count too. **×** clears your selection. Diagnostics are available separately under **Advanced**.
4. Click the decision count above the list and choose one option directly. For example, **Pathfinding** lets you keep the original behaviour or choose one of two extensions. Bulk enabling respects existing choices. For Great Lakes, choose the map data and keep individual maps selectable.
5. Click the change count to review your choices. **Ctrl+Z** undoes the last step. **Discard** restores your saved choices. **Apply** saves and **Play** saves and starts the game when ready. The arrow next to Play lets you start once without patch mods.
6. **Profiles → Save as…** saves the preview as a separate game profile with mods, switches, mod settings, LAA and variant choices. Select a different profile at the top and apply to switch. Language and quick start are shared. Manage ordinary data mods in the game.

**Save as…** copies the current startup values, the LAA choice and the requested switches of selected packages, including inherited defaults. Later edits to another profile leave this copy unchanged. The profile stores references to mods and scripts. It does not back up their files or grant permission to run changed packages.

**Switch presets for one mod.** Select the mod and open **Profiles → Switch presets**. Save the requested switches under a new name, load a preset into the preview or delete it. Presets are specific to the mod and installation source. Loading leaves activation, approvals, numeric settings and other mods untouched. Review missing dependencies before applying. If an update adds or removes switches, create a new preset.

### Use the host’s lobby settings

1. Start the game through RONModBase. In a regular multiplayer lobby the host automatically offers required launcher settings. Both players need a version with this feature and multiplayer verification enabled.
2. **Lobby settings** shows differences. You can reopen it from the RONModBase live status window. For local options the host can choose **Share full profile in this lobby**. Everyone in the lobby can then see these settings. Guests can opt into **Include local settings**.
3. Choose **Use after exiting and restart**. Note the lobby name, leave and exit the game normally within three minutes. Closing the transfer window or starting a match cancels the transfer. ModBase saves a separate profile such as **Multiplayer 1** and restarts if the selection is valid. Rejoin the same lobby manually. Your previous profile remains available in the launcher.

Older mods without explicit multiplayer settings may require manual comparison. No files or trust approvals are shared. Install matching mods yourself and check the data mods enabled in the game. Required settings take priority when lobby space is limited. Multiplayer verification checks loaded content again after you rejoin.

## Language and settings

Open **Options → Sprache / Language** and choose **English**, **Deutsch** or **Auto**. The manager switches immediately and remembers your choice for this installation. Auto follows the system language and uses English when German is unavailable. The game language is independent.

Starting with 0.3.1, the settings folder under `%LOCALAPPDATA%\RONModBase\Launcher` uses a 20-character ID per installation. The standard profile uses `Features.ini`. When upgrading from a version before 0.3.1, select your local mods and settings again and review their approvals. Old settings folders are left untouched.

## Quick start and updates

Choose **Options → Play directly next time** to start after a short countdown. Use **Manage mods** or press Esc during the countdown to open the full manager. The manager stores this preference in `Launcher.ini` in the user settings folder. **Options → Settings folder** takes you there. To turn the countdown off in the file, set `quick_start=false` under `[launcher]`.

Choose **Options → Updates and downloads → Check all updates** to check GitHub releases for RONModBase and supported mods. You can also select a package and choose **Check selected mod**. Open the release page to get the ZIP. Close the game and the manager before updating. For a patch mod, replace its complete folder in `patch-mods`. For a RONModBase update, unpack the new base into the same folder and carry over your own fixes and other overrides from a backup of `RONModBase.ini`. The selection is stored separately from the release. You will be asked to approve changed mod files.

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

## Optionaler Steam-Start unter Windows

Für die Original-EXE von EE 14787288 mit aktivem local_mod_startup kann der Launcher beim Start die Lobby-ID übernehmen. Zum Ausprobieren die bisherigen Steam-Startoptionen sichern und im folgenden Beispiel den tatsächlichen Pfad zum Launcher dieses Builds eintragen.

    "D:\Mods\RONModBase\RONModBaseLauncher.exe" --steam %command%

Auch „Spielen“ führt dann über den Manager. Zur Rücknahme die alten Startoptionen wiederherstellen. Der Adapter akzeptiert riseofnations.exe oder patriots.exe ohne weitere Argumente oder mit genau einem `+connect_lobby ID`. Der portable Starter prüft das Spiel weiterhin. Ein direkter Start mit installierter Workshop-Mod und bestätigter Steam-Lobby-ID bestand den Zwei-Rechner-Test. Die Übergabe aus dem Steam-Einladungsdialog und die Ersetzung von %command% durch Steam sind noch ungeprüft.

## Patch-Mods installieren, wechseln oder entfernen

Wähle im Manager **+ → Mod-Ordner öffnen**. Entpacke das [RoNFixes-ZIP](https://github.com/Serpens66/RoNFixes/releases) dort, sodass `patch-mods/serp.ronfixes/ronmodbase-mod.ini` existiert. Aktualisiere die Liste und aktiviere RoNFixes. Zum Entfernen deaktiviere es zuerst. Verschiebe dann bei geschlossenem Spiel den Ordner `serp.ronfixes` aus `patch-mods`. [Native Workshop-Mods](Workshop.md#deutsch) abonnierst du über Steam und aktivierst das heruntergeladene Paket anschließend in derselben Liste. Gewöhnliche XML- und BHS-Workshop-Inhalte verwaltest du im Spiel.

## Deine Spielauswahl

**Kleine Bildschirme.** Der Launcher passt sich dem verfügbaren Platz an. Ziehe am Fensterrand, um die Größe zu ändern. Wenn der Platz auch in der kompakten Ansicht knapp ist, erscheinen Scrollleisten. Mit Tab und Umschalt+Tab erreichst du die Bedienelemente in beide Richtungen. Der sichtbare Ausschnitt folgt automatisch.

**Kategorien und Gruppen.** Mit dem Kästchen vor einer Kategorie schaltest du alle passenden Einstellungen um. Bei einer Suche betrifft das nur die Treffer. Ein Strich bedeutet, dass ein Teil aktiv ist. Der nächste Klick schaltet die übrigen Funktionen ein, ein weiterer alle aus. Bereits gewählte Varianten bleiben beim Einschalten erhalten. Mit dem Pfeil klappst du die Liste auf oder zu.

Unter einem Gruppenschalter stehen seine Funktionen eingerückt. Das Gruppenkästchen betrifft immer die ganze Gruppe. Schalte zum Beispiel bei den KI-Luftangriffen nur **KI-Fliegerverbände bereinigen** aus. Die anderen zwölf Funktionen bleiben aktiv und die Gruppe zeigt **Individuell**. Zwingende Abhängigkeiten gelten weiterhin. Klicke auf eine Funktion, um zu sehen, welche Gruppen sie einschalten und was sie benötigt.

**Mehrspieler.** Unter der Beschreibung steht, ob ihr die Einstellung gemeinsam abstimmen müsst oder einzeln wählen könnt. Die Filter **Gemeinsame Einstellungen** und **Persönliche Einstellungen** helfen bei der Vorbereitung. Eine Gruppe kann auch dann gemeinsame Einstellungen enthalten, wenn du den Gruppenschalter selbst frei wählen kannst.

1. Setze links den Haken bei einer Mod aus einer vertrauenswürdigen Quelle. Über **+** öffnest du den Mod-Ordner, mit **F5** aktualisierst du die Liste.
2. Klicke auf das Kästchen neben einer Einstellung oder drücke die **Leertaste**, um sie umzuschalten. Der Haken zeigt die Aktivierung, die blaue Hinterlegung deine Auswahl. Zahlenwerte bearbeitest du unter **Mod-Einstellungen** mit **Ändern…**. Unter der Beschreibung findest du technische Details und gegebenenfalls Links zu verwandten Einstellungen.
3. Klicke zum Markieren auf den Kategorienamen oder markiere Zeilen mit **Strg+Klick** und Bereiche mit **Umschalt+Klick**. **Strg+A** wählt die Suchtreffer. **Auswahl → Alle Spielfunktionen** markiert die normalen Schalter der Mod. Klicke in der eingeblendeten Leiste auf **Einschalten** oder **Ausschalten**. Ausgeblendete Markierungen zählen mit. **×** hebt die Auswahl auf. Die Diagnose findest du unter **Erweitert**.
4. Bei einer offenen Entscheidung klicke oben auf **Entscheidung offen** und wähle direkt in der Liste eine Möglichkeit. Bei **Wegsuche** lässt sich beispielsweise das Originalverhalten beibehalten oder eine von zwei Erweiterungen wählen. Eine Sammelaktivierung behält getroffene Entscheidungen bei. Bei den „Großen Seen“ wählst du die Kartendaten und kannst die Karten weiterhin einzeln einstellen.
5. Die Zahl der Änderungen öffnet die Vorschau. **Strg+Z** nimmt den letzten Schritt zurück. **Verwerfen** stellt die gespeicherte Auswahl wieder her. **Übernehmen** speichert. **Spielen** speichert und startet bei gültiger Auswahl. Der Pfeil daneben bietet einen einmaligen Start ohne Patch-Mods an.
6. **Profile → Speichern unter…** sichert die Vorschau als eigenes Spielprofil mit Mods, Schaltern, Mod-Einstellungen, LAA und Varianten. Wechsle oben das Profil und bestätige mit **Übernehmen**. Sprache und Schnellstart gelten für alle Profile. Gewöhnliche Datenmods verwaltest du weiterhin im Spiel.

**Speichern unter…** kopiert die aktuellen Startwerte, die LAA-Auswahl und die gewünschten Schalter der ausgewählten Pakete einschließlich geerbter Vorgaben. Änderungen in anderen Profilen lassen diese Kopie unverändert. Das Profil verweist auf Mods und Skripte. Es sichert weder deren Dateien noch erteilt es eine Freigabe für geänderte Pakete.

**Schaltervorlagen für eine Mod.** Wähle die Mod und öffne **Profile → Schaltervorlagen**. Speichere die gewünschten Schalter unter einem neuen Namen, lade eine Vorlage in die Vorschau oder lösche sie. Vorlagen gelten für die jeweilige Mod und Installationsquelle. Die Aktivierung, Freigaben, Zahlenwerte und andere Mods bleiben beim Laden unverändert. Prüfe fehlende Voraussetzungen vor dem Übernehmen. Falls ein Update Schalter ergänzt oder entfernt, erstelle eine neue Vorlage.

### Einstellungen aus der Lobby übernehmen

1. Starte das Spiel über RONModBase. In einer normalen Mehrspieler-Lobby bietet der Host die nötigen Launcher-Einstellungen automatisch an. Ihr braucht beide eine Version mit dieser Funktion und den eingeschalteten Mod-Abgleich.
2. Bei Unterschieden zeigt **Lobby-Einstellungen** die Änderungen an. Du kannst das Fenster auch im Live-Status von RONModBase öffnen. Für lokale Einstellungen klickt der Host auf **Ganzes Profil in dieser Lobby teilen**. Dann können alle Teilnehmer der Lobby diese Einstellungen sehen. Der Gast wählt bei Bedarf **Lokale Einstellungen mit übernehmen**.
3. Klicke auf **Nach Beenden übernehmen und neu starten**. Merke dir den Lobbynamen, verlasse die Lobby und beende das Spiel innerhalb von drei Minuten regulär. Schließt du das Übernahmefenster oder startest eine Partie, verfällt die Auswahl. ModBase legt ein eigenes Profil wie **Multiplayer 1** an und startet bei gültiger Auswahl neu. Tritt anschließend derselben Lobby wieder bei. Dein altes Profil findest du oben im Launcher.

Bei älteren Mods ohne eindeutige Mehrspielerkennzeichnung musst du einzelne Werte eventuell manuell abgleichen. Es werden keine Mod-Dateien oder Vertrauensfreigaben übertragen. Installiere fehlende Versionen selbst und prüfe die im Spiel aktivierten Datenmods. Bei Platzmangel in der Lobby haben Pflichtwerte Vorrang. Der Mehrspielerabgleich prüft nach dem Beitritt erneut, ob die geladenen Inhalte zusammenpassen.

## Sprache und Einstellungen

Öffne **Optionen → Sprache / Language**. Wähle **Deutsch**, **English** oder **Auto**. Der Manager wechselt sofort und merkt sich die Auswahl für diese Installation. Auto verwendet bei deutscher Systemsprache Deutsch, sonst Englisch. Die Spielsprache bleibt unabhängig davon.

Ab 0.3.1 verwendet der Einstellungsordner unter `%LOCALAPPDATA%\RONModBase\Launcher` eine Kennung mit 20 Zeichen pro Installation. Das Standardprofil verwendet `Features.ini`. Wähle deine lokalen Mods und Einstellungen beim Update von einer Version vor 0.3.1 erneut und prüfe die Freigaben. Alte Einstellungsordner bleiben unberührt.

## Schnellstart und Updates

Wähle **Optionen → Künftig direkt spielen**, um nach einem kurzen Countdown zu starten. Während des Countdowns öffnest du den Manager über **Mods verwalten** oder mit Esc. Der Manager speichert diese Einstellung in `Launcher.ini` im persönlichen Einstellungsordner. **Optionen → Einstellungsordner** führt dich dorthin. In der Datei schaltest du den Countdown mit `quick_start=false` unter `[launcher]` aus.

Über **Optionen → Updates und Downloads → Alle Updates prüfen** prüfst du GitHub-Releases für RONModBase und unterstützte Mods. Für einen einzelnen Eintrag wähle **Ausgewählte Mod prüfen**. Auf der Release-Seite findest du das ZIP. Beende Spiel und Manager vor dem Aktualisieren. Ersetze bei einem Patch-Mod den gesamten Unterordner in `patch-mods`. Für ein Update von RONModBase entpacke die Basis in denselben Ordner und übernimm eigene Fix-Schalter und andere Anpassungen aus einer Sicherung deiner `RONModBase.ini`. Die Mod-Auswahl liegt getrennt von den Release-Dateien. Geänderte Mod-Dateien gibst du beim nächsten Start erneut frei.

## Ein älteres Profil weiterverwenden

Eine vorhandene Installation mit `RoNFixes.ini` und den zugehörigen Plugin-DLLs kann dieses Profil weiterhin über die ältere Verknüpfung oder mit `-Profile RoNFixes.ini` unter Windows beziehungsweise `-profile RoNFixes.ini` unter Proton starten. Für den Umstieg installiere und aktiviere das neue RoNFixes-ZIP. Übernimm bewusst geänderte RoNFixes-Werte aus `[fixes]` in deine `RONModBase.ini`, etwa einen bewusst ausgeschalteten Mehrspielerfix. Die Optionen der Basis verwaltet ihr eigenes Profil. Wenn du einzelne DLLs wie bisher über `[plugins]` auswählst, verwende dein bisheriges Profil weiter. Ein verwaltetes Paket liefert seine eigene DLL-Liste.

Unter Windows kannst du mit `-Game` eine separate passende Spiel-EXE auswählen. Windows-Protokolle liegen in `logs` neben dem Profil. Die [Proton-Anleitung](Linux_Steam_Proton.md#deutsch) beschreibt den Linux-Protokollpfad.
