# Multiplayer Workshop game mod acquisition

Set `multiplayer_mod_acquisition=true` under `[fixes]` for EE June 2024, Steam build 14787288. The standard profile enables this switch. All players must use the same setting. When a requested Workshop package is unavailable, disabled, or is not registered as a dropdown game mod, RONModBase sends the local launch down the game's existing mod failure path. The native download still completes both synchronization points. Setup clears the local Ready value if it was set and aborts local game preparation.

This targets the Workshop game mod chosen in the lobby's game mod list. A package that loads successfully can still have different file contents, and background overlays are resolved independently on each machine. For a comparison of explicitly supplied package selections and gameplay inputs, see [RoNFixesMods](../../../docs/Mod_Packages.md#inspect-compare-and-archive).

## Native contract

The shared executable gate verifies the full PE32 SHA-256 and CodeView GUID/Age. The module checks the original failure return at `rise+0x1a966f` (`b8 0a 00 00 00 5f 5e 8b e5 5d c2 04 00`). It retains the frame and uses the original return value 10 (`LIBERR_BUFF_NOT_SYNCED`) and `ret 4` cleanup.

- At `rise+0x1a96ad`, the native `SubscribeModNow` call has returned a borrowed `ModPackage*` in EAX. A null result branches to the existing failure return. Otherwise the original `mov esi,eax`, `test esi,esi`, `je` sequence runs.
- At `rise+0x1a96ba`, AL holds the native `isDropdownMod` result and ESI holds the same package. A false result or a clear Enabled byte at `ESI+0x150` takes the same failure return before native activation. A usable package follows the original `test al,al`, `je`, `mov ecx,esi` and existing activation at `ESI+0x151`.

The callbacks retain no package pointer. The shared hook manager checks both complete instruction spans before installation and restores them on rollback. The module uses the existing lobby fields and packet format. A peer can still get a different local outcome if its own download fails.

## Verification

The optional `multiplayer_mod_acquisition` CTest loads the exact audited game EXE into a private image and calls the original `GameMods::download` and `GameMod::sync` bodies. It substitutes local observers for Workshop acquisition, classification and each sync point. It checks the unmodified false success, native zero-ID rejection, each patched rejection, valid activation, native `force_load`, both barriers and hook removal. Steam and live participants are outside this fixture.
