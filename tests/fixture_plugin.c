#include <windows.h>
#include <RoNFixes/plugins.h>
#include <RoNFixes/feature_status.h>
#include <RoNFixes/native_hooks.h>
#include <string.h>

#pragma comment(linker, "/EXPORT:RoNFixesGetPluginV1=_RoNFixesGetPluginV1@0")
#pragma comment(linker, "/EXPORT:RoNFixesFixturePluginStage=_RoNFixesFixturePluginStage@0")

static LONG phase;
#ifndef RF_FIXTURE_HOOK_PLUGIN
#pragma comment(linker, "/EXPORT:RoNFixesGetPluginNetworkModeV1=_RoNFixesGetPluginNetworkModeV1@4")
static uint32_t feature_selected;
static const char* const features[] = { "fixture_option", "fixture_bundle_option", "fixture_local", NULL };

uint32_t __stdcall RoNFixesGetPluginNetworkModeV1(const char* id) {
    return strcmp(id, "fixture_local") == 0 ? RF_NETWORK_LOCAL : RF_NETWORK_REQUIRED;
}

static uint32_t __stdcall feature_status(const char* id) {
    if (!id) return RF_FEATURE_UNKNOWN;
    if (strcmp(id, "fixture_option") == 0) return feature_selected ? RF_FEATURE_ACTIVE : RF_FEATURE_OFF;
    if (strcmp(id, "fixture_bundle_option") == 0)
        return feature_selected ? RF_FEATURE_ACTIVE_VIA_BUNDLE : RF_FEATURE_OFF;
    return strcmp(id, "fixture_local") == 0 ? RF_FEATURE_ACTIVE : RF_FEATURE_UNKNOWN;
}
#endif

#ifdef RF_FIXTURE_HOOK_PLUGIN
#pragma comment(linker, "/EXPORT:RoNFixesFixtureLateCheck=_RoNFixesFixtureLateCheck@0")
typedef DWORD (WINAPI *Target)(void);
static void* original;
static void* late_original;
static Target fixture_target;
static wchar_t rollback_log[1024];
static RoNFixesPluginHostV1 late_host;
static DWORD WINAPI destination(void) { return ((Target)original)() + 81; }
static DWORD WINAPI late_destination(void) { return ((Target)late_original)() + 90; }
static __declspec(naked) DWORD WINAPI late_target(void) { __asm { mov eax, 7 } __asm { ret } }

uint32_t __stdcall RoNFixesFixtureLateCheck(void) {
    HMODULE own = GetModuleHandleW(L"fixture_hook.dll");
    HMODULE probe = GetModuleHandleW(L"RoNFixesProbe.dll");
    HMODULE main = GetModuleHandleW(NULL);
    RONModBaseQueryNativeHooksV1Fn query = (RONModBaseQueryNativeHooksV1Fn)
        GetProcAddress(probe, RONMODBASE_QUERY_NATIVE_HOOKS_V1_EXPORT);
    if (!own || !query) return 1;
    uint8_t bytes[] = {0xb8, 8, 0, 0, 0, 0xc3};
    RoNFixesHookV1 hook = {sizeof(hook), own, (uint32_t)((uintptr_t)late_target - (uintptr_t)own),
        "late_target", "fixture_hook", bytes, sizeof(bytes), RF_HOOK_INLINE, (void*)late_destination, &late_original};
    RONModBaseNativeHookV1 entry;
    uint32_t count;
    if (!late_host.remove_late_hook_group(late_host.context, main) ||
        !late_host.install_late_hook_group(late_host.context, &hook, 1) || late_original ||
        query((uintptr_t)own, hook.rva, 1, &entry, sizeof(entry), 1, &count) != RONMODBASE_HOOK_NO_MATCH ||
        fixture_target() != 88) return 2;
    bytes[1] = 7;
    for (unsigned repeat = 0; repeat < 2; ++repeat) {
        if (late_host.install_late_hook_group(late_host.context, &hook, 1) || !late_original || late_target() != 97 ||
            query((uintptr_t)own, hook.rva, 1, &entry, sizeof(entry), 1, &count) != RONMODBASE_HOOK_OK ||
            count != 1 || entry.flags != RONMODBASE_HOOK_LATE || strcmp(entry.owner, "fixture_hook") ||
            late_host.remove_late_hook_group(late_host.context, own) || late_original || late_target() != 7 ||
            query((uintptr_t)own, hook.rva, 1, &entry, sizeof(entry), 1, &count) != RONMODBASE_HOOK_NO_MATCH ||
            !late_host.remove_late_hook_group(late_host.context, own)) return 3;
    }
    return 0;
}
#endif

static uint32_t __stdcall prepare(const RoNFixesPluginHostV1* host) {
    if (!host || host->size != sizeof(*host) || !host->game_exe || !host->profile)
        return ERROR_INVALID_PARAMETER;
    if (InterlockedCompareExchange(&phase, 1, 0) != 0) return ERROR_INVALID_STATE;
#ifdef RF_FIXTURE_HOOK_PLUGIN
    HMODULE image = GetModuleHandleW(NULL);
    FARPROC target = GetProcAddress(image, "RoNFixesFixtureTarget");
    if (!target || !host->submit_hook) return ERROR_INVALID_PARAMETER;
    fixture_target = (Target)target;
    if (wcsstr(host->profile, L"plugin-rollback.ini"))
        wcscpy_s(rollback_log, sizeof(rollback_log) / sizeof(*rollback_log), host->log_path);
    uint8_t bytes[] = {0xb8, 0x07, 0, 0, 0, 0xc3};
    if (wcsstr(host->profile, L"plugin-bytes.ini")) bytes[1] = 8;
    const RoNFixesHookV1 hook = {
        sizeof(RoNFixesHookV1), image, (uint32_t)((uintptr_t)target - (uintptr_t)image),
        "external_fixture_target", "fixture_hook", bytes, sizeof(bytes), RF_HOOK_INLINE,
        (void*)destination, &original
    };
    return host->submit_hook(host->context, &hook);
#else
    feature_selected = host->feature_enabled(host->context, "fixture_option");
    RoNFixesNetworkedPluginV1 entry;
    if (!host->networked_plugin(host->context, 0, &entry) ||
        strcmp(entry.id, "fixture_plugin") != 0 ||
        strcmp(entry.configuration, feature_selected ? "fixture_option\nengine:simulation_sdk=3\n" :
            "engine:simulation_sdk=3\n") != 0 ||
        host->networked_plugin(host->context, 1, &entry))
        return ERROR_INVALID_STATE;
    return 0;
#endif
}

static uint32_t __stdcall start(const RoNFixesPluginHostV1* host) {
#ifdef RF_FIXTURE_HOOK_PLUGIN
    late_host = *host;
    if (!original || ((Target)original)() != 7) return ERROR_INVALID_STATE;
    if (*rollback_log) return ERROR_CANCELLED;
#else
    RoNFixesNetworkedPluginV1 entry;
    if (!host->networked_plugin(host->context, 0, &entry) ||
        strcmp(entry.id, "fixture_plugin") != 0 ||
        strcmp(entry.configuration, feature_selected ?
            "fixture_bundle_option\nfixture_option\nengine:simulation_sdk=3\n" :
            "engine:simulation_sdk=3\n") != 0 ||
        host->networked_plugin(host->context, 1, &entry))
        return ERROR_INVALID_STATE;
#endif
    return InterlockedCompareExchange(&phase, 2, 1) == 1 ? 0 : ERROR_INVALID_STATE;
}

#ifdef RF_FIXTURE_HOOK_PLUGIN
static void __stdcall abort_fixture(void) {
    if (!*rollback_log || original || fixture_target() != 7) return;
    HANDLE log = CreateFileW(rollback_log, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (log == INVALID_HANDLE_VALUE) return;
    const char evidence[] = "Fixture: hook and trampoline restored before abort callback\r\n";
    DWORD written;
    WriteFile(log, evidence, sizeof(evidence) - 1, &written, NULL);
    CloseHandle(log);
}
#endif

const RoNFixesPluginV1* __stdcall RoNFixesGetPluginV1(void) {
    static const RoNFixesPluginV1 data = {
#ifdef RF_FIXTURE_HOOK_PLUGIN
        sizeof(RoNFixesPluginV1), "fixture_hook", "1.0.0", 0, NULL, NULL, prepare, start, NULL, abort_fixture
#else
        sizeof(RoNFixesPluginV1), "fixture_plugin", "1.0.0", 1, "farther_zoom", NULL, prepare, start, feature_status, NULL, features
#endif
    };
    return &data;
}

LONG __stdcall RoNFixesFixturePluginStage(void) {
    return InterlockedCompareExchange(&phase, 0, 0);
}
