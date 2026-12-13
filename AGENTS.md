[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# RONModBase

- Create Git branches, worktrees, clones, and other separate working copies only when the user explicitly instructs or approves it. If one would help, explain why and ask first. Work in the existing checkout meanwhile.
- Start with [README](README.md#english) and the [runtime contract](docs/Architecture.md#english). The normal Win32 build and default tests must work from this repository alone.
- Follow the [native hook and build-change guide](docs/Native_Hooks.md#english). Complete the feature-specific vanilla audit before relying on a game contract. Keep build identities, live byte guards, calling conventions, state assumptions, ownership, lifetime, and rollback documented.
- Reuse shared services and submit native hook plans to the host. A site has one owner. Share the behavior through the owner's versioned service when several mods need the same point. Keep mod-specific behavior in the consumer.
- Extend the public SDK additively. Check layout, defaults, lifetime, thread, ordering, effects, and error behavior for existing consumers. Keep disabled paths cheap and prefer existing events over polling. Test behavior and failure paths with standalone fixtures. Document declared dependencies and multiplayer classification.
- Use an explicit user-provided directory for optional tests against installed game binaries or extracted fixtures. Do not commit game binaries, extracted function bodies, test-session logs, or machine-specific paths.
- Use C++23 with the existing Win32 preset. Keep existing encodings and use CRLF for edited text files.
- Credit upstream projects and authors for specific code, assets, and compatibility research in the README or component documentation. Record the source revision and retain copyright and license notices when incorporating material.

---

<a name="deutsch"></a>

# RONModBase

- Neue Git-Branches, Worktrees, Klone und sonstige separate Arbeitskopien nur nach ausdrücklicher Anweisung oder Freigabe des Nutzers anlegen. Wenn eine separate Arbeitsumgebung sinnvoll erscheint, zuerst mit Begründung um Erlaubnis fragen. Bis dahin im vorhandenen Checkout arbeiten.
- Beginne mit der [README](README.md#deutsch) und der [Laufzeitdokumentation](docs/Architecture.md#deutsch). Der normale Win32-Build und die Standardtests müssen aus diesem Repository allein funktionieren.
- Befolge den [Leitfaden für Hooks und Buildwechsel](docs/Native_Hooks.md#deutsch). Schließe den featurebezogenen Vanilla-Audit ab, bevor du dich auf einen Spielvertrag stützt. Dokumentiere Buildidentitäten, Live-Bytewachen, Aufrufkonventionen, Zustandsannahmen, Zuständigkeit, Lebensdauer und Rücknahme.
- Nutze bestehende Dienste und reiche native Hook-Pläne beim Host ein. Eine Stelle hat einen Besitzer. Brauchen mehrere Mods dieselbe Stelle, stellt der Besitzer den gemeinsamen versionierten Dienst bereit. Modspezifisches Verhalten bleibt im Verbraucher.
- Erweitere das öffentliche SDK additiv. Prüfe Layout, Standardwerte, Lebensdauer, Thread, Reihenfolge, Effekte und Fehlerverhalten für bestehende Verbraucher. Halte inaktive Pfade günstig und nutze bestehende Ereignisse vor Polling. Teste Verhalten und Fehlerpfade mit eigenständigen Fixtures. Dokumentiere deklarierte Abhängigkeiten und Multiplayer-Einstufung.
- Verwende für optionale Tests mit installierten Spielbinärdateien oder extrahierten Testdaten einen ausdrücklich angegebenen Ordner. Committe keine Spielbinärdateien, extrahierten Funktionskörper, Testprotokolle oder rechnerspezifischen Pfade.
- Verwende C++23 mit dem vorhandenen Win32-Preset. Erhalte die bestehende Kodierung und verwende CRLF für bearbeitete Textdateien.
- Nenne bei übernommenem Code, Assets und verwendeten Kompatibilitätsbefunden das Ursprungsprojekt, die Urheber und ihren konkreten Beitrag in der README oder Komponentendokumentation. Halte den Quellstand fest und erhalte die zugehörigen Urheber- und Lizenzhinweise bei Übernahmen.

## Lokale gemeinsame Werkzeuge und Richtlinien

Bei Bedarf die allgemeinen Richtlinien, Programmhinweise und bereits vorhandenen Werkzeuge unter [AI Agent Tools](<D:/CDesktopLink/Unterlagen/AI Agent Tools/AGENTS.md>) nutzen. Dieser optionale Hinweis gilt nur bei lokalem Zugriff auf den Ordner; er ist keine Voraussetzung für Cloud-/GitHub-Chats. Die projektspezifischen Vorgaben dieser Datei bleiben bestehen.
