# Mod settings examples

These examples target the June 2024 Extended Edition build. Create the local source package from a file you already have. The generator creates a new directory and retains the original input.

## Population and Auto Ages

Use the June 2024 game’s `Data/rules.xml` for the population example. For Auto Ages, supply the existing 10-minute variant with its `minutes_per_age` declaration. The Auto Ages generator preserves the script’s author credits and moves the original explanatory comment to the line before the marked assignment.

    python generate_example.py population path/to/rules.xml path/to/game/mods/PopulationSettings
    python generate_example.py auto-ages path/to/Auto_Ages_10_Min.bhs path/to/game/mods/AutoAgesSettings

In the game's Workshop Mod Manager, select the source package and open **Mod Settings**. Set the value, save, then use **Reload Assets**. In Solo Quick Battle, select the new **Configured** game mod for population or the generated script with the content digest in its name for Auto Ages.

The population example changes the final research step and the label and value of the last population choice in the matching data layout. Its default is 200 and the upper bound is the existing maximum of 300. Choose the edited last population entry in the lobby and advance the population research to exercise both changes. Nation and wonder adjustments still follow the supplied rules.

## Native plugin

With the Win32 MSVC environment active, compile the example from the RONModBase repository root.

    cl /nologo /W4 /utf-8 /LD /MT /Iinclude examples/mod-settings/native/settings_example.c /link /OUT:settings_example.dll

Place the resulting DLL in the `plugins` directory beside the active INI. Put the supplied native manifest at `settings/plugins/settings_example/ronmodbase-settings.xml` beside the same INI, then enable `settings_example=true` under `[plugins]`. The example validates and copies its startup value, and it writes `SETTINGS_EXAMPLE startup_value=10` to the launch log on first use.

Open **Plugin Settings** to edit the setting in the example's own Win32 panel. Restart the game and check the new value in the log. This example leaves game mechanics untouched. It reads the active game language and numeric constraints from the provided session, uses the public validation and styling functions, and lets the host write the preset.

[Authoring and activation](../../docs/Mod_Packages.md)
