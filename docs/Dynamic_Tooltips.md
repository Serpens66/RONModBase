# Dynamische Tooltips in EE 2024

RONModBase korrigiert Standardvorlagen in Deutsch, Englisch, Spanisch, Französisch und Italienisch. Die Vorlagen verwenden die von RoN bereitgestellten Werte. Ein XML-Mod kann die betreffenden Regeln ändern und den Standardtext weiterverwenden. Der Text folgt der geladenen Sprache und den wirksamen Regeln.

| Beschreibung | Vanilla-Platzhalter | Regelwert |
| --- | --- | --- |
| Kapitalismus | `$NUMBER0`, `$NUMBER1` | `CAPITALISM_OIL_PROD`, `CAPITALISM_OIL_GIFT` |
| Pyramiden | `$NUMBER4` | `PYRAMIDS_CITY_DISCOUNT` |
| Hängende Gärten | `$NUMBER4` | `HANGING_GARDENS_INDUSTRY_DISCOUNT` |
| Verbotene Stadt | `$NUMBER2` | `FORBIDDEN_CITY_BASE_GATHER` |
| Porzellanturm | `$NUMBER2`, `$NUMBER3` | `PORCELAIN_RARE`, `PORCELAIN_MARKET` |
| Rotes Fort und Kampagnenvariante | `$NUMBER3` | `RED_FORT_FORT_HPS` |
| Niederländer | `$NUMBER7`, `$NUMBER5` | `DUTCH_INTEREST_CAP`, `DUTCH_SHIP_DISCOUNT` |
| Briten | `$NUMBER8` | `BRITISH_FREE_FISHERMEN` |
| Irokesen | `$NUMBER1` | `IROQUOIS_EXTRA_HITS` |
| Amerikaner | `$NUMBER8` | `AMERICANS_UPGRADE_DISCOUNT` |
| Sozialismus | `$NUMBER0` | `SOCIALISM_UNIT_BONUS` |
| Terrakotta-Armee, spanische Hilfe | `$STRING3` | Als Sekunden formatierter Wert aus `TERRA_COTTA_DELAY` |

RONModBase bereitet die Vorlagen beim Laden der Vanilla-Sprachdateien vor. Eine vom Spiel gewählte vollständige Mod-Datei hat Vorrang. Mit `Data/help.patch.xml` oder `Data/rules_string_lookup.patch.xml` kann ein Mod einzelne Einträge liefern und die übrigen von der korrigierten Basis erben. Für Deutsch lautet der Dateiname zum Beispiel `help.patch.xml.7`. Die vorhandenen Platzhalter stehen auch in eigenen Vorlagen zur Verfügung. Das Prozentzeichen steht im Text, etwa in `$NUMBER4 %`. Die Positionsnummer gehört zum jeweiligen Tooltip. [XML-Patchformate](Additive_Mods.md#deutsch)

## Werte aus einem XML-Mod

Lege `Data/tooltip_values.xml` in den ausgewählten Spiele-Mod. Jede Bindung benennt den genauen Hilfeschlüssel und eine Position von 7 bis 9. Der Wert kann aus einer unterstützten, bereits geladenen Spielregel stammen oder direkt angegeben werden. Die Bindung gilt für den Text, den RoN für diesen Schlüssel geladen hat. Ein Textpatch kann zum Beispiel die Vanilla-Hilfe erweitern, ein vollständiger Modtext kann dieselbe Bindung verwenden.

```xml
<TOOLTIP_VALUES>
  <TOOLTIP key="BUILDINGS/METROPOLIS">
    <NUMBER index="7" rule="METRO_BUILDINGS"/>
    <NUMBER index="8" rule="CITY_GATHER" entry="2"/>
    <STRING index="7">Grundeinkommen</STRING>
  </TOOLTIP>
  <TOOLTIP key="UNITS/THECEO">
    <NUMBER index="7" rule="THECEO_UNIT_RANGE"/>
    <NUMBER index="8" rule="THECEO_UNIT_LOS"/>
  </TOOLTIP>
</TOOLTIP_VALUES>
```

Der Text kann zum Beispiel `$STRING7: +$NUMBER8 Reichtum.` oder `+$NUMBER7 Reichweite und +$NUMBER8 Sichtweite.` enthalten. Zahlen lassen sich auch direkt als `<NUMBER index="7" value="-15"/>` angeben. `NUMBER7` und `STRING7` sind unterschiedliche Positionen. Prozentzeichen, Einheiten und Satzbau kommen aus der Vorlage. Regeln werden während der Anzeige aus den wirksamen Spielwerten gelesen.

- Unterstützte Schlüssel sind der Bau- und Wunderpfad `BUILDINGS/…` sowie `UNITS/THECEO`, `UNITS/THESENATOR` und `UNITS/THEMONARCH`. Für andere Teilansichten gelten deren eigene native Anzeigepfade. Das Beispiel zur Weltstadt bindet den Wert an den **Haupttooltip** der Weltstadt.
- Skalare Regelquellen sind `CITY_BUILDINGS`, `METRO_BUILDINGS`, `THECEO_UNIT_RANGE`, `THECEO_UNIT_LOS`, `THESENATOR_BUILD_ARMOR`, `THEMONARCH_CAV_ARMOR`, `AMERICANS_BARRACKS_GATHER` und `INCA_WEALTH_PER_MINER`. `CITY_GATHER` benötigt `entry="0"` bis `entry="5"` für Nahrung, Holz, Reichtum, Wissen, Metall und Öl. Das sind die Grundwerte vor kontextabhängigen Zuschlägen.
- RONModBase liest die Datei beim Aufbau der Spielhilfe neu. Eine vorhandene Sprachvariante wie `tooltip_values.xml.7` liefert die vollständige Belegung für diese Sprache. Andernfalls gilt `tooltip_values.xml`. Jede Position darf pro Hilfeschlüssel und Art einmal vorkommen. Eine ungültige Datei wird protokolliert und RoN zeigt die Hilfe über den normalen Pfad an.
- Ein registrierter C++-Anbieter hat für genau seine Position Vorrang. Die Anzeige selbst darf lokal variieren. Die Inhaltsprüfung erfasst weiterhin Dateien, die Teil eines abgleichpflichtigen Gameplay-Pakets sind.

## Weitere native Anzeigepfade

Die separaten Bauhinweise für den Stadtausbau und Nationstexte wie das amerikanische Kaserneneinkommen verwenden eigene native Aufrufe. Bei Nationen belegt RoN je nach Nation auch die hohen Positionen. Diese Pfade benötigen eine eigene Zuordnung der freien Slots, bevor sie XML-Bindungen unterstützen können. Änderungen an Voraussetzungen oder Fähigkeiten können zusätzlich unterschiedliche Textzeilen erfordern.

## Werte aus einem nativen Mod

Registriere während `prepare` für einen genauen Schlüssel wie `BUILDINGS/PYRAMIDS` jeweils eine Zahl oder einen String. Die Schnittstelle [tooltip_values.h](../include/RoNFixes/tooltip_values.h) wird aus der geladenen `RONModBase.dll` aufgelöst. Die Schnittstelle verwendet dieselben Positionen 7 bis 9. Bau- und Wunderwerte werden verarbeitet, wenn RoN den Text parst. Die drei oben genannten Einheiten können ihre Werte auch im Haupttooltip beziehen.

Die Eingabe `force` ist beim ersten Aufruf normalerweise `0`. Bei `CONFLICT` enthält das Ergebnis die ID des aktuellen Anbieters. Der Mod kann die eigene Registrierung überspringen, eine andere Position samt eigener Vorlage wählen oder ausdrücklich mit `force=1` erneut aufrufen. Bei `REPLACED` erhält er die verdrängte Plugin-ID. Eine Übernahme betrifft genau das Tupel aus Hilfeschlüssel, Positionsart und Index. Andere Zahlen und Strings desselben Tooltips bleiben registriert. Die Plugin-Priorität bestimmt die Reihenfolge der Vorbereitung. Die letzte erfolgreiche erzwungene Registrierung gewinnt.

Beispiel für einen Tooltip mit `$NUMBER7` und eine vom Mod gesteuerte Konfliktentscheidung. `register_value` ist der Funktionszeiger aus `GetProcAddress`.

```c
static uint32_t __stdcall provide_bonus(void* context,
    const RONModBaseTooltipValueEventV1* event, RONModBaseTooltipValueOutputV1* out)
{
    (void)event;
    out->number = *(const int32_t*)context;
    return 1;
}

static int32_t current_bonus = 12;

static uint32_t register_bonus(RoNModBaseRegisterTooltipValueV1Fn register_value,
    int user_prefers_this_provider)
{
    static const wchar_t key[] = L"BUILDINGS/PYRAMIDS";
    RONModBaseTooltipValueRegistrationV1 request = { sizeof(request), key,
        (uint32_t)(sizeof(key) / sizeof(key[0]) - 1), RONMODBASE_TOOLTIP_VALUE_NUMBER,
        7, 0, provide_bonus, &current_bonus };
    RONModBaseTooltipValueResultV1 result = {0};
    uint32_t status = register_value(&request, &result);
    if (status == RONMODBASE_TOOLTIP_VALUE_CONFLICT && user_prefers_this_provider) {
        request.force = 1;
        status = register_value(&request, &result);
    }
    return status;
}
```

Der Callback läuft synchron auf dem Spielthread. Er kann die aktive Sprache aus dem Event ablesen und einen UTF-16-Text mit höchstens 128 Codeeinheiten plus Nullterminator zurückgeben. Eine Rückgabe von `0` ergibt bei Zahlen `0` und bei Strings einen leeren Text. Callback und Kontext bleiben bis zum Prozessende gültig. Werte möglichst direkt aus dem aktuellen Zustand lesen und im Callback weder die Simulation noch die Oberfläche verändern.

Darstellung und Anbieterwahl dürfen im Multiplayer lokal variieren. Änderungen an Spielregeln und gemeinsam genutzten Daten fallen weiterhin unter den Multiplayer-Abgleich.
