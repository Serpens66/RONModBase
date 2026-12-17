# Auswahl und Startbericht im Launcher

## Für Spieler

Lies zuerst die [Anleitung zur Spielauswahl](Portable_Release.md#deine-spielauswahl). Der Schalter zeigt den wirksamen Zustand beim nächsten Start. Unter **Technische Details** stehen auch der gespeicherte Wunsch, die Vorgabe und die Kennung. Die Suche findet technische IDs.

* Markiere mit **Strg+Klick** einzelne Zeilen, mit **Umschalt+Klick** einen Bereich oder per Klick auf die Überschrift eine Kategorie. Nur **Einschalten** und **Ausschalten** in der Auswahlleiste schalten die markierten Funktionen gemeinsam um. Zusätzliche Voraussetzungen erscheinen in der Vorschau. Klicke unten auf die Zahl der Änderungen für die vollständige Liste. Bei neuen oder geänderten nativen Paketen prüfst du die Quelle und kannst die Prüfsumme einblenden.
* Unter **Auswahl → Alle Spielfunktionen** markierst du alle normalen Schalter. **Einschalten** behält bereits gewählte Alternativen einschließlich des ausdrücklich gewählten Originalverhaltens bei. Klicke über der Liste auf die Zahl der noch offenen Entscheidungen und wähle jeweils eine Möglichkeit.
* Gleiche Modi sind kombinierbar. Bei unterschiedlichen Modi wählst du einen aus. Beispielsweise bietet RoNFixes Zoom 3 und RoNNewWorlds Zoom 2 an. Die Auswahl gilt für die Kombination aus Funktion, angeforderten Anbietern, Quellen, Versionen und Modi. Kommt ein weiterer Anbieter hinzu, braucht diese Kombination eine eigene Entscheidung.
* Bei CBP Alpha 11 als Zufallsverfahren bleiben die nur mit New Worlds Mixed nutzbaren Funktionen ausgesetzt. Die gespeicherten Wünsche bleiben erhalten. Direkt in der Liste kannst du die Entscheidung ändern und die Auswirkungen vorab sehen.
* Nicht erfüllte Pflichtanforderungen, doppelte IDs, unverträgliche Pakete, ungelöste Entscheidungen und Abhängigkeitszyklen sperren den Start. Für die tatsächliche Ladefolge gelten zuerst die Abhängigkeiten. Entferne alte Abschnitte `[plugin_priority]` aus INI-Profilen.
* Während der Partie zeigt das Launcherfenster die Rückmeldung des Hosts. Ein noch ausstehendes Grafikmodul hat einen eigenen Status. Fehlende spielrelevante Funktionen verhindern die Freigabe. Lokale Abweichungen erscheinen als Warnung. Fehler beim Laden des Hosts, unlesbare Pakete oder ein ungültiger Startplan können schon vor der Einzelprüfung zum Abbruch führen. Im Launcher ist der letzte Bericht aus `logs/last-start.txt` neben dem verwendeten Profil abrufbar.
* „Ausgewählte Mod prüfen“ und „Alle Updates prüfen“ starten die Abfrage manuell. Für GitHub wird die neueste stabile Veröffentlichung mit der installierten Version verglichen. Du entscheidest selbst über den Download. Die Steam-Aktualisierung von Workshop-Abos bleibt unabhängig.

## Native Pakete im Format 4

Verwende für ein lokales Paket `ronmodbase-mod.ini` und für den Workshop das [Workshop-Manifest](Workshop.md). Die IDs im folgenden Beispiel sind Platzhalter für die von deiner DLL gemeldeten Funktionen.

~~~ini
[package]
format=4
id=example.camera
name=Camera
version=1.2.0
game_build=14787288
sdk_abi=1
author=Example
description=Additional camera settings
description_de=Weitere Kameraeinstellungen
github=https://github.com/OWNER/REPO/releases
requires=example.support

[minimum_versions]
example.support=1.1.0

[plugins]
example_camera=true

[fixes]
example_zoom=false
example_view=false
example_profile=false

[rules]
example_zoom=Camera|Kamera|Zoom 2|Zoom 2|local|||camera_zoom:level_2
example_view=Camera|Kamera|Overview|Übersicht|local|example_zoom;example.support.overlay+base.mod_observation
example_profile=Camera|Kamera|Overview profile|Übersichtsprofil|local||example_view
~~~

Jede Zeile in `[rules]` verwendet diese Spalten in fester Reihenfolge.

| Position | Inhalt |
| --- | --- |
| 1–4 | Kategorie EN, Kategorie DE, Name EN, Name DE. Leere deutsche Felder verwenden Englisch. |
| 5 | `required` für übereinstimmende Multiplayer-Funktionen, `local` für nachgewiesen lokale Effekte. Bei Unsicherheit gilt `required`. |
| 6 | Voraussetzungen. `;` verbindet Pflichtgruppen, `+` verbindet Alternativen innerhalb einer Gruppe. |
| 7 | Als Gruppe aktivierte Mitglieder, mit `;` getrennt. |
| 8 | Gemeinsame Funktionen mit Modus, etwa `camera_zoom:level_2`. Mehrere Einträge mit `;` trennen. |
| 9 | Unvereinbare Schalter, mit `;` getrennt. |
| 10–11 | Hilfetext EN und DE. |

Schreibe zuerst einen kurzen Satz für die Liste. Nach dem Punkt trennen zwei Leerzeichen die ausführliche Erklärung ab. Beschreibe dort, wann der Spieler die Änderung bemerkt und welche Grenzen gelten. Beide Teile erscheinen beim Auswählen der Zeile.

**Gruppen und Voraussetzungen.** `includes` bildet die eingerückte Gruppe im Launcher. Ein Mitglied mit mehreren Eltern wird nur einmal im Baum gezählt. Seine Beschreibung verlinkt alle zugehörigen Gruppen. Das Abschalten eines einzelnen Mitglieds löst aktive übergeordnete Gruppen auf und behält die übrigen Funktionen als Einzelwünsche bei, soweit ihre Voraussetzungen erfüllt sind. Für notwendige Abhängigkeiten verwende `needs`. Die Anzeige berücksichtigt auch die Mehrspielerpflicht der enthaltenen Funktionen. Der Pflichtabgleich übernimmt deren wirksamen Zustand und aktiviert bei Bedarf eindeutige lokale Voraussetzungen aus den installierten Regeln.

Leere Spalten am Ende ab Position 6 dürfen entfallen. Einfache IDs bezeichnen eigene Schalter. Andere Pakete referenzierst du über `paket.id.schalter`, Basisfunktionen über `base.schalter`. Für Startwerte gibt es `plugin/option@wert` und `plugin/option@minimum:maximum` mit inklusiven Grenzen in den ganzzahligen Einheiten des Einstellungsmanifests. Bei Dezimalwerten sind das Tausendstel. Werte werden im Editor für Startwerte festgelegt. Eine Bedingung auf einen Zahlenwert aktiviert den zugehörigen Schalter nicht selbst. Gib dessen ID bei Bedarf zusätzlich an.

Jede Option in `[fixes]` braucht eine Regel. Eine eigenständig schaltbare DLL erhält eine Regel mit ihrer ID aus `[plugins]`. Für Container-DLLs mit eigenen Schaltern genügen die Regeln für diese Schalter. DLL- und Feature-IDs müssen eindeutig sein. `base` ist für den Host reserviert. `requires` und `conflicts` nehmen kommagetrennte Paket-IDs an. Eine Mindestversion setzt ebenfalls ein aktives Paket voraus. Für GitHub ist auch `OWNER/REPO` gültig.

Deklariere konkurrierende native Anforderungen mit derselben Funktionskennung und einem eindeutigen Modus pro Wert. Nutze für reine Modusvoraussetzungen [feature_requires](Workshop.md#exclusive-feature-modes). Der Launcher kann unbekannte DLL-Logik nicht vor dem Laden ableiten. Die DLL muss über das SDK den tatsächlichen Aktivierungszustand und den Netzwerkmodus melden. Verwende `RF_FEATURE_OFF` für abgeschaltete Funktionen, `RF_FEATURE_ACTIVE_VIA_BUNDLE` für aktive Gruppenmitglieder und `RF_FEATURE_UNAVAILABLE` für fehlgeschlagene Anforderungen. Bei direkt konfigurierten Profil-DLLs behandelt der Host eine nicht verfügbare Pflichtfunktion als fehlgeschlagene Anforderung. Die Laufzeit prüft weiter Eigentümer, native Dienste und Multiplayer-Daten.

## English quick reference

The launcher separates requested settings, the resolved plan and host-confirmed status. Equal modes can coexist. For different modes, the player confirms a choice for that provider and value combination. Unresolved dependencies and cycles block launch. The live window reports local warnings and pending graphics services. A required activation mismatch blocks admission. Update checks run only when requested.

Use the format 4 example above. Each rule has pipe-separated fields in this order.

~~~text
category_en|category_de|name_en|name_de|required or local|needs|includes|claims|conflicts|help_en|help_de
~~~

Start each help field with a short sentence for the list. Follow the period with two spaces, then explain when players will notice the change and any limitations. Selecting the row shows both parts.

**Groups and requirements.** Use `includes` for switches grouped under a parent. A member has one position in the tree and links back to each parent. Disabling a member splits active parent groups into individual choices, preserving siblings whose requirements are met. Use `needs` for prerequisites. The launcher shows when a group affects shared settings. Required-only imports use the effective state of those settings and can enable unambiguous local prerequisites declared by installed mods.

The first five fields are mandatory. Use semicolons for lists, plus for alternatives within a requirement, and `package.id.feature` for external references. Claims use `capability:mode`. Declare every fix and each individually selectable plugin. Keep IDs unique across packages. Report actual activation and network scope through the SDK. The player can review dependencies and native package approvals together before applying them.
