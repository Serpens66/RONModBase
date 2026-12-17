[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# Combine XML mods

The standard profile enables `additive_mods=true`. All players must use the same setting. Start EE June 2024 (Steam build `14787288`) through the launcher. In the Workshop mod manager, use **Create combination** to choose and order enabled mods. You can mix complete XML files with explicit `*.patch.xml` fragments. Use **Reload Assets** to discover the generated local mod, then choose it under **Game Mods** in a Solo Quick Battle. A single supported fragment can also be chosen directly there.

An ordinary XML file is a complete replacement. If two packages supply distinct complete files for the same path and language suffix, choose one file in the conflict dialog. Explicit `*.patch.xml` fragments combine independent changes. Choose one contribution when patches disagree on the same entry or overlap. A complete replacement competes with the combined patches for its file.

Each conflict row shows the file, setting, base value, values contributed by the visible mods, and the result. Browse the mod columns in groups and filter by file, search term or automatic suggestion. Use the details for the selected row to see every distinct value and its contributing mods, including mods on other pages. Choose the base value or any contribution. The last contributing mod supplies the automatic suggestion. Saving applies the results across all pages and filters. The combination covers XML admitted by the game’s mod directories, including supported language suffixes. See the [German section](#deutsch) for patch examples.

For accompanying models and textures, add a root-level `ronmodbase-combination-assets.xml` with entries such as `<ASSETS><FILE path="art/example.bh3"/><FILE path="art/example.tga"/></ASSETS>`. The combiner carries the declared `.bh3` and `.tga` files under `art` into the saved mod and records them for subsequent combinations. Different bytes at the same path use the ordinary file conflict row. Each input can be up to 32 MiB.

## Author a Workshop package

See the [manifest and validator](Mod_Packages.md) for mode, identity and dependency conventions.

Stage the following files in an ordinary local mod folder. The Workshop design uses the existing publishing flow and the registered Steam package directory on the subscriber's PC. So far, the fragment format has been tested in-game with local packages.

`ronfixes-info.xml` at the package root:

```xml
<?xml version="1.0" encoding="UTF-8"?>
<ROOT format="2">
  <INFO id="example.more_farms" name="More farms" version="1.0.0"
        description="Seven farms per city." networkMode="1"/>
  <DESCRIPTION>
    <H>More farms</H>
    <P>Build <B>seven</B> farms per ordinary city.</P>
    <UL><LI><I>Solo Quick Battle</I> support.</LI></UL>
  </DESCRIPTION>
</ROOT>
```

`Data/rules.patch.xml` in the same package:

```xml
<?xml version="1.0" encoding="UTF-8"?>
<ROOT>
  <CONSTANTS>
    <FARMS_PER_CITY_BASE value="7"/>
  </CONSTANTS>
</ROOT>
```

A rule fragment may set existing, unambiguous attributes under `ROOT/CONSTANTS`. It can change just one `entryN` on a rule with several entries. Omitted values come from the full base file or an earlier fragment. The XML description is optional. Its elements are `H`, `P`, `BR`, `UL`, `LI`, `B`, and `I`. Use **Mod Details** to read it. An existing complete mod can keep its own `info.xml` and add `ronfixes-info.xml` for details.

For a regular dropdown package, include the game’s `info.xml`. The legacy rules-only format with `ronfixes-info.xml` also has its existing Solo loading path. Saved combinations retain the selected format for each file. A combination containing patches needs RONModBase to apply them.

## Verification

On Windows with EE build `14787288`, two local fragment packages were absent from the Vanilla Solo lobby and appeared with the feature enabled. Directly selecting one gave the Romans a commerce limit of `90` in the Ancient Age. Starting the next match without a mod in the same process restored `70`. “Reload Assets” started another patched process and rediscovered the local combination. The conflict dialog saved the explicitly selected value `80` instead of the proposed `90` and included a separate farm rule. Vanilla recognized that combination and showed the selected commerce limit of `80`. The in-game Mod Details dialog displayed the formatted description. In the original combined RoNFixes checkout, the Win32 build and all 174 tests in the game-backed CTest configuration passed.

The native Workshop upload and subscription path was inspected statically. Publishing and then subscribing to a new fragment package remains unverified.

## Native integration

The module uses the shared EE-2024 executable identity and hook transaction. The exact byte guards are in [module.cpp](../src/fixes/additive_mods/module.cpp). The runtime owns the trampolines until process exit and rolls back an incomplete installation before releasing the process.

- The package classifier recognizes the reserved manifest and fragment names. The list adapter uses the native Solo flag before supplying a native `GameMod` entry. The start adapter checks the live game-mod combo selection before the engine commits its final mod index. At `rise+0x1C5D4E`, `EDI` carries the setup object and `EAX` is the native start validation result. A preparation failure returns through the existing zero-result path.
- The [shared XML adapter](Native_Hooks.md#preparation-order-and-optional-hook-groups) supplies the prepared path at `rise+0x627C8A` after the original path resolution. At that site `EDI` is the native filename `String` and `[EBP+0xC]` is the original logical filename. The rule subscriber checks the active package and logical rules filename. It keeps the prepared full file through native loading and releases it after unloading the package. Ordinary and generated full mods use the original file path.
- The game keeps prepared XML overlays available for the native loader while it is running. After the game process exits, the launcher removes generated XML and incomplete XML staging files belonging to that process. The process creation time distinguishes reused Windows process IDs.
- The Workshop pane adapter adds named controls to the live XML document before the native control builder runs. Its `thiscall` click adapter forwards the existing identifiers to the original handler. The new controls open owned Windows dialogs while the Workshop menu is running.

<a name="deutsch"></a>

# XML-Mods kombinieren

Das Standardprofil enthält `additive_mods=true`. Alle Spieler müssen diese Option gleich einstellen. EE Juni 2024 (Steam-Build `14787288`) über den Launcher starten. Im Workshop-Modmanager mit **Kombination erstellen** aktivierte Mods auswählen und sortieren. Vollständige XML-Dateien und explizite `*.patch.xml`-Fragmente können gemeinsam verwendet werden. Danach **Assets neu laden** und die Kombination in der Solo-Schnellschlacht unter **Spiele-Mods** auswählen. Einzelne Teilmods lassen sich dort ebenfalls direkt auswählen.

Eine normale XML-Datei ersetzt die entsprechende Spieldatei vollständig. Verschiedene vollständige Dateien für denselben Pfad und dasselbe Sprachsuffix erscheinen als Dateikonflikt. Explizite `*.patch.xml`-Fragmente werden additiv kombiniert. Treffen verschiedene Beiträge denselben Eintrag oder überlappen sich Änderungen, erscheint eine Konfliktzeile. Eine vollständige Datei konkurriert mit dem Ergebnis der Patches für diese Datei.

Wiederholte native Ladevorgänge verwenden das bereits erzeugte Ergebnis eines generischen XML-Fragments im selben Spielprozess. Änderungen am Inhalt der Originaldatei oder des Fragments werden beim nächsten Ladevorgang berücksichtigt. Nach Spielende entfernt der Launcher die temporären XML-Dateien des beendeten Spielprozesses.

Für zugehörige Modelle und Texturen kann das Paket im Stammordner `ronmodbase-combination-assets.xml` mit beispielsweise `<ASSETS><FILE path="art/beispiel.bh3"/><FILE path="art/beispiel.tga"/></ASSETS>` enthalten. Der Kombinierer übernimmt diese `.bh3`- und `.tga`-Dateien aus `art` und merkt sie für spätere Kombinationen vor. Unterschiedliche Inhalte am gleichen Pfad erscheinen als Dateikonflikt. Jede Eingabedatei darf bis zu 32 MiB groß sein.

Die Konflikttabelle zeigt Datei, Einstellung, Basiswert, Werte der sichtbaren Mods und Ergebnis nebeneinander. Blättere bei vielen Mods durch die Spalten. Filtere nach Datei, suche nach einer Einstellung oder zeige nur automatische Vorschläge. Unter der ausgewählten Zeile siehst du alle unterschiedlichen Werte mit ihren Mods, auch von anderen Seiten. Du kannst einen dieser Werte oder den Basiswert wählen. Die letzte beitragende Mod liefert den automatischen Vorschlag. Beim Speichern gelten alle Ergebnisse, auch auf anderen Seiten oder in ausgefilterten Zeilen. Die Kombination erfasst XML-Dateien in den vom Spiel unterstützten Modverzeichnissen einschließlich Sprachsuffix. Die gespeicherte Kombination behält die gewählte Dateiform bei.

Der Tooltip einer ausgegrauten RONModBase-Schaltfläche nennt den Grund. Der Tooltip der Liste **Installierte Mods** erscheint links, damit die Aktionen rechts daneben erreichbar bleiben.

## XML-Patches erstellen

Verwende das normale Modpaket mit `info.xml` und dem Pfad der Spieldatei im Paket. Füge vor `.xml` den Namensbestandteil `.patch` ein. Beispiele sind `Data/unitrules.patch.xml` und `Data/help.patch.xml.7`. Das Sprachsuffix entspricht der tatsächlich geladenen Datei. Der Patch ohne Suffix gilt für die englische Basis und für RoNs Rückfall auf diese Basis. Eine vollständige XML-Datei im selben Mod hat bei der aufgelösten Variante Vorrang.

Für Konstanten in `rules.patch.xml` gilt das oben gezeigte Format unter `ROOT/CONSTANTS`. Eine Datei kann zusätzlich oder für sich allein Werte in vorhandenen Auswahlkategorien ändern. Der Patch adressiert die Kategorie über ihre ID und den vorhandenen Eintrag über seinen genauen XML-Namen.

```xml
<ROOT>
  <CATEGORIES id="mapsizes">
    <CATEGORY name="Big Huge"><DATA>105</DATA></CATEGORY>
  </CATEGORIES>
</ROOT>
```

Der Patch ersetzt nur den Text von `DATA`. Reihenfolge, Eintragsnamen und die übrigen Felder bleiben erhalten. Ein fehlender oder mehrdeutiger Name schlägt fehl. Im Kombinierer bilden Änderungen derselben Kategorie und desselben Namens einen gemeinsamen Konflikt. Das Beispiel ändert einen simulierungsrelevanten Spielwert und gehört daher in ein Paket mit Netzwerkpflicht. Bestehende reine Regelpatch-Pakete mit `ronfixes-info.xml` verwenden weiterhin ihren bisherigen Solo-Ladepfad.

`Data/help.patch.xml` verwendet Kategorie und Eintragsnamen in Großbuchstaben aus der Spielhilfe. Der Patch ersetzt den gesamten angegebenen Eintrag oder fügt ihn innerhalb einer bestehenden Kategorie hinzu.

```xml
<ROOT>
  <BUILDINGS>
    <ENTRY name="COLOSSUS"><STRING>Maximum population: +$NUMBER7.</STRING></ENTRY>
  </BUILDINGS>
</ROOT>
```

Der Text in `Data/rules_string_lookup.patch.xml` wird über die Kategorie und beide Hash-Attribute adressiert.

```xml
<ROOT>
  <CAT hash="3630095">
    <STRING hash="500231088" hash_i="505352868">Additional oil: +$NUMBER0. Oil gift: $NUMBER1.</STRING>
  </CAT>
</ROOT>
```

Andere XML-Dateien verwenden `PATCH` mit einem absoluten XPath je Operation. Jeder XPath muss genau einen Eintrag in der Ausgangsdatei auswählen. `SET` setzt Text oder ein Attribut. `REPLACE` ersetzt das Element und `APPEND` hängt ein Element unter dem ausgewählten Knoten an. `REMOVE` entfernt ein Element oder Attribut. Der Satz von Änderungen wird gemeinsam geprüft.

```xml
<PATCH>
  <SET select="/ROOT/SECTION/ENTRY[@name='example']" attribute="value">42</SET>
</PATCH>
```

Pfade und Schlüssel im Beispiel stehen stellvertretend für die Struktur der jeweiligen Spieldatei. Eingebaute Tooltip-Korrekturen und die Wahl von C++-Anzeigeanbietern sind lokal. Bei Gameplay-Patches prüft RONModBase im Multiplayer auch die zugrunde liegenden Spieldateien und bei sprachabhängiger Dateiauswahl die Spielsprache.

## Required native gameplay features (contract v1)

A format 2 `ronfixes-info.xml` may add `<NATIVE_FEATURES><FEATURE id="some_required_gameplay_feature"/></NATIVE_FEATURES>`. Use networkMode 1. This requires matching Host and mod_content binaries implementing `RONMODBASE_NATIVE_DATA_REQUIREMENTS_V1`; `RoNFixesQueryFeatureV1("data_native_requirements_v1",27)` reports ACTIVE after the installed-package guard is admitted. Use a required gameplay ID that the host reports active, directly or through a bundle. Unknown, unavailable, disabled and local features cannot satisfy the requirement.

For example, `<NATIVE_FEATURES><FEATURE id="object_mask_damage"/></NATIVE_FEATURES>` requires the standalone RoNFixes damage fix. The host checks both the plugin's own network mode and the accepted feature state. A local plugin with required subfeatures can satisfy only those active required subfeatures. Update the host, mod_content and multiplayer_fingerprint together for standalone IDs. Their private startup binding carries the accepted IDs separately from the unchanged lobby v2 fingerprint.

Auch eine aktive Pflicht-DLL wie `object_mask_damage` kann direkt als Voraussetzung dienen. Bei einem lokalen Plugin mit Pflichtfunktionen zählen nur die aktiven Pflichtfunktionen. Deaktivierte, unbekannte und abgelehnte Funktionen erfüllen keine Voraussetzung. Für direkte Kennungen Host, mod_content und multiplayer_fingerprint gemeinsam aktualisieren. Der bestehende Lobby-Fingerprint bleibt unverändert.

The host carries an immutable accepted Required-feature roster through selected-content multiplayer/replay validation. Requirements have their own canonical required fingerprint contribution because description metadata is otherwise excluded from payload hashing. Session snapshots preserve them too. The XML combiner retains their union in generated complete-package metadata and on recombination. A selected direct Solo fragment or complete package is checked before the existing start veto; complete packages need no XML materialization merely to check a requirement. With the combiner off, unselected pure rules fragments remain inert. Installing one does not activate its data or demand its prerequisite for an unrelated game.

When installed metadata needs this service, the host requests the existing shared save/load owner even if the required consumer is absent. Before ordinary native Save/Load replaces the current world, the existing bounded prefix probe restores its stream cursor and validates the data that the native loader will use. For v16 it follows both serialized GameInfo selections and active overlays. For v15 the saved path strings are historical and ignored by the native loader; the check uses current active content, never attempts to resolve a missing historical name. An early regular-load refusal leaves the existing world's state intact. No new native hook location or alternate XML loader is introduced.

Older format 2 packages remain supported. An older strict metadata parser rejects NATIVE_FEATURES on a pure fragment. A complete materialized package manually moved to an older Host can still load as ordinary XML while that Host ignores its sidecar; this is outside the minimum-Host contract. Do not claim automatic old-Host refusal for that route. Matching current Host/mod_content binaries and the normal package fingerprint/admission paths are required. The new implementation has regression cases prepared; game and two-client acceptance are separate.

Restart RONModBase after adding, removing or changing native-requirement package contracts. Guard admission and native declaration snapshots belong to that startup session. Hot installation is not supported or claimed technically blocked at every ordinary save-loader route. The installed-package scan itself does not activate data, enable the combiner, or demand the population capacity feature. With additive_mods off the startup service is metadata-only; complete packages remain usable when their declared Required features are accepted, and pure unmaterialized fragments remain inert unless explicitly selected (where materialization is required).
