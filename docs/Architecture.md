[English](#english) · [Deutsch](#deutsch)

<a name="english"></a>

# Runtime and extension contract

## Launcher bootstrap

The x86 launcher creates its own target process as a debuggee. It lets the Windows loader run and suspends the main thread before the PE entry point. After the breakpoint fires, the launcher removes the temporary INT3 and restores EIP and the instruction cache. LoadLibraryW and the exported initializer run on separate bootstrap threads while the main entry point stays blocked. The launcher calculates the address of LoadLibraryW in the target from its actual module base and export RVA, allowing for different ASLR bases.

The launcher detaches the debugger and releases the main thread after status 0. If initialization fails, it terminates only the process it started. DllMain installs no hooks. The initialized DLL stays loaded until process exit, with its active hooks in place. Hot reload is unavailable.

The bootstrap request contains magic, version, size, and bounded UTF-16 paths. Status 0 means ready. Status 10 indicates an invalid request, 11 an unknown build, 12 an invalid configuration, 13 an unverified audit contract, 14 a hook error, 15 an internal error, and 16 a plugin error. The launcher returns 125 for its own failures. On normal exit it returns the game's exit code.

## Identity and modules

The production DLL verifies the full EXE SHA-256, PE32 machine type, and RSDS CodeView GUID and age. It accepts only the original baseline and its exact LAA-only derivative pinned in `src/game/ee2024/build.hpp`; their raw hashes remain distinct. [Optional LAA launch](Large_Address_Aware.md). Each hook has an RVA and a complete validated byte sequence. Its address is the loaded module base plus that RVA. Unrecognized binaries remain unpatched.

Base compatibility settings live in [RONModBase.ini](../config/RONModBase.ini). Installed native add-ons use the [plugin interface](Mod_Packages.md#start-a-native-plugin) and enable their DLLs under `[plugins]`. A plugin can read individual settings under `[fixes]` when several behaviors share native hooks or process state.

The host checks all submitted hook plans before installation. Conflicts cover the entire validated region, including bytes beyond the jump. An overlap during bootstrap blocks startup and identifies both owners and the overlapping span. Plugins at the same site share one adapter with a defined callback order. The host owns the executable changes. [Native hooks and build changes](Native_Hooks.md#english)

Each inline hook that calls the original needs its own initially empty trampoline slot. The slot must remain alive through rollback. Multiple hooks may use the same detour code, but they must store their original trampolines in distinct variables. Otherwise earlier hooks would call the last published trampoline. `HookManager` rejects that plan before activation.

`HookManager` encapsulates SafetyHook. It creates disabled hooks first, including the decoder and trampolines. It decodes the guarded span with the pinned x86 decoder, checks the displaced instructions against their guard, and verifies the published jump, padding, destination and continuation. The manager reserves all resources before activation. If activation fails, it disables active hooks in reverse order, checks the original bytes, and flushes the instruction cache. Rollback failure blocks release of the target process. Destruction of a manager before the game entry point also cleans up previously successful modules.

Windows loads the game at a random low address. If nothing is free below it, the memory search of the pinned SafetyHook revision can fail although most of the address space is free: above the target it tries free regions at their unaligned start and skips them. A start then ended with `InlineHook preparation failed`. The manager now lets Windows choose a block and tries once more. If that fails as well, the message contains the reason for both attempts.

On Windows the pinned SafetyHook revision temporarily protects memory pages and uses an exception handler. Threads continue running unless they hit the protected path. SafetyHook leaves some VirtualProtect results unchecked and relies on its caller to flush the instruction cache. The shared manager adds the cache flush and checks activation and rollback. Platform behavior still requires separate validation.

The host activates startup plans during bootstrap. A plugin that handles a DLL loaded later may use the host's late hook-group functions at audited, serialized points in that DLL's native load and unload path. Each late group targets one loaded image. The graphics diagnostics plugin submits its renderer group after the successful native `LoadLibraryW` and before factory resolution. It removes the group after native renderer shutdown and before `FreeLibrary`. Both operations use the central hook management and collision checks. The host retains the loaded DLL until the owning plugin successfully removes its group. If the patch has been overwritten, the host refuses removal, keeps its DLL reference, and reports the mismatch. General plugin hot reload is unavailable. [Example renderer contract](https://github.com/Serpens66/RoNFixes/blob/main/docs/Graphics_Device_Diagnostics.md)

For `RF_HOOK_MID`, supply a Win32 callback compatible with `safetyhook::MidHookFn`, explicitly `void __cdecl callback(safetyhook::Context&)`. On x86 `safetyhook::Context` aliases `safetyhook::Context32` in the pinned revision. For `RF_HOOK_INLINE`, use the target function's audited calling convention and signature. [Dependency revisions](../third_party/Versions.md#english)

## Add a module

1. Audit the vanilla function, including states, ABI, lifetime, SEH cleanup, and reentrancy. Record the evidence and test limits in the module.
2. Document build-specific RVAs, complete expected instruction bytes, register and stack assumptions, and ownership at the hook site. Keep contracts used by one fix with that fix. Shared native data and adapters belong under `game/ee2024`.
3. Implement the module under `fixes/<id>`. Declare the plugin ID and document the settings in its own project. Register a plugin for an independent fix. For a fix that shares a native site, extend the plugin that owns the site. Submit the validated plan during plugin preparation.
4. Keep per-attempt state within the relevant fix, scoped by SetupWin instance and nested call. Unverified vanilla behavior requires a feature-specific audit.
5. Check reproduction, corrected behavior, repeated use, and rollback. Where fixes share a hook site, verify their combined installation. Document the reproducible test and its limits in the module folder or a guide in this repository.

The [shared camera service](Camera_Zoom.md#english) provides one host-owned patch for compatible main-camera zoom-out requests.

The test DLL `RoNFixesProbe.dll` is a separate build target with a marker-controlled test adapter. Only the probe recognizes that marker. Production still requires the approved game baseline.

## Feature status API v1

A Win32 mod running in the game process can resolve the named export `RoNFixesQueryFeatureV1` from the already loaded DLL with `GetProcAddress`. Start with `GetModuleHandleW(L"RONModBase.dll")` for standard installations. Supply the existing module handle if the launcher used a custom DLL name. Use the calling convention and return values in the [C header](../include/RoNFixes/feature_status.h). Pass the ASCII module ID from the [fix catalog](../config/RONModBase.ini) and its byte length, excluding any terminator. The buffer must be readable for the supplied length and contain 1 to 63 lowercase ASCII letters, digits, or underscores. [Win32 C example](../examples/query_feature.c)

| Status | Meaning |
| --- | --- |
| `RF_FEATURE_ACTIVE` | The feature was installed directly. |
| `RF_FEATURE_ACTIVE_VIA_BUNDLE` | An installed bundle supplies the behavior. The status is the same when both switches are enabled. For example, `multiplayer_search_recovery` supplies the `multiplayer_search_failure` behavior. |
| `RF_FEATURE_OFF` | The feature is disabled and no installed bundle supplies it. |
| `RF_FEATURE_UNAVAILABLE` | The feature was requested but could not be installed in this runtime. |
| `RF_FEATURE_UNKNOWN` | The ID is absent from this RoNFixes version. |
| `RF_FEATURE_NOT_READY` | Successful bootstrap has yet to publish feature status. |
| `RF_FEATURE_INVALID_ARGUMENT` | The ID pointer is null, the length is outside the supported range, or the bytes do not form a valid ID. |

The snapshot describes the local process after bootstrap. It describes installed behavior that may apply only to specific game modes and gives no information about peer compatibility. Use the existing mod behavior if the DLL, export, or feature is unavailable. The v1 interface provides this query without adding game hooks.

## Native multiplayer compatibility

Set `network_mode` in the V1 DLL descriptor to `RF_NETWORK_LOCAL` or `RF_NETWORK_REQUIRED`. For a DLL with multiple features, optionally export the undecorated `RoNFixesGetPluginNetworkModeV1` from [plugins.h](../include/RoNFixes/plugins.h). It returns one of those modes for each additional declared feature. With no export, features inherit the DLL mode. A required DLL is compared whenever loaded. A local DLL is also compared while it supplies a required feature or has a required setting. The comparison includes the DLL version and file digest.

The host uses reported feature status after preparation. Both an active feature and one supplied by a bundle count as active. A native settings manifest may specify `networkMode="0"` or `networkMode="1"` on each `OPTION`. Omitted options inherit the DLL mode. Required options contribute their canonical values as accepted by the startup callback.

In RONModBase, `local_mod_startup`, `multiplayer_mod_acquisition` and `additive_mods` are required when active. The Solo script path, game restart, Workshop settings editor and observation are local. `multiplayer_fingerprint` implements the compatibility protocol and participates through its versioned lobby agreement.

The agreement shares the service's lobby update limit with the game. The host waits up to three seconds until joins and departures settle, combines its vote with the proposal or commit, and needs no agreement while it is the only player. A changed update waits up to two seconds for the previous one. Unanswered repeats slow down from 5 to 30 seconds.

## Engine mod events

The [optional observation feature](Mod_Observation.md) provides a versioned polling API for local game-context, mod-file and artifact events. Native plugins can also subscribe to [Pre/Post context callbacks](Mod_Observation.md#win32-context-callbacks). The same context adapter owns the hooks for both services.

## Renderer module lifecycle

A native add-on can export the undecorated `RoNModBaseGetRendererModuleCallbackV1` described in [renderer_module.h](../include/RoNFixes/renderer_module.h). RONModBase asks for the callback before plugin preparation. It installs one shared pair of graphics loader hooks when at least one add-on subscribes.

The callback runs on the native graphics loader thread. It receives the renderer handle before the game resolves the renderer factory, and again after native renderer shutdown before the game releases its library reference. The event also reports whether the DLL matches the supported June 2024 renderer. A subscriber can install and remove its own late hook group at these boundaries using the context and functions provided during plugin preparation. The host calls subscribers in registration order on load and in reverse order on close. Subscribers must inspect `supported` before using build-specific addresses and must leave the loader lifecycle to the game. Renderer notification is local. Each consumer declares the network mode of the behavior it installs.

## Shared UI services

Resolve the exports from the running RONModBase module using the same approach as for feature status. [Game language](../include/RoNFixes/game_language.h) returns the active EE interface language once the game has initialized its localization. Use an English label when the export or language is unavailable. The value comes from the game and can differ from the Windows interface language.

[Dialog style](../include/RoNFixes/dialog_ui.h) provides the colors, common control styling and message handlers used by RONModBase. Call it on the owning UI thread during construction and message dispatch of your own Win32 dialog. [Mod settings](Mod_Settings.md) covers the standard UI and the optional native custom editor.


---

<a name="deutsch"></a>

# Laufzeit und Erweiterungsvertrag

## Bootstrap

Der x86-Starter erstellt ausschließlich seinen eigenen Zielprozess als Debuggee. Er lässt den Windows-Loader laufen und hält die Hauptausführung vor dem PE-Einstieg an. Ein temporäres INT3 wird nach dem Halt vollständig zurückgenommen; EIP und Instruktionscache werden wiederhergestellt. LoadLibraryW und die exportierte Initialisierung laufen auf separaten Bootstrap-Threads, während der Programmeinstieg gesperrt bleibt. Die Adresse des tatsächlichen LoadLibraryW-Moduls wird im Zielprozess per Modulbasis plus Export-RVA ermittelt; gemeinsame ASLR-Basen werden nicht angenommen.

Erst nach Status 0 trennt der Starter die Debug-Verbindung und gibt die Hauptausführung frei. Bei Fehlern beendet er ausschließlich seinen selbst gestarteten Prozess. DllMain installiert keine Hooks. Die initialisierte DLL wird bis Prozessende festgehalten; laufende Hooks werden nicht entladen. Kein Hot-Reload.

Die Bootstrap-Anforderung hat Magic, Version, Größe und begrenzte UTF-16-Pfade. Die Statuswerte reichen von 0 für „bereit“ bis zu den Fehlercodes 10 bis 16. Sie stehen für eine ungültige Anforderung (10), einen unbekannten Build (11), eine ungültige Konfiguration (12), einen offenen Auditvertrag (13), einen Hookfehler (14), einen internen Fehler (15) oder einen Pluginfehler (16). Der Starter selbst liefert 125 für seine Fehler. Bei normalem Ablauf übernimmt er den Exitcode des Spiels.

## Identität und Module

Die Produktions-DLL prüft vollständigen EXE-SHA-256, PE32-Maschine und RSDS-CodeView-GUID/Age. Nur das unter `src/game/ee2024/build.hpp` festgeschriebene Original und sein exaktes LAA-Derivat sind zugelassen; ihre tatsächlichen Hashes bleiben getrennt. [Optionaler LAA-Start](Large_Address_Aware.md#optional-größerer-adressraum-laa). Jeder Hook besitzt einen RVA und eine vollständige geprüfte Bytefolge; Adresse = geladene Modulbasis + RVA. Unbekannte Binärdateien erhalten keine Hooks.

Einstellungen der Basis stehen in [RONModBase.ini](../config/RONModBase.ini). Installierte native Zusatzpakete verwenden die [Plugin-Schnittstelle](Mod_Packages.md#native-plugins) und aktivieren ihre DLLs unter `[plugins]`. Teilen sich mehrere Funktionen dieselben Hooks oder denselben Prozesszustand, kann das Plugin ihre Schalter unter `[fixes]` lesen.

Der Host prüft alle eingereichten Hook-Pläne gemeinsam vor der Installation. Zur Konflikterkennung zählt der gesamte geprüfte Bytebereich über die Sprunglänge hinaus. Überschneidungen beim Bootstrap blockieren den Spielstart. Die Diagnose nennt beide Besitzer und die überlappende Spanne. Funktionen an derselben Stelle nutzen einen Adapter mit festgelegter Aufrufreihenfolge. Der Host verwaltet die Änderungen am ausführbaren Speicher. [Native Hooks und Buildwechsel](Native_Hooks.md#deutsch)

Jeder Inline-Hook mit Originalaufruf braucht einen eigenen, zunächst leeren Empfänger für das Trampolin. Der Empfänger lebt mindestens bis zur Rücknahme. Mehrere Hooks dürfen denselben Ersatzcode benutzen, aber ihre Originale nicht in dieselbe Variable schreiben. Andernfalls würde das zuletzt veröffentlichte Trampolin auch von den früheren Hooks aufgerufen. `HookManager` lehnt den Plan vor der Aktivierung ab.

SafetyHook bleibt hinter `HookManager` gekapselt. Hooks werden zunächst deaktiviert erzeugt, einschließlich Instruktionsdecoder und Trampoline. Der Manager dekodiert die Spanne mit dem festgeschriebenen x86-Decoder, vergleicht die verdrängten Instruktionen mit der Bytewache und prüft nach Aktivierung Sprung, Füllbytes, Ziel und Fortsetzung. Alle Ressourcen werden vor Aktivierung reserviert. Bei Aktivierungsfehlern werden bereits aktivierte Hooks rückwärts deaktiviert, Originalbytes geprüft und der Instruktionscache geleert. Misslingt die Rücknahme, darf der Zielprozess nicht freigegeben werden. Vor Programmeinstieg zerstörte Manager räumen auch erfolgreiche frühere Module auf.

Windows lädt das Spiel an eine zufällige niedrige Adresse. Ist darunter nichts frei, kann die Speichersuche der festgeschriebenen SafetyHook-Revision scheitern, obwohl der Adressraum größtenteils frei ist: Oberhalb des Ziels probiert sie freie Bereiche an ihrem nicht ausgerichteten Anfang und überspringt sie dann. Der Start endete in diesem Fall mit `InlineHook preparation failed`. Der Manager lässt jetzt Windows einen Block wählen und versucht es einmal erneut. Scheitert auch das, nennt die Meldung den Grund beider Versuche.

Die gewählte SafetyHook-Revision benutzt unter Windows zeitweilig gesperrte Speicherseiten mit einem Exception-Handler. Threads außerhalb des geschützten Pfads laufen weiter. Einige VirtualProtect-Rückgabewerte bleiben bei SafetyHook ungeprüft. Das Leeren des Instruktionscaches übernimmt der Aufrufer. Die gemeinsame Verwaltung ergänzt den Cache-Flush und prüft Aktivierung und Rücknahme. Das Plattformverhalten braucht eigene Prüfungen.

Der Host aktiviert Start-Hooks beim Bootstrap. Für eine später geladene DLL darf ein Plugin die Hook-Gruppen des Hosts an auditierten und serialisierten Stellen im nativen Lade- und Entladepfad verwenden. Jede Gruppe gehört zu genau einem geladenen Modul. Die Grafikdiagnose reicht ihre Renderer-Hooks nach erfolgreichem nativem `LoadLibraryW` und vor dem Auflösen der Factory ein. Sie entfernt die Gruppe nach dem nativen Beenden des Renderers und vor `FreeLibrary`. Beides läuft über die zentrale Hook-Verwaltung und Überschneidungsprüfung. Der Host hält eine Referenz auf die geladene DLL, bis der Besitzer seine Gruppe erfolgreich entfernt. Bei überschriebenen Patchbytes verweigert der Host die Rücknahme, hält die DLL weiter geladen und meldet die Abweichung. Allgemeines Hot-Reload von Plugins ist nicht verfügbar. [Renderer-Vertrag](https://github.com/Serpens66/RoNFixes/blob/main/docs/Graphics_Device_Diagnostics.md)

`RF_HOOK_MID` erwartet einen Win32-Callback gemäß `safetyhook::MidHookFn`, also `void __cdecl callback(safetyhook::Context&)`. Auf x86 steht `safetyhook::Context` in der festgeschriebenen Revision für `safetyhook::Context32`. Für `RF_HOOK_INLINE` gelten die auditierte Aufrufkonvention und Signatur der Zielfunktion. [Revisionen der Abhängigkeiten](../third_party/Versions.md#deutsch)

## Ein weiteres Modul hinzufügen

1. Vanilla-Funktion einschließlich Zuständen, ABI, Lebensdauer, SEH-Aufräumen und Wiedereintritt auditieren. Kurzbeleg und Testgrenzen im jeweiligen Modul dokumentieren.
2. Buildabhängige RVAs, vollständige erwartete Instruktionsbytes, Register/Stapel und Besitz an der Hook-Stelle dokumentieren. Behalte nur von einem Fix verwendete Verträge bei seiner Implementierung. Gemeinsame native Daten und Adapter gehören unter `game/ee2024`.
3. Implementiere das Modul unter `fixes/<kennung>`. Trage Kennung, Standardwert und Abhängigkeiten im Modulkatalog ein. Ergänze die Option im Fix-Katalog und im Profil ohne Hooks. Registriere für einen unabhängigen Fix ein Plugin. Erweitere bei einer gemeinsamen Hook-Stelle das Plugin, dem die Stelle gehört. Reiche den geprüften Hookplan bei der Plugin-Vorbereitung ein.
4. Pro-Ladeversuch-Zustände gehören zum jeweiligen Fix, getrennt nach SetupWin-Instanz und verschachteltem Aufruf. Die Core-Laufzeit stellt keinen globalen Ersatz für unbekannte Vanilla-Verträge bereit.
5. Reproduktion, korrigierten Ablauf, Wiederholung und Rücknahme prüfen. Bei gemeinsam genutzten Stellen die kombinierte Installation prüfen. Dokumentiere den reproduzierbaren Test und seine Grenzen im Modulordner oder in einem Leitfaden dieses Repositories.

Der [gemeinsame Kameradienst](Camera_Zoom.md#deutsch) verwaltet eine Patchstelle für kompatible Anforderungen zum Herauszoomen der Hauptkamera.

Die Test-DLL `RoNFixesProbe.dll` ist ein separates Buildziel mit einem Marker-gesteuerten Testadapter. Diese Zulassung existiert nicht in `RONModBase.dll`; sie kann keine Spielbaseline autorisieren.

## Status-API v1

Ein Win32-Mod im Spielprozess kann den Export `RoNFixesQueryFeatureV1` per `GetProcAddress` aus der bereits geladenen DLL beziehen. Bei einer Standardinstallation liefert `GetModuleHandleW(L"RONModBase.dll")` das Handle. Bei abweichendem DLL-Namen das vorhandene Modulhandle übergeben. Aufrufkonvention und Statuswerte stehen im [C-Header](../include/RoNFixes/feature_status.h). Übergeben werden die ASCII-Kennung aus dem [Fix-Katalog](../config/RONModBase.ini) und ihre Bytezahl ohne Terminator. Der Puffer muss über diese Länge lesbar sein und 1 bis 63 ASCII-Kleinbuchstaben, Ziffern oder Unterstriche enthalten. [Win32-Beispiel in C](../examples/query_feature.c)

| Status | Bedeutung |
| --- | --- |
| `RF_FEATURE_ACTIVE` | Die Funktion wurde direkt installiert. |
| `RF_FEATURE_ACTIVE_VIA_BUNDLE` | Ein installiertes Gesamtmodul liefert die Funktion. Der Status gilt auch, wenn beide Schalter aktiv sind. Zum Beispiel liefert `multiplayer_search_recovery` das Verhalten von `multiplayer_search_failure`. |
| `RF_FEATURE_OFF` | Die Funktion ist aus und wird von keinem installierten Gesamtmodul geliefert. |
| `RF_FEATURE_UNAVAILABLE` | Die Funktion wurde angefordert, konnte in dieser Laufzeit aber nicht installiert werden. |
| `RF_FEATURE_UNKNOWN` | Diese RoNFixes-Version kennt die Kennung nicht. |
| `RF_FEATURE_NOT_READY` | Der Bootstrap hat den Status noch nicht veröffentlicht. |
| `RF_FEATURE_INVALID_ARGUMENT` | Der Zeiger ist null, die Länge liegt außerhalb des gültigen Bereichs oder die Bytes bilden keine gültige Kennung. |

Der Status gilt für den lokalen Prozess nach dem Bootstrap. Er zeigt installierte Funktionen an, deren Verhalten auf einzelne Spielmodi begrenzt sein kann. Bei fehlender DLL, fehlendem Export oder fehlender Funktion verwendet der Mod sein bisheriges Verhalten. Die Abfrage in v1 benötigt keine zusätzlichen Spiel-Hooks.

## Multiplayer-Kompatibilität nativer Plugins

Setze im V1-Deskriptor der DLL `network_mode` auf `RF_NETWORK_LOCAL` oder `RF_NETWORK_REQUIRED`. DLLs mit mehreren Features können zusätzlich `RoNFixesGetPluginNetworkModeV1` aus [plugins.h](../include/RoNFixes/plugins.h) ohne Namensdekoration exportieren. Der Export liefert für jedes zusätzlich deklarierte Feature einen der beiden Modi. Ohne Export erben Features den DLL-Modus. Eine Pflicht-DLL wird verglichen, sobald sie geladen ist. Eine lokale DLL wird ebenfalls verglichen, wenn sie ein Pflichtfeature bereitstellt oder eine Pflichtoption verwendet. Der Vergleich umfasst Version und Dateiprüfsumme der DLL.

Der Host verwendet den gemeldeten Feature-Zustand nach der Vorbereitung. Direkt aktive und von einem Gesamtmodul gelieferte Features zählen gleichermaßen als aktiv. Im nativen Einstellungsmanifest kann jede `OPTION` mit `networkMode="0"` oder `networkMode="1"` gekennzeichnet werden. Ohne Kennzeichnung gilt der DLL-Modus. Pflichtoptionen fließen mit den kanonischen Werten ein, die der Startcallback angenommen hat.

In RONModBase gelten `local_mod_startup`, `multiplayer_mod_acquisition` und `additive_mods` bei Aktivierung als Pflicht. Solo-Skriptpfad, Spielneustart, Workshop-Einstellungseditor und Beobachtung sind lokal. `multiplayer_fingerprint` stellt das Prüfprotokoll bereit und nimmt über die versionierte Lobby-Vereinbarung teil.

Die Vereinbarung teilt sich die Grenze des Dienstes für Lobbyupdates mit dem Spiel. Der Host wartet bis zu drei Sekunden, bis Beitritte und Austritte abgeschlossen sind, sendet seine Stimme zusammen mit Vorschlag oder Bestätigung und braucht allein keine Vereinbarung. Ein geändertes Update wartet bis zu zwei Sekunden auf das vorige. Unbeantwortete Wiederholungen werden von 5 auf 30 Sekunden gestreckt.

## Beobachtete Spielkontexte

Für gemeinsam genutzte Lade- und Schließereignisse der Grafik-DLL siehe den [Renderer-Vertrag](#renderer-module-lifecycle).

Die optionale [Mod-Beobachtung](Mod_Observation.md) bietet eine versionierte Ereignisabfrage für Spielkontexte, Moddateien und Artefakte. Native Plugins können zusätzlich [Pre/Post-Callbacks](Mod_Observation.md#kontext-callbacks) abonnieren. Beide Wege verwenden die vorhandenen Kontext-Hooks desselben Besitzers.
