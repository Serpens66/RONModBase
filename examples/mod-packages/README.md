# RoNFixes mod packages

Each example has a format 2 manifest with a permanent ID, semantic version and explicit network mode. AFFECTS records the contexts the author intends to affect. Package loading and actual effects follow the game paths for the package's assets.

- **Presentation overlay, network mode 0.** Copy the presentation-overlay folder to a test location and run the generator against that copy. It writes one synthetic texture from scratch. Copy the completed package to the game's mods directory and enable it using the native Mod Manager. Use Reload Assets to see the menu effect of enabling or disabling it. The package uses the native global asset overlay route, which does not require the dropdown package's info.xml. The menu texture is a local presentation change. The generator does not read an original game file.
- **Commerce rules, network mode 1.** The commerce-rules folder supplies a rule fragment that sets COMMERCE_CAP entry0 to 80. Follow the [rule-fragment instructions](../../docs/Additive_Mods.md) to prepare it and inspect the resulting rule. Players using this change in the same multiplayer game should have the same effective rule and configuration. Context declarations do not establish native integration or test coverage.

    python make_presentation_asset.py path/to/presentation-overlay-copy
