# Optional larger address space (LAA)

RONModBase can start the supported EE 2024 executable with its Large Address Aware flag. This reproduces the header change used by Capablemite’s Modworks in **New Worlds z38**, while retaining the original game executable. It defaults **off**. On 64-bit Windows this permits a 32-bit process to address up to 4 GiB; it does not guarantee that any allocation succeeds or that every gameplay path is safe with high addresses.

Select **Larger address space (LAA)** in the launcher manager. The explicit choice is remembered per launcher profile, including when you choose Stock again. Without the manager, set this in the profile passed to the launcher:

    [launcher]
    large_address_aware=true

A remembered explicit manager choice takes precedence over that profile default. Saving other mod preferences does not store an implicit engine override. Leave `--game` pointed at the supported original `riseofnations.exe`. Selecting Stock while pointing `--game` directly at the known LAA derivative is refused before process creation, so the displayed mode and file-lock contract cannot diverge. The launcher selects the derivative before `CreateProcess`; changing the header of an already-created, suspended process would not change its address-space contract. [Microsoft runtime explanation](https://devblogs.microsoft.com/oldnewthing/20170906-00/?p=96955) · [Windows memory limits](https://learn.microsoft.com/en-us/windows/win32/memory/memory-limits-for-windows-releases)

## Files and validation

The only production source is the exact EE June 2024 baseline. The launcher creates `riseofnations.ronmodbase-laa.exe` **beside** it, retaining the application directory, native DLL search origin and game data roots. It changes only COFF Characteristics bit `0x20` at file offset `0x14e`: `0x0102` becomes `0x0122`. Code, sections, symbols, timestamps and other header fields are unchanged. The entire result must match the pinned derived SHA-256.

| Variant | Exact SHA-256 |
|---|---|
| Original | `30478a44b577cb11ebcbbbf53d3e93ba02fd2aacf3bdefa6552c9b6449625079` |
| LAA only | `75d9b49109d5eefe8ab9d73dc53f44f0e193c445b63c5b2e8e11ed9b90a6ef41` |

Both must have PE32/I386 and RSDS GUID `51d4f219-61c6-4f84-9d5b-c3361b0d291f`, age 1. The shared SDK recognizes both exact identities and retains their actual hashes. **Dependency for LAA:** rebuild and deploy RONModBase, RoNFixes and RoNNewWorlds together against the SDK exposing `RONMODBASE_EE2024_LAA_IDENTITY_V1`. An older statically linked consumer can still reject the derivative, even when the new host accepts it. This marker is a compile-time identity capability, not a change to C ABI v1. Stock builds against an older declared SDK remain supported; the optional LAA mode needs the newer matching build. Other patched executables are not accepted by clearing or ignoring the LAA bit.

The original remains untouched. A known derivative is validated and reused without rewriting. A foreign or modified file, directory or reparse-point link at the reserved name blocks creation and is never overwritten, repaired or deleted. Creation uses an exclusively created staging file, flush/readback validation and publication without replacement; checked failures remove only that owned staging file. Lack of write permission stops the LAA launch with an error. It never silently starts Stock instead. A process interrupted during creation can leave a `.creating-...` file; it is not selected as an executable and may be removed after confirming that no launcher still owns that attempt.

The launcher holds read handles that deny writes/deletion to both validated files until its game process exits. It uses the same selected mode and raw native command line for managed Reload Assets/self-restart. The derivative is retained for future reuse; no second game-data copy is required. To stop using it, select Stock. Once all game/launcher processes have exited, the derivative can be removed; the original is still the Steam launch target.

## Multiplayer and replays

LAA is currently a **required engine mode**: all human participants must use the same effective variant. Its exact actual executable hash enters the required gameplay inventory, even when no native gameplay add-on is selected. With the standard multiplayer fingerprint feature enabled, Stock versus LAA produces different installation/session fingerprints and prevents start approval. Identical modes use the ordinary agreement. Hook-address equality alone does not establish multiplayer equivalence under high-memory pressure.

The default Stock installation serialization remains unchanged. Extended replays keep the actual raw executable hash, so Stock and LAA archives remain distinct; no cross-variant replay compatibility is implied. The host SDK's acceptance of two exact identities does not normalize replay hashes. LAA does not implement New Worlds' separate distributed `memory_mb` growth policy.

## Review and verification

[Validated file creation](../src/launcher/laa_executable.cpp) · [pre-process selection and restart](../src/launcher/main.cpp) · [exact SDK gate](../src/game/ee2024/build.cpp) · [required inventory](../src/mods/gameplay_inventory.cpp) · [file/identity/collision fixtures](../tests/laa_executable_tests.cpp) · [manager persistence](../tests/launcher_manager_tests.cpp) · [actual inventory admission fixture](../tests/installed_packages_tests.cpp).

The default fixtures use their own compiled PE bytes and pinned fixture recipes, never installed game files. They cover exact one-bit creation, reuse, held-file locks, an additional-byte target patch, directory/hardlink collisions, source mutation/truncation, GUID/age/offset/expected-hash refusal and staging cleanup. The production wrapper has no configurable recipe or caller-provided hashes. The final coordinated Win32 builds passed **53/53 RONModBase tests**, **43/43 RoNFixes tests** and **16/16 RoNNewWorlds tests** on 2026-12-16. These include the actual file selector, creation/refusal/reuse, explicit preference precedence and Stock/LAA inventory start rejection. The final host DLL SHA-256 is `ccb1390a17f1facb92f69c6865b8a3c9fe32b7725f660180e265f5d883bdf715`. The production sibling filename's Steam start, Reload Assets, actual high-address use, Save/Load, extended replay and two-client acceptance remain **open** at this checkpoint. Earlier direct LAA game runs did not use this launcher/host path and are not promoted to that acceptance.

---

# Optional größerer Adressraum (LAA)

Im Mod-Manager **Größerer Adressraum (LAA)** auswählen oder im Launcherprofil unter `[launcher]` `large_address_aware=true` setzen. Standard ist Aus. Die gemerkte Managerwahl gilt pro Profil und hat Vorrang vor dessen Vorgabe. `--game` zeigt weiter auf das unveränderte Original. Der Launcher erzeugt oder verwendet nur die exakt geprüfte Datei `riseofnations.ronmodbase-laa.exe` daneben. Fremde Dateien werden nicht überschrieben; fehlende Schreibrechte führen zu einem Fehler und nicht zu einem unbemerkten Stock-Start.

Original und Spielordnerdaten bleiben erhalten. Nur das LAA-Headerbit der zusätzlichen EXE ändert sich. Der Modus bleibt beim verwalteten Selbstneustart erhalten. Alle Mehrspieler benötigen denselben wirksamen Modus; der Standardabgleich sperrt Stock gegen LAA. Erweiterte Replays behalten den tatsächlichen EXE-Hash. Die Option gibt keine Zusage über große Allokationen oder bisher ungeprüfte hohe Zeiger. Die finalen Win32-Suiten bestanden mit 53/53 Host-, 43/43 RoNFixes- und 16/16 RoNNewWorlds-Tests. Steam-Start über das Derivat, Reload Assets, hohe Zeiger, Save/Load, erweitertes Replay und zwei Clients bleiben als Spielabnahme offen; frühere direkte LAA-Läufe ersetzen sie nicht.
