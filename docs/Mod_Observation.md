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

### Win32 context callbacks

Enable observation and add the optional undecorated `RONModBaseRegisterContextCallbacksV1` export to your existing plugin. The host calls it after plugin startup and before normal game execution. Use the borrowed host pointer during this call to subscribe. Each subscription has an ID within its plugin and an optional Pre and Post. Return `RONMODBASE_CONTEXT_OK` to keep the subscriptions. Any other return discards the plugin's entire batch. [Callback C header](../include/RoNFixes/context_callbacks.h) · [C++ example](../examples/context_callbacks.cpp)

The existing context hook delivers Pre after recording entry and Post before recording exit. Callbacks run synchronously on the dispatcher's thread, outside the host registry and observation recorder locks. They receive the mode and a process-local invocation ID. That ID belongs to the callback service. The polling API has its own context instance IDs. Nested replay can deliver a separate pair. Menu paths and cancellations that return normally also complete the dispatch. The completion status describes return or C++ unwind.

Pre runs in ascending priority, then by plugin ID and subscription ID. Post runs in reverse order for successfully paired subscribers. A failed Pre loses its Post. A Post-only subscription receives zero state. Each pair can pass a private `uintptr_t` from Pre to Post. Keep callback code, user data and any pointed-to state live for their documented lifetimes. Report callback failures through the return value. The host isolates C++ callback failures at the boundary, and abrupt process termination or hardware faults may prevent cleanup.

Copy the host's context and `set_enabled` function if you need to change activation after startup. Changes affect future invocations. In-flight invocations retain their pairs and still deliver Post. Both the callbacks and the polling events are local observations. Any subscriber that changes shared gameplay must declare that behavior under the multiplayer contract. The context callback payload carries neither a veto nor a replacement return value. [Multiplayer compatibility](Architecture.md#native-multiplayer-compatibility)

<a name="kontext-callbacks"></a>

### Kontext-Callbacks

Aktiviere `mod_observation` und ergänze den optionalen, undekorierten Export `RONModBaseRegisterContextCallbacksV1` im bestehenden Plugin. Die Anmeldung erfolgt nach dem Plugin-Start. Pre läuft nach dem protokollierten Kontexteintritt, Post vor dem protokollierten Austritt. Die Callbacks laufen synchron auf dem Thread des Dispatchers. Niedrigere Prioritäten kommen zuerst, Gleichstände entscheiden Plugin- und Abo-ID. Post läuft für erfolgreich gepaarte Abos in umgekehrter Reihenfolge. Eine logische Deaktivierung greift bei künftigen Aufrufen. Die API dient der lokalen Beobachtung, einschließlich Rückkehr aus Auswahlmenüs und Abbrüchen. Für Aufrufkonvention, Zustand und Fehlerfälle gelten der [C-Header](../include/RoNFixes/context_callbacks.h) und die englische Beschreibung oben. [C++-Beispiel](../examples/context_callbacks.cpp)

### Save and replay sidecars

The matching launcher writes `<artifact filename>.ronfixes-<SHA256>.obs` next to an observed save or replay **after the owned game process exits**. This includes exit for a managed restart. While the game is running, the adapter records the native stream's file identity, confirms successful close and replay promotion where applicable, and places the evidence in a bounded shared-memory outbox. The launcher checks the same file and exact revision, confirms the native gzip trailer for compressed writes, then hashes the bytes through a stable read handle. Reads queue a digest check for the launcher log. The native events remain available in the game as soon as the observed operations occur.

The report contains the context and the package files observed in that context at write time. It covers the observed ordinary save, Conquer the World map save and replay paths. A missing file, unavailable identity, a changed revision, or a full outbox can omit a report. A digest already carrying different observed data is logged as a conflict and its earlier report remains available. The file stays usable without the report. The format is a diagnostic record of observed I/O and can be incomplete when the engine reuses cached resources. For a creator-supplied manifest and package fingerprint, use the explicit snapshot workflow. [RONModBaseMods](Mod_Packages.md)

### Native contract

Installation still requires the exact PE32 host identity. The [consumer adapter](../src/fixes/mod_observation/module.cpp), [mode adapter](../src/fixes/mod_observation/context.cpp) and [artifact adapter](../src/fixes/mod_observation/artifact.cpp) declare guarded instruction bytes and document the live values they observe. Mod file and artifact probes neither rewrite the path nor change native results. Mode wrappers invoke the original function and publish the exit separately. Hooks use the normal shared preflight and rollback.
