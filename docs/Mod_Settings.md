[Deutsch](#deutsch)

# Mod settings

Open the game's **Tools & Extras → Steam Workshop** menu, select an XML or script package that declares options, and choose **Mod Settings**. Edit the values and save. RONModBase creates a local **Configured** package. Use **Reload Assets** and select that package or its generated script in Solo Quick Battle. The digest in the display name identifies the prepared files. Earlier configurations stay available. Native startup settings take effect the next time the game starts.

The first version covers Solo data packages and startup settings for native plugins installed beside the selected profile. Host transfer, settings that change on entering a match, and saving or replaying a configuration have separate verification requirements.

## For authors

Use a `ronmodbase-settings.xml` manifest and stable package and option IDs. `OPTION` entries provide a localized label, a type, a default, and for numbers the minimum, maximum and step. Integers and fixed-point decimals are supported, along with Boolean switches. A package binds XML options to explicit numeric fields. A BHS binding changes the integer initializer marked with `// @ron-setting option_id`. The source package stays read-only. Choose the [examples](../examples/mod-settings/) for population, unit costs, and Auto Ages.

An option can specify `widget="checkbox"` for Boolean values or `text`, `number`, `slider`, or `slider-number` for numbers. The default is a checkbox or a number field with step buttons. Optional `group` and `help` attributes add a section heading and help text. A child `<TEXT lang="de" name="…" group="…" help="…" unit="…"/>` replaces only the supplied texts for that language. Untranslated fields use their option attributes. Numeric input is corrected when committed, and the corrected value is shown in the field.

For a native plugin, install its definition under `settings/plugins/<plugin-id>/ronmodbase-settings.xml` beside the profile. Declare its matching `plugin` ID and use startup scope. Implement the optional, versioned [startup callback](../include/RoNFixes/settings.h). The host supplies the validated values before `prepare`. Players open **Plugin Settings** to edit the settings of loaded native plugins.

An approved native plugin can also export [`RoNModBaseGetSettingsEditorV1`](../include/RoNFixes/settings_ui.h). Its editor creates controls inside a panel owned by RONModBase and collects typed values only when the user saves. RONModBase validates and persists the values. The session exposes the game language and numeric constraints. The [native example](../examples/mod-settings/native/settings_example.c) uses the public language, style, settings editor and normalization APIs.

The [setting widget API](../include/RoNFixes/setting_widgets.h) creates the same checkboxes, numeric fields and sliders the standard editor uses. Query the widget table with `RoNModBaseGetSettingWidgetsV1`, create a control inside your panel, and get or set its typed value. Use the session's numeric constraints and decimal values in thousandths. Each widget commits typed input when the field loses focus, the player presses Enter, or the plugin reads it during Save.

<a name="deutsch"></a>

# Mod-Einstellungen

Öffne **Extras → Steam Workshop** im Spiel, wähle ein XML- oder Skriptpaket mit eigenen Optionen und klicke **Mod-Einstellungen**. Nach dem Speichern liegt ein lokales **Configured**-Paket vor. Klicke **Assets neu laden** und wähle in der Solo-Schnellschlacht dieses Paket oder sein erzeugtes Skript. Die Prüfsumme im Namen kennzeichnet den erzeugten Stand. Frühere Varianten bleiben auswählbar. Startwerte nativer Plugins gelten ab dem nächsten Spielprozess.

Die erste Fassung unterstützt Datenpakete in Solo und Startwerte lokal installierter nativer Plugins. Für die automatische Hostübertragung, Partiewerte nativer Plugins und die Wiederverwendung in Spielständen oder Replays sind weitere Spielprüfungen erforderlich.

Die [Beispielpakete](../examples/mod-settings/) zeigen Population, Einheitenkosten, Auto Ages und ein natives Plugin. Native Startwerte kommen über den [optionalen SDK-Einstieg](../include/RoNFixes/settings.h) vor `prepare` an. **Plugin-Einstellungen** öffnet die Einstellungen der geladenen nativen Plugins.

Eine Option kann `widget="checkbox"` für Wahrheitswerte oder `text`, `number`, `slider` oder `slider-number` für Zahlen angeben. Ohne diese Angabe erscheint ein Kontrollkästchen oder ein Zahlenfeld mit Schritttasten. `group`, `help` und sprachabhängige `TEXT`-Elemente ergänzen Gruppen, Hilfetexte und Übersetzungen. Zahlen werden beim Übernehmen korrigiert und direkt im Feld angezeigt.

Freigegebene native Plugins können über [`RoNModBaseGetSettingsEditorV1`](../include/RoNFixes/settings_ui.h) eigene Bedienelemente in einem von RONModBase bereitgestellten Dialogbereich einbinden. Erst beim Speichern liest und prüft RONModBase die typisierten Werte. Die Schnittstelle stellt Spielsprache und Wertebereiche bereit. Das [native Beispiel](../examples/mod-settings/native/settings_example.c) verwendet die öffentlichen Schnittstellen für Sprache, Dialogstil, Editor und Eingabeprüfung.

Über [`RoNModBaseGetSettingWidgetsV1`](../include/RoNFixes/setting_widgets.h) stehen dieselben Kontrollkästchen, Zahlenfelder und Schieberegler wie im Standarddialog für eigene Oberflächen zur Verfügung. Bedienelemente im Dialogbereich erstellen und ihre typisierten Werte lesen oder setzen. Dezimalwerte werden in Tausendsteln übergeben. Ein Eingabefeld übernimmt die Eingabe bei Fokuswechsel, Enter oder beim Auslesen für das Speichern.
