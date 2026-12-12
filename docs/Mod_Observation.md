# Engine mod observation

Enable `mod_observation=true` under `[fixes]` in the launcher profile for EE June 2024, Steam build 14787288. The observer publishes local diagnostics in the launcher log and in a bounded in-process event stream. It keeps existing load, session, and save decisions in the engine.

### What gets recorded

| Observation | Evidence |
| --- | --- |
| XML parsed | MSXML returned success for the supplied resolved filename. |
| Additive rules parsed | MSXML successfully parsed the rules snapshot generated from the reported package fragment. |
| BHS read | The disk lexer read all requested bytes. Validation may compile a script before the match starts and later compilation can still fail. |
| TGA decoded | The synchronous native decoder returned. Other image load paths can bypass this point. |
| Scenario read | The native import path read all bytes of the inspected scenario chunk. Import or play may fail after that point. |
| Context entered or left | The native dispatch wrapper entered or returned from a game context. Dispatch may include lobby and selection screens. An event does not imply a match started. |
| Save writer or reader finished | The native save reader/writer took its successful return path and closed its file in the observed path. A void close supplies no independent disk persistence guarantee. |
| Replay promoted | The native rename from the finalized temporary recording succeeded. |
| Replay header accepted | The file was open and its header was accepted. This event describes the header, so gameplay can still fail to start. |

Mod files are recorded once per path and context instance. A local package identifier is its folder name. A Workshop identifier comes from the item folder under the native Steam app 287450 layout. A generated additive-rules file is attributed to its package fragment when MSXML successfully parses the exact registered snapshot. Temporary paths stay out of the event. Other paths produce no package event. The hooks also omit unrelated asset formats, reused cached resources that perform no observed operation, and BHS compiled from in-memory data. An empty observation is therefore inconclusive.

Context labels include quick battle, multiplayer (including its browser and lobby), campaign, tutorial, Conquer the World, editor, scenario, skill test, unit balance, save, and replay. Until a recognized dispatcher enters, records use `unclassified`. Nested replay has a separate instance. Observe the context instance alongside the process ID in the log because a managed restart starts a new stream.

### Win32 event API

Resolve `RoNFixesReadModEventV1` on the already loaded DLL and use [the C header](../include/RoNFixes/mod_events.h). Pass `sizeof(RoNFixesModEventV1)` and initially pass zero as the cursor. On `RF_MOD_EVENT_OK` or `RF_MOD_EVENT_GAP`, process the returned event and use its sequence when polling again. GAP reports that the bounded buffer dropped older events. The return value also distinguishes an empty stream from an unavailable observer. Polling is safe from other threads and does not install a callback in the engine. A process-local instance identifier distinguishes repeated visits to the same context.

The package and file fields use UTF-8. Artifact events carry a path relative to the game directory or the basename for an artifact outside it. The runtime observer reports local engine activity. The multiplayer package comparison and explicit snapshots are described in [RONModBaseMods](Mod_Packages.md).

### Save and replay sidecars

The matching launcher writes `<artifact filename>.ronfixes-<SHA256>.obs` next to an observed save or replay **after the owned game process exits**. This includes exit for a managed restart. While the game is running, the adapter records the native stream's file identity, confirms successful close and replay promotion where applicable, and places the evidence in a bounded shared-memory outbox. The launcher checks the same file and exact revision, confirms the native gzip trailer for compressed writes, then hashes the bytes through a stable read handle. Reads queue a digest check for the launcher log. The native events remain available in the game as soon as the observed operations occur.

The report contains the context and the package files observed in that context at write time. It covers the observed ordinary save, Conquer the World map save and replay paths. A missing file, unavailable identity, a changed revision, or a full outbox can omit a report. A digest already carrying different observed data is logged as a conflict and its earlier report remains available. The file stays usable without the report. The format is a diagnostic record of observed I/O and can be incomplete when the engine reuses cached resources. For a creator-supplied manifest and package fingerprint, use the explicit snapshot workflow. [RONModBaseMods](Mod_Packages.md)

### Native contract

Installation still requires the exact PE32 host identity. The [consumer adapter](../src/fixes/mod_observation/module.cpp), [mode adapter](../src/fixes/mod_observation/context.cpp) and [artifact adapter](../src/fixes/mod_observation/artifact.cpp) declare guarded instruction bytes and document the live values they observe. Mod file and artifact probes neither rewrite the path nor change native results. Mode wrappers invoke the original function and publish the exit separately. Hooks use the normal shared preflight and rollback.
