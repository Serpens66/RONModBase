[Deutsch](#deutsch)

# Startup recovery

For managed launches, the launcher records a pending session in the local Features folder. A fresh host confirmation followed by exit code 0 or 8008 saves the selection to `last-clean.bak` and clears `session.pending`. The backup covers the manager profile, including inherited switches and the large-address setting. It does not archive mod files, executable approvals or savegames.

If the session stays pending, the next interactive launch pauses quick start. An interruption, a late crash or missing confirmation can all cause this. The last logged plugin step is a diagnostic hint only.

- **Yes** runs once without the selected patch mods and additional scripts. Base plugins configured separately can still run. The pending session and the backup are preserved.
- **No** previews the last successful selection if available. Check the preview and apply it explicitly. Current installation and approval checks still apply.
- **Cancel** opens the manager. Without a backup, **No** opens it directly.

These files are local. Multiplayer checks still use the effective configuration. Direct unmanaged starts bypass this recovery flow.

Concept credit for detecting interrupted launches goes to Rj Simas, [RoN Plugin Loader v1.2.1](https://github.com/UncleUncleRj/RoN-Plugin-Loader/blob/bcba0739cbdbfdf79181ee7b3257307a029c2998/src/loader/safestart.h). RONModBase implements the check independently in its launcher.

## Deutsch

Bei verwalteten Starts markiert der Launcher die Sitzung im lokalen Ordner Features als offen. Nach aktueller Host-Bestätigung und Spielende mit Code 0 oder 8008 sichert er die Auswahl in `last-clean.bak` und entfernt `session.pending`. Die Sicherung enthält das Managerprofil einschließlich geerbter Schalter und der Einstellung für den erweiterten Adressraum. Mod-Dateien, Freigaben für ausführbaren Code und Spielstände bleiben separat.

Bleibt die Sitzung offen, pausiert beim nächsten interaktiven Start der Schnellstart. Auch eine Unterbrechung, ein später Absturz oder eine fehlende Bestätigung können das auslösen. Der letzte protokollierte Plugin-Schritt ist nur ein Hinweis.

- **Ja** startet einmal ohne ausgewählte Patch-Mods und Zusatzskripte. Separat konfigurierte Basis-Plugins können weiterhin laufen. Die offene Sitzung und die Sicherung bleiben erhalten.
- **Nein** zeigt die letzte erfolgreiche Auswahl zur Prüfung an, sofern vorhanden. Die Übernahme erfolgt ausdrücklich. Installationen und Freigaben werden erneut geprüft.
- **Abbrechen** öffnet den Manager. Ohne Sicherung öffnet **Nein** direkt den Manager.

Die Dateien bleiben lokal. Im Multiplayer gilt weiter die wirksame Konfiguration. Direkte Starts ohne Manager umgehen die Wiederherstellung.
