[Deutsch](#deutsch)

# Virtual rules for local Solo games

This opt-in experiment targets Windows EE 2024. The normal workflow remains [Configured export](Mod_Settings.md). Use one complete local dropdown mod with a valid `info.xml` file list, `ronmodbase-settings.xml` and only `Data/rules.xml` under Data. The [population example](../examples/mod-settings/README.md) provides a test case. Use the launcher, host and mod_content from the same build. Enable `additive_mods`, `mod_settings` and `mod_observation` in the active profile.

1. In a separate PowerShell window, specify the installed mod directory and start the regular package starter from that window. Replace the sample path.

       $env:RONMODBASE_VIRTUAL_PACKAGE = 'D:\Games\Rise of Nations\mods\PopulationSettings'
       $env:RONMODBASE_VIRTUAL_XML = 'observe'
       & .\Start-RONModBase.cmd

2. Select the mod in a new Solo quick battle. In the log, look for `virtual_xml: observed` and `virtual_xml: parsed` for the expected source. Observation leaves the XML path unchanged. Saving in this mode uses the regular export.
3. Exit, set `$env:RONMODBASE_VIRTUAL_XML = 'solo'` and launch again. Open the selected package's settings and save the desired value. The editor prepares it without adding a second visible mod. Restart from the same shell and select the original mod. Verify `redirected`, `parsed` and the value in the game. A parser confirmation alone cannot verify gameplay.
4. To turn the experiment off, close this PowerShell window or set the mode to `off` before launching. The managed one-shot recovery start disables the pilot. Saved values and existing exports remain intact.

The launcher and plugin independently prepare and compare the selected source and output. A changed input can block startup or the Solo start decision. Correct the package or disable the experiment and use normal export. The cache holds content-addressed, verified files in `%LOCALAPPDATA%\RONModBase\VirtualXML`. A session pins its file against overwrites. There is no automatic eviction in this pilot. A damaged entry is rejected. Remove only the affected cache folder after every game and launcher has closed.

The substitution follows the selected Solo package for its active lifetime, including later reads during game initialization. Other winners and exact reservations retain priority. Settings affect simulation and must match across players. This pilot has no multiplayer agreement for virtual content. Keep it off for multiplayer, saved games, replays, Workshop packages, language-specific variants, patches, mixed assets and BHS. For isolated tests only, `RONMODBASE_VIRTUAL_PRESET_DIR` can select an absolute preset directory instead of the active profile's settings/presets folder.

## Deutsch

Der Versuch für Windows EE 2024 ist standardmäßig aus. Der bisherige [Configured-Export](Mod_Settings.md#deutsch) bleibt verfügbar. Verwende eine vollständige lokale Dropdown-Mod mit gültiger Dateiliste in `info.xml`, einer `ronmodbase-settings.xml` und ausschließlich `Data/rules.xml` im Datenordner. Das [Bevölkerungsbeispiel](../examples/mod-settings/README.md) eignet sich zum Ausprobieren. Launcher, Host und mod_content müssen zusammenpassen. Aktiviere im verwendeten Profil `additive_mods`, `mod_settings` und `mod_observation`.

1. Öffne im Paketordner ein separates PowerShell-Fenster. Ersetze den Beispielpfad durch den installierten Modordner.

       $env:RONMODBASE_VIRTUAL_PACKAGE = 'D:\Games\Rise of Nations\mods\PopulationSettings'
       $env:RONMODBASE_VIRTUAL_XML = 'observe'
       & .\Start-RONModBase.cmd

2. Wähle die Mod für ein neues Solo-Gefecht. Prüfe im Protokoll `virtual_xml: observed` und `virtual_xml: parsed` für die erwartete Originaldatei. Die Beobachtung belässt den ursprünglichen Pfad. Speichern verwendet dabei den bisherigen Export.
3. Beende das Spiel, setze `$env:RONMODBASE_VIRTUAL_XML = 'solo'` und starte erneut. Speichere den Wert in den Einstellungen dieser Mod. Der Editor bereitet die Datei vor, ohne eine zweite sichtbare Mod anzulegen. Starte aus demselben Fenster neu und wähle wieder die ursprüngliche Mod. Prüfe `redirected`, `parsed` und den Wert im Spiel. Die Parserbestätigung allein belegt keine Spielwirkung.
4. Zum Abschalten das PowerShell-Fenster schließen oder vor dem nächsten Start den Modus auf `off` setzen. Der einmalige abgesicherte Managerstart deaktiviert den Versuch. Gespeicherte Einstellungen und vorhandene Exporte bleiben erhalten.

Launcher und Plugin bereiten die Auswahl unabhängig voneinander vor und vergleichen sie. Veränderte Eingaben können den Programm- oder Partiestart blockieren. Korrigiere das Paket oder deaktiviere den Versuch und verwende den normalen Export. Der Cache unter `%LOCALAPPDATA%\RONModBase\VirtualXML` enthält geprüfte, nach Inhalt benannte Dateien. Die Sitzung schützt ihre Datei vor Überschreiben. Eine automatische Bereinigung gibt es in diesem Versuch noch nicht. Beschädigte Einträge werden abgewiesen. Entferne den betreffenden Cache-Unterordner erst nach dem Schließen aller Spiele und Launcher.

Die Umleitung gilt für die aktive Solo-Mod einschließlich späterer Lesevorgänge beim Initialisieren der Partie. Andere Gewinner und exakte Reservierungen behalten Vorrang. Die Werte sind simulationsrelevant und müssten im Multiplayer übereinstimmen. Der Abgleich für virtuelle Inhalte fehlt noch. Lass den Test bei Multiplayer, Spielständen, Replays, Workshop-Mods, Sprachvarianten, Patches, gemischten Paketen und BHS ausgeschaltet. Für isolierte Tests lässt sich mit `RONMODBASE_VIRTUAL_PRESET_DIR` ein absoluter Vorlagenordner anstelle des Profilordners settings/presets angeben.
