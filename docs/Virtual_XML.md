[Deutsch](#deutsch)

# Virtual XML for Solo games

This opt-in experiment targets Windows EE 2024. The normal workflow remains [Configured export](Mod_Settings.md). Use complete dropdown mods with a valid `info.xml` file list, distinct IDs in `ronmodbase-settings.xml` and full XML documents for their bindings. The [population example](../examples/mod-settings/README.md) provides a test case. Use the launcher, host, mod_content and multiplayer_fingerprint from the same build. Enable `additive_mods`, `mod_settings`, `mod_observation` and `multiplayer_fingerprint` in the active profile.

1. In a separate PowerShell window, specify the installed mod directory and start the regular package starter from that window. Replace the sample path.

       $env:RONMODBASE_VIRTUAL_PACKAGE = 'D:\Games\Rise of Nations\mods\PopulationSettings'
       $env:RONMODBASE_VIRTUAL_XML = 'observe'
       & .\Start-RONModBase.cmd

2. Select the mod in a new Solo quick battle. In the log, look for `virtual_xml: observed` and `virtual_xml: parsed` for the expected source. Observation leaves the XML path unchanged. Saving in this mode uses the regular export.
3. Exit, set `$env:RONMODBASE_VIRTUAL_XML = 'solo'` and launch again. Open the selected package's settings and save the desired value. The editor prepares it without adding a second visible mod. Restart from the same shell and select the original mod. Verify `redirected`, `parsed` and the value in the game. A parser confirmation alone cannot verify gameplay.
4. To turn the experiment off, close this PowerShell window or set the mode to `off` before launching. The managed one-shot recovery start disables the pilot. Saved values and existing exports remain intact.

The launcher and plugin independently prepare and compare the selected source and output. A changed input can block startup or the Solo start decision. Correct the package or disable the experiment and use normal export. The cache holds content-addressed, verified files in `%LOCALAPPDATA%\RONModBase\VirtualXML`. A session pins its file against overwrites. There is no automatic eviction in this pilot. A damaged entry is rejected. Remove only the affected cache folder after every game and launcher has closed.

### Multiple packages and priority

Separate absolute directories with a semicolon. Use direct children of the game's mods folder or numeric items in a recognized Steam library for app 287450. For example, with the appropriate paths on your machine, set the following before launch.

    $env:RONMODBASE_VIRTUAL_PACKAGE = 'D:\Steam\steamapps\common\Rise of Nations\mods\Example;D:\Steam\steamapps\workshop\content\287450\123456789'

List order gives no priority. Each game process prepares its own snapshot. In solo mode global launcher profiles copy the effective settings, including defaults. For isolated tests `RONMODBASE_VIRTUAL_PRESET_DIR` can specify an absolute preset directory.

- Bind the base name in Data. Supported files are `rules.xml`, `unitrules.xml`, `buildingrules.xml`, `techrules.xml` and `resourcerules.xml`. Present .7, .10, .12 and .16 variants receive the same bindings independently. A missing variant leaves the game’s normal selection intact. An invalid variant blocks preparation.
- Only a new Solo selection can arm redirection. The active package and final file must match through late game initialization. Exact reservations, dynamic providers and files won by other mods keep priority. Full XML wins over its adjacent patch. Existing additive processing remains available for other files. A patch alone cannot serve as a binding template.
- Keep the experiment off for multiplayer, saves and replays. Early reads and always-on packages have no virtual replacement. Use the normal export for mixed XML/BHS bindings. Gameplay settings must match between players.

### Multiplayer guard

The `solo` mode requires the matching multiplayer check at startup. The lobby adds a versioned digest to its existing session comparison only for virtual packages in the active selection. It covers the prepared content, bound values, projected order and language variant. Local paths and unbound local preferences stay out of this contribution. The ordinary package checks remain in force.

**An active virtual XML package blocks multiplayer start even when the plans match.** Actual parsing can occur after synchronization has begun. There is no verified way to stop all participants together after a failed import. To play multiplayer, set `RONMODBASE_VIRTUAL_XML=off`, restart and select the same Configured export on every machine.

## Deutsch

Der Versuch für Windows EE 2024 ist standardmäßig aus. Der bisherige [Configured-Export](Mod_Settings.md#deutsch) bleibt verfügbar. Verwende vollständige Dropdown-Mods mit gültiger Dateiliste in `info.xml`, eindeutigen IDs in `ronmodbase-settings.xml` und vollständigen XML-Dateien für ihre Bindungen. Das [Bevölkerungsbeispiel](../examples/mod-settings/README.md) eignet sich zum Ausprobieren. Launcher, Host, mod_content und multiplayer_fingerprint müssen zusammenpassen. Aktiviere im verwendeten Profil `additive_mods`, `mod_settings`, `mod_observation` und `multiplayer_fingerprint`.

1. Öffne im Paketordner ein separates PowerShell-Fenster. Ersetze den Beispielpfad durch den installierten Modordner.

       $env:RONMODBASE_VIRTUAL_PACKAGE = 'D:\Games\Rise of Nations\mods\PopulationSettings'
       $env:RONMODBASE_VIRTUAL_XML = 'observe'
       & .\Start-RONModBase.cmd

2. Wähle die Mod für ein neues Solo-Gefecht. Prüfe im Protokoll `virtual_xml: observed` und `virtual_xml: parsed` für die erwartete Originaldatei. Die Beobachtung belässt den ursprünglichen Pfad. Speichern verwendet dabei den bisherigen Export.
3. Beende das Spiel, setze `$env:RONMODBASE_VIRTUAL_XML = 'solo'` und starte erneut. Speichere den Wert in den Einstellungen dieser Mod. Der Editor bereitet die Datei vor, ohne eine zweite sichtbare Mod anzulegen. Starte aus demselben Fenster neu und wähle wieder die ursprüngliche Mod. Prüfe `redirected`, `parsed` und den Wert im Spiel. Die Parserbestätigung allein belegt keine Spielwirkung.
4. Zum Abschalten das PowerShell-Fenster schließen oder vor dem nächsten Start den Modus auf `off` setzen. Der einmalige abgesicherte Managerstart deaktiviert den Versuch. Gespeicherte Einstellungen und vorhandene Exporte bleiben erhalten.

Launcher und Plugin bereiten die Auswahl unabhängig voneinander vor und vergleichen sie. Veränderte Eingaben können den Programm- oder Partiestart blockieren. Korrigiere das Paket oder deaktiviere den Versuch und verwende den normalen Export. Der Cache unter `%LOCALAPPDATA%\RONModBase\VirtualXML` enthält geprüfte, nach Inhalt benannte Dateien. Die Sitzung schützt ihre Datei vor Überschreiben. Eine automatische Bereinigung gibt es in diesem Versuch noch nicht. Beschädigte Einträge werden abgewiesen. Entferne den betreffenden Cache-Unterordner erst nach dem Schließen aller Spiele und Launcher.

### Mehrere Pakete und Vorrang

Trenne absolute Ordnerpfade durch Semikolon. Zulässig sind direkte Unterordner von mods im Spielverzeichnis und numerische Workshop-Ordner in einer erkannten Steam-Bibliothek für App 287450. Passe die Beispielpfade vor dem Start an.

    $env:RONMODBASE_VIRTUAL_PACKAGE = 'D:\Steam\steamapps\common\Rise of Nations\mods\Beispiel;D:\Steam\steamapps\workshop\content\287450\123456789'

Die Reihenfolge gibt keinen Vorrang. Jeder Spielprozess bereitet seinen eigenen Stand vor. Im Modus solo kopieren globale Launcherprofile die wirksamen Einstellungen einschließlich Standardwerten. Für isolierte Tests lässt sich mit `RONMODBASE_VIRTUAL_PRESET_DIR` ein absoluter Vorlagenordner angeben.

- Binde jeweils den Basisnamen unter Data. Unterstützt sind `rules.xml`, `unitrules.xml`, `buildingrules.xml`, `techrules.xml` und `resourcerules.xml`. Vorhandene Varianten mit .7, .10, .12 und .16 erhalten einzeln dieselben Bindungen. Fehlt eine Variante, entscheidet die normale Sprachauswahl des Spiels. Eine kaputte Variante blockiert die Vorbereitung.
- Erst eine neue Solo-Auswahl aktiviert die Umleitung. Bis zum Entladen müssen das aktive Paket und der endgültige Dateipfad übereinstimmen. Exakte Reservierungen, dynamische Anbieter und Gewinner aus anderen Mods behalten Vorrang. Eine vollständige XML gewinnt gegen den benachbarten Patch. Für andere Dateien bleibt die additive Verarbeitung erhalten. Ein Patch allein genügt als Bindungsvorlage nicht.
- Lass den Versuch bei Multiplayer, Spielständen und Replays aus. Frühe Lesevorgänge und dauerhaft aktive Mods erhalten keine virtuelle Ersetzung. Für kombinierte XML/BHS-Bindungen bleibt der normale Export. Die Werte sind simulationsrelevant und müssen bei allen Spielern übereinstimmen.

### Multiplayer-Sperre

Der Modus `solo` setzt beim Programmstart die passende Version der Multiplayer-Prüfung voraus. Nur für virtuelle Pakete in der aktiven Auswahl ergänzt die Lobby den bisherigen Sitzungsabgleich um eine versionierte Prüfsumme. Sie berücksichtigt vorbereitete Inhalte, gebundene Werte, die voraussichtliche Reihenfolge und die Sprachvariante. Lokale Pfade und ungebundene lokale Einstellungen bleiben aus diesem Beitrag heraus. Die bisherige Paketprüfung bleibt aktiv.

**Ein aktives virtuelles XML-Paket sperrt den Mehrspielerstart auch bei gleichen Prüfsummen.** Das Spiel kann Dateien erst nach Beginn der Synchronisation einlesen. Bei einem fehlgeschlagenen Import fehlt ein nachgewiesener gemeinsamer Abbruchweg. Für Multiplayer `RONMODBASE_VIRTUAL_XML=off` setzen, das Spiel neu starten und auf allen Rechnern denselben Configured-Export wählen.
