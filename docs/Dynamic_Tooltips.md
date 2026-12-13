# Dynamische Tooltips in EE 2024

RONModBase korrigiert die Standardvorlagen für Kapitalismus, Pyramiden und Hängende Gärten in Deutsch, Englisch, Spanisch, Französisch und Italienisch. Die Vorlagen verwenden die von RoN bereitgestellten Werte. Ein XML-Mod kann die betreffenden Regeln ändern und den Standardtext weiterverwenden. Der Text folgt der geladenen Sprache und den wirksamen Regeln.

| Beschreibung | Vanilla-Platzhalter | Regelwert |
| --- | --- | --- |
| Kapitalismus | `$NUMBER0`, `$NUMBER1` | `CAPITALISM_OIL_PROD`, `CAPITALISM_OIL_GIFT` |
| Pyramiden | `$NUMBER4` | `PYRAMIDS_CITY_DISCOUNT` |
| Hängende Gärten | `$NUMBER4` | `HANGING_GARDENS_INDUSTRY_DISCOUNT` |

RONModBase erkennt den vollständigen Text der ausgelieferten Vorlagen und gezielt geprüfter Varianten von Serp_besser und CBP XML only. Beim Vergleich zählen nur Unterschiede im Leerraum als gleichwertig. Ein abweichender Textwert, Zusatztext oder fehlender Eintrag geht unverändert an RoN zurück. Die Wunderhilfe wird erst nach einem Treffer kopiert. Eigene Vorlagen können die bereits von RoN befüllten Platzhalter verwenden. Das Prozentzeichen steht im Text, etwa in `$NUMBER4 %`. Die Positionsnummer gehört zum jeweiligen Tooltip. `$NUMBER4` kann bei einem anderen Gebäude einen anderen Wert enthalten.

## Werte aus einem nativen Mod

Registriere während `prepare` für einen genauen Schlüssel wie `BUILDINGS/PYRAMIDS` jeweils eine Zahl oder einen String. Die Schnittstelle [tooltip_values.h](../include/RoNFixes/tooltip_values.h) wird aus der geladenen `RONModBase.dll` aufgelöst. Die erste Version bietet `$NUMBER7` bis `$NUMBER9` sowie `$STRING7` bis `$STRING9` im nativen Bau- und Wunderpfad, wo RoN die Hilfe mit `StringList::parse` verarbeitet. Andere Hilfearten benötigen einen eigenen nachgewiesenen Anzeigepfad.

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
