[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# Combine XML mods

Set `additive_mods=true` in the `[fixes]` section of your RONModBase INI and start EE June 2024 (Steam build `14787288`) through the launcher. In the Workshop mod manager, use **Create combination** to choose and order enabled mods. You can mix complete XML files with explicit `Data/rules.patch.xml` fragments. Use **Reload Assets** to discover the generated local mod, then choose it under **Game Mods** in a Solo Quick Battle. A single supported fragment can also be chosen directly there.

For a complete XML file, the combination compares each value with the corresponding file in the game's `Data` directory. A copied stock value leaves other mods' changes in place. Equal changes agree, and independent changes accumulate. An explicit fragment assignment can deliberately restore the stock value. When a structural change prevents reliable field matching, choose the complete section in `rules.xml` where sections can be identified, or one complete file otherwise.

Each building ramp cost is one choice. The resource in `SUPPORT0` or `SUPPORT1` travels with its corresponding `SUPPORTVALUE0` or `SUPPORTVALUE1` amount. The two pairs and unrelated fields of the same building can be combined independently.

Each conflict row shows the file, setting, base value, values contributed by the visible mods, and the result. Browse the mod columns in groups and filter by file, search term or automatic suggestion. Use the details for the selected row to see every distinct value and its contributing mods, including mods on other pages. Choose the base value or any contribution. The last contributing mod supplies the automatic suggestion. Saving applies the results across all pages and filters. The combination covers direct `Data/*.xml` files. Language-suffixed files, scripts, binaries and other assets are outside this XML combination.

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

Use the custom filenames for fragment packages. Vanilla ignores the fragment and omits the package from its Game Mods dropdown. A saved combination has a conventional `info.xml` and a complete `Data/rules.xml`, so it can also be loaded as a local Solo mod in Vanilla. This release covers Solo Quick Battle on Windows. Treat saves, replays, automatic multiplayer distribution, and Proton as unverified. Keep the Steam page description in the existing Workshop editor.

## Verification

On Windows with EE build `14787288`, two local fragment packages were absent from the Vanilla Solo lobby and appeared with the feature enabled. Directly selecting one gave the Romans a commerce limit of `90` in the Ancient Age. Starting the next match without a mod in the same process restored `70`. “Reload Assets” started another patched process and rediscovered the local combination. The conflict dialog saved the explicitly selected value `80` instead of the proposed `90` and included a separate farm rule. Vanilla recognized that combination and showed the selected commerce limit of `80`. The in-game Mod Details dialog displayed the formatted description. In the original combined RoNFixes checkout, the Win32 build and all 174 tests in the game-backed CTest configuration passed.

The native Workshop upload and subscription path was inspected statically. Publishing and then subscribing to a new fragment package remains unverified.

## Native integration

The module uses the shared EE-2024 executable identity and hook transaction. The exact byte guards are in [module.cpp](../src/fixes/additive_mods/module.cpp). The runtime owns the trampolines until process exit and rolls back an incomplete installation before releasing the process.

- The package classifier recognizes the reserved manifest and fragment names. The list adapter uses the native Solo flag before supplying a native `GameMod` entry. The start adapter checks the live game-mod combo selection before the engine commits its final mod index. At `rise+0x1C5D4E`, `EDI` carries the setup object and `EAX` is the native start validation result. A preparation failure returns through the existing zero-result path.
- The [shared XML adapter](Native_Hooks.md#priority-and-optional-hook-groups) supplies the prepared path at `rise+0x627C8A` after the original path resolution. At that site `EDI` is the native filename `String` and `[EBP+0xC]` is the original logical filename. The rule subscriber checks the active package and logical rules filename. It keeps the prepared full file through native loading and releases it after unloading the package. Ordinary and generated full mods use the original file path.
- The Workshop pane adapter adds named controls to the live XML document before the native control builder runs. Its `thiscall` click adapter forwards the existing identifiers to the original handler. The new controls open owned Windows dialogs while the Workshop menu is running.

<a name="deutsch"></a>

# XML-Mods kombinieren

`additive_mods=true` unter `[fixes]` in der RONModBase-INI setzen und EE Juni 2024 (Steam-Build `14787288`) über den Launcher starten. Im Workshop-Modmanager mit **Kombination erstellen** aktivierte Mods auswählen und sortieren. Vollständige XML-Dateien und explizite `Data/rules.patch.xml`-Fragmente können gemeinsam verwendet werden. Danach **Assets neu laden** und die Kombination in der Solo-Schnellschlacht unter **Spiele-Mods** auswählen. Einzelne Teilmods lassen sich dort ebenfalls direkt auswählen.

Bei einer vollständigen XML-Datei dient die entsprechende Datei im Spielordner `Data` als Basis. Mitkopierte Originalwerte lassen Änderungen anderer Mods bestehen. Gleiche Änderungen stimmen überein, unabhängige Änderungen werden zusammengeführt. Ein Fragment kann den Basiswert absichtlich wieder setzen. Wo sich Felder nach einer Strukturänderung nicht zuverlässig zuordnen lassen, wählt man in `rules.xml` den vollständigen Abschnitt, sofern er eindeutig erkennbar ist. In anderen Fällen wählt man die vollständige Datei.

Jeder steigende Gebäudekostenanteil ist eine gemeinsame Auswahl. Die Ressource aus `SUPPORT0` oder `SUPPORT1` gehört zum jeweiligen Betrag aus `SUPPORTVALUE0` oder `SUPPORTVALUE1`. Das zweite Paar und andere Felder desselben Gebäudes lassen sich unabhängig kombinieren.

Die Konflikttabelle zeigt Datei, Einstellung, Basiswert, Werte der sichtbaren Mods und Ergebnis nebeneinander. Blättere bei vielen Mods durch die Spalten. Filtere nach Datei, suche nach einer Einstellung oder zeige nur automatische Vorschläge. Unter der ausgewählten Zeile siehst du alle unterschiedlichen Werte mit ihren Mods, auch von anderen Seiten. Du kannst einen dieser Werte oder den Basiswert wählen. Die letzte beitragende Mod liefert den automatischen Vorschlag. Beim Speichern gelten alle Ergebnisse, auch auf anderen Seiten oder in ausgefilterten Zeilen. Die Kombination erfasst Dateien direkt unter `Data/*.xml`. Dateien mit Sprachsuffix, Skripte, Binärdateien und andere Assets sind ausgenommen.

Der Tooltip einer ausgegrauten RONModBase-Schaltfläche nennt den Grund. Der Tooltip der Liste **Installierte Mods** erscheint links, damit die Aktionen rechts daneben erreichbar bleiben.

Ein Teilmod enthält `ronfixes-info.xml` im Paketstamm und `Data/rules.patch.xml`. Die Beispiele oben zeigen das Format. Für die Workshop-Verteilung ist der registrierte Steam-Paketordner vorgesehen. Geprüft ist bisher die Verwendung lokaler Teilmods im Spiel. Der vollständige Upload- und Abotest für dieses Format steht aus. Das Fragment kann eindeutig adressierbare Attribute unter `ROOT/CONSTANTS` ändern. Ausgelassene Attribute behalten den Basiswert oder einen bereits angewandten Wert. Die optionale Langbeschreibung ist über **Mod-Details** verfügbar. Dafür stehen `H`, `P`, `BR`, `UL`, `LI`, `B` und `I` zur Verfügung. Auch bestehende Vollmods können neben ihrer `info.xml` eine `ronfixes-info.xml` für diese Ansicht bereitstellen.

Vanilla ignoriert die Teil-Datei und zeigt das Paket ohne `info.xml` nicht unter „Spiele-Mods“ an. Eine gespeicherte Kombination enthält die normale `info.xml` und eine vollständige `Data/rules.xml` und kann so auch in Vanilla im Einzelspieler geladen werden. Die Freigabe umfasst die Solo-Schnellschlacht unter Windows. Spielstände, Replays, die automatische Multiplayer-Verteilung und Proton sind gesondert zu prüfen. Die Beschreibung der Steam-Seite wird weiterhin im Workshop bearbeitet.
