[Deutsch](#deutsch)

# Mod settings

Open the game's **Tools & Extras → Steam Workshop** menu, select an XML or script package that declares options, and choose **Mod Settings**. Edit the values and save. RONModBase creates a local **Configured** package. Use **Reload Assets** and select that package or its generated script in Solo Quick Battle. The digest in the display name identifies the prepared files. Earlier configurations stay available. Native startup settings take effect the next time the game starts.

The first version covers Solo data packages and startup settings for native plugins installed beside the selected profile. Host transfer, settings that change on entering a match, and saving or replaying a configuration have separate verification requirements.

## For authors

Use a `ronmodbase-settings.xml` manifest and stable package and option IDs. `OPTION` entries provide a localized label, a type, a default, and for numbers the minimum, maximum and step. Integers and fixed-point decimals are supported, along with Boolean switches. A package binds XML options to explicit numeric fields. A BHS binding changes the integer initializer marked with `// @ron-setting option_id`. The source package stays read-only. Choose the [examples](../examples/mod-settings/) for population, unit costs, and Auto Ages.

For a native plugin, install its definition under `settings/plugins/<plugin-id>/ronmodbase-settings.xml` beside the profile. Declare its matching `plugin` ID and use startup scope. Implement the optional, versioned [startup callback](../include/RoNFixes/settings.h). The host supplies the validated values before `prepare`. The settings UI shows the installed plugins enabled in the selected profile when the selected game mod has no settings.

<a name="deutsch"></a>

# Mod-Einstellungen

Öffne **Extras → Steam Workshop** im Spiel, wähle ein XML- oder Skriptpaket mit eigenen Optionen und klicke **Mod-Einstellungen**. Nach dem Speichern liegt ein lokales **Configured**-Paket vor. Klicke **Assets neu laden** und wähle in der Solo-Schnellschlacht dieses Paket oder sein erzeugtes Skript. Die Prüfsumme im Namen kennzeichnet den erzeugten Stand. Frühere Varianten bleiben auswählbar. Startwerte nativer Plugins gelten ab dem nächsten Spielprozess.

Die erste Fassung unterstützt Datenpakete in Solo und Startwerte lokal installierter nativer Plugins. Für die automatische Hostübertragung, Partiewerte nativer Plugins und die Wiederverwendung in Spielständen oder Replays sind weitere Spielprüfungen erforderlich.

Die [Beispielpakete](../examples/mod-settings/) zeigen Population, Einheitenkosten, Auto Ages und ein C++-Plugin. Native Startwerte kommen über den [optionalen SDK-Einstieg](../include/RoNFixes/settings.h) vor `prepare` an. Wenn die ausgewählte Spielmod keine eigenen Einstellungen hat, bietet der Dialog die aktivierten nativen Plugins des aktuellen Profils an.
