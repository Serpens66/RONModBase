[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# Native hooks and build changes

## Ownership and dependencies

Check installed SDK features, the host's hook plans, and the relevant consumer plans before adding a site. Send a private plugin hook through the [plugin host](../include/RoNFixes/plugins.h). A shared site has one adapter owned by RONModBase or one designated plugin. Other consumers use its versioned service. Keep consumer-specific policy and configuration with the consumer. Declare hard dependencies and test the mod with those dependencies alone.

A call through a live function entry accepts the detours at that entry. A consumer that reads code, relies on a pristine span, or jumps into a continuation also has a byte compatibility requirement. Document such reads separately from writes. Review both when a new hook overlaps either kind of dependency. The host's current registry covers its own installed hooks. A shared site needs a defined callback contract, including thread, order, nesting, state, failure, and how the original result and any replacement compose.

## Build-specific evidence

Complete the feature-specific vanilla audit before choosing a site or changing the native behavior. Trace relevant original callers, branches, inputs, outputs, side effects, lifetime and cleanup. Record module SHA-256, machine and CodeView GUID plus Age, the resolved RVA, expected live bytes and relocation treatment, and which original instructions run before or after the callback. Distinguish a function entry from a call instruction. Document incoming edges, continuation, calling convention, register and flag assumptions, stack and object lifetime. Keep raw research and game files outside the public repository.

Compute addresses as loaded module base plus audited RVA. Use fixed RVAs on an identified build and compare the actual live bytes. This path requires no runtime pattern scan. Unknown builds remain ineligible. For a build update, verify the new module identity and repeat the feature-specific audit. A signature can locate a candidate for review. Independently confirm control flow, boundaries, ABI, data layouts, and derived targets before admitting that build. Revalidate the actual pinned hook backend when it changes.

## Install, observe and remove

Prepare the complete startup plan and validate the full guarded intervals. On overlap, startup fails with both owners and the overlapping half-open span. Immediately before activation the host compares live bytes again. It checks the generated patch's destination, padding and continuation, and records the actual displaced byte range. If activation fails, the host rolls back unpublished changes and verifies restoration. Startup fails before the game's entry point is released.

Keep published hooks, enabling state and trampolines valid for process lifetime. Disable behavior logically through the adapter. A quiescent DLL unload is a separate audited case. The host retains a reference to the DLL until clean group removal. On a foreign overwrite it leaves the observed bytes alone and retains the reference. Any future raw executable byte patch needs its own audited, centrally managed write path with the same ownership, live-byte and lifetime rules.

Resolve `RoNModBaseQueryNativeHooksV1` from the already loaded host using the [C header](../include/RoNFixes/native_hooks.h). Query a loaded module base and a half-open RVA range. The copied records include the owner, feature, type, guarded range and displaced range. The hook list is a point-in-time snapshot. An empty result gives no claim about hooks installed outside the host. An undersized buffer reports how many entries the query found. A retry takes a fresh snapshot.

`RoNModBaseCheckNativeHooksV1` compares saved patch bytes against live spans. It returns a mismatch count and logs each newly observed disagreement. When mod observation is active and a context hook publishes an entry, the automatic check runs before context Pre callbacks. Use the explicit check independently when observation is disabled or an observation hook can no longer be reached. The check is read-only.

## SDK compatibility and verification

Preserve existing exports, layouts, conventions, lifetimes, return meanings, defaults, side effects, and persisted formats when extending the SDK. Review multiplayer requirements for each plugin, feature, and option. Shared simulation, shared data and shared networking behavior require matching content. Treat uncertain effects as required until verified. Prefer existing events over polling. Keep dormant hook paths cheap and dispatch callbacks outside registry locks. Check the original path, repeat use, rollback, and combination with other adapters. Exercise public behavior with synthetic Win32 fixtures and record separate game evidence for actual native contracts. [Validation](Validation.md#english)

## Sources of the operating rules

- The Stronghold mod workspace supplied the audit-first, build identity and process-lifetime patch rules.
- Ensrick and the APIShared maintainers and contributors supplied the single-owner model for native sites, callback pairing, declaration of dependencies, and immutable snapshots. [APIShared revision 8a720701ab72285ad60425e317b13156815ccf18](https://github.com/SHCDE-APIShared/APIShared/tree/8a720701ab72285ad60425e317b13156815ccf18)
- Rawra and the Script Extender contributors supplied examples of shared native detours, target resolution and event dispatch. The reviewed fork was revision `3c1455ecbdc97dabe75bfc05e1d0ddbe1bfa07ff`. [Script Extender upstream](https://gitlab.com/rawra-stronghold-crusader/shcde-script-extender)

---

<a name="deutsch"></a>

# Native Hooks und Buildwechsel

## Zuständigkeit und Adressen

Prüfe zuerst die vorhandenen SDK-Dienste und Hook-Pläne. Ein einzelner Mod reicht seinen Hook beim Host ein. Bei gemeinsamem Bedarf bekommt die Stelle einen Besitzer, dessen versionierter Dienst Aufrufreihenfolge, Thread, Zustand und Fehlerverhalten regelt. Die einzelnen Mods behalten ihre Fachlogik und deklarieren ihre Abhängigkeiten. Ein Aufruf über den Live-Einstieg akzeptiert dort installierte Detours. Wer Originalbytes prüft oder in eine Fortsetzung springt, dokumentiert die erwartete Bytespanne als zusätzliche Abhängigkeit.

Schließe vor der Wahl einer Stelle den featurebezogenen Vanilla-Audit ab. Erfasse Modul-Hash, Machine, CodeView-GUID und Age, RVA und Live-Bytewache, Relokationen, alle relevanten Kontrollflusskanten, Fortsetzung, Aufrufkonvention, Stack, Register, Flags und Zustandslebensdauer. Feste RVAs sind nach vollständiger Buildprüfung zulässig. Adresse = geladene Modulbasis + RVA. Der bekannte Build braucht keinen Pattern-Scan. Unbekannte Builds bleiben gesperrt. Eine Signatur kann Kandidaten für spätere Audits liefern. Sie ersetzt die Prüfung von Kontrollfluss, ABI und Datenlayout nicht.

## Installation und Integrität

Der Host prüft alle geschützten Spannen, bevor er die Start-Hooks veröffentlicht. Ein Konflikt verhindert die Freigabe des Spiels und benennt beide Besitzer und die überlappende Spanne. Direkt vor Aktivierung vergleicht der Host die Live-Bytes erneut. Nach Aktivierung prüft er Sprungziel, Füllbytes und Fortsetzung und erfasst die tatsächlich verdrängte Spanne.

Veröffentlichte Hooks und Trampoline bleiben bis Prozessende gültig. Einstellungen schalten ihr Verhalten logisch um. Physische Rücknahme ist auf fehlgeschlagene Installation vor Veröffentlichung und auditierte, ruhende DLL-Entladepfade beschränkt. Der Host hält die DLL bis zur erfolgreichen Rücknahme. Bei fremder Änderung verweigert er die Rücknahme, behält die Referenz und protokolliert den Befund. Weitere direkte Byte-Patches benötigen einen auditierten und zentral verwalteten Schreibpfad.

Die [Win32-Abfragen](../include/RoNFixes/native_hooks.h) liefern eine kopierte Liste nach Modulbasis und halb offener RVA-Spanne und prüfen gespeicherte Patchbytes gegen den laufenden Prozess. Die Integritätsprüfung meldet neue Befunde und schreibt keinen Code. Sie läuft auch beim Eintritt in einen erreichbaren Kontext-Hook vor den Pre-Callbacks, wenn die Mod-Beobachtung aktiv ist. Ist die Beobachtung ausgeschaltet oder der Hook unerreichbar, kann die Prüfung separat aufgerufen werden. Die Liste enthält die vom Host verwalteten Hooks.

## SDK und Abnahme

Erweitere die ABI additiv und prüfe Auswirkungen auf bestehende Verbraucher, einschließlich Thread, Reihenfolge, Standardwerte, Lebensdauer, Fehler und gespeicherter Formate. Nutze bestehende Ereignisse vor Polling und halte inaktive Pfade günstig. Tests prüfen öffentliche Verträge, Fehlerpfade und kombinierte Installation. Spieltests belegen die betroffenen Pfade getrennt von synthetischen Win32-Fixtures. Klassifiziere im Multiplayer gemeinsame Simulation, Daten und Netzwerkverhalten als Pflichtinhalt. Bei unklarer Wirkung gilt der Pflichtmodus. [Prüfanleitung](Validation.md#deutsch) · [Quellen](#sources-of-the-operating-rules)
