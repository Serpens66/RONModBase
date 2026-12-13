#include <windows.h>
#include "RoNFixes/camera_zoom.h"
#include "RoNFixes/feature_status.h"
#include "RoNFixes/dialog_ui.h"
#include "RoNFixes/game_language.h"
#include "RoNFixes/mod_events.h"
#include "RoNFixes/native_hooks.h"
#include "RoNFixes/setting_widgets.h"
#include "RoNFixes/settings_ui.h"
#include "RoNFixes/shared_fixes.h"
#include <iostream>
#include <atomic>
#include <string_view>
#include <thread>

extern "C" BOOL RoNFixesExample_HasFartherZoom(HMODULE ronfixes);
extern "C" DWORD WINAPI RoNFixesFixtureMarker() { return 0x46585231; }
extern "C" __declspec(naked) DWORD WINAPI RoNFixesFixtureTarget() { __asm { mov eax, 7 } __asm { ret } }
static unsigned trace{};
extern "C" void WINAPI RoNFixesFixtureRecord(unsigned digit) { trace = trace * 10 + digit; }

static bool expect_hook_ownership(HMODULE probe, std::string_view owner, bool installed) {
    const auto query_hooks = reinterpret_cast<RONModBaseQueryNativeHooksV1Fn>(
        GetProcAddress(probe, RONMODBASE_QUERY_NATIVE_HOOKS_V1_EXPORT));
    const auto check_hooks = reinterpret_cast<RONModBaseCheckNativeHooksV1Fn>(
        GetProcAddress(probe, RONMODBASE_CHECK_NATIVE_HOOKS_V1_EXPORT));
    const auto image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto rva = reinterpret_cast<std::uintptr_t>(&RoNFixesFixtureTarget) - image;
    std::uint32_t count = 99, conflicts = 99;
    RONModBaseNativeHookV1 entry{};
    if (!query_hooks || !check_hooks || check_hooks(&conflicts) != RONMODBASE_HOOK_OK || conflicts != 0) return false;
    if (!installed)
        return query_hooks(image, rva, 1, &entry, sizeof(entry), 1, &count) == RONMODBASE_HOOK_NO_MATCH && count == 0;
    return query_hooks(image, rva, 1, nullptr, sizeof(entry), 0, &count) == RONMODBASE_HOOK_BUFFER_TOO_SMALL && count == 1
        && query_hooks(image, rva, 1, &entry, sizeof(entry), 1, &count) == RONMODBASE_HOOK_OK && count == 1
        && entry.image == image && entry.rva == rva && entry.validated_length == 6 &&
           entry.displaced_length == 5 && entry.flags == 0 && entry.owner == owner
        && query_hooks(image, rva + 6, 1, &entry, sizeof(entry), 1, &count) == RONMODBASE_HOOK_NO_MATCH && count == 0;
}

static RoNFixesQueryFeatureV1Fn resolve_query(HMODULE module) {
    return module ? reinterpret_cast<RoNFixesQueryFeatureV1Fn>(
        GetProcAddress(module, RONFIXES_QUERY_FEATURE_V1_EXPORT)) : nullptr;
}

static bool expect_status(RoNFixesQueryFeatureV1Fn query, std::string_view id, uint32_t expected) {
    const auto actual = query(id.data(), static_cast<uint32_t>(id.size()));
    if (actual == expected) return true;
    std::cerr << "Unexpected feature status for " << id << ": " << actual
        << " (expected " << expected << ")\n";
    return false;
}

static bool widget_round_trip(const RONModBaseSettingWidgetsV1& widgets) {
    const auto host = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_CONTROLPARENT, L"STATIC", L"",
        WS_POPUP, 0, 0, 240, 100, nullptr, nullptr, nullptr, nullptr);
    if (!host) return false;
    const RECT bounds{10, 10, 230, 36};
    RONModBaseSettingWidgetConfigV1 field{sizeof(field), RMB_WIDGET_SLIDER_NUMBER,
        {sizeof(RONModBaseSettingConstraintV1), RMB_SETTING_INTEGER, 0, 10, 2}, 6, nullptr, L'.'};
    const auto input = widgets.create(host, 100, &bounds, &field);
    int64_t value{};
    const auto ok = input && widgets.get_value(input, &value) && value == 6 &&
        widgets.set_value(input, 8) && !widgets.set_value(input, 11) &&
        widgets.get_value(input, &value) && value == 8;
    DestroyWindow(host);
    return ok;
}

static int before_bootstrap(const wchar_t* probe_path) {
    if (RoNFixesExample_HasFartherZoom(nullptr)
        || RoNFixesExample_HasFartherZoom(GetModuleHandleW(L"kernel32.dll"))) return 22;
    const auto probe = LoadLibraryW(probe_path);
    const auto query = resolve_query(probe);
    if (!query) return 23;
    const auto initialized = reinterpret_cast<DWORD (WINAPI*)(void*)>(GetProcAddress(probe, "RoNFixesInitialize"));
    const auto observe = reinterpret_cast<RoNFixesReadModEventV1Fn>(
        GetProcAddress(probe, RONFIXES_READ_MOD_EVENT_V1_EXPORT));
    const auto camera = reinterpret_cast<RoNFixesRequestCameraZoomV1Fn>(
        GetProcAddress(probe, RONFIXES_REQUEST_CAMERA_ZOOM_V1_EXPORT));
    const auto camera_request = reinterpret_cast<RoNModBaseRequestCameraZoomOutLimitV1Fn>(
        GetProcAddress(probe, RONMODBASE_REQUEST_CAMERA_ZOOM_OUT_LIMIT_V1_EXPORT));
    const auto camera_query = reinterpret_cast<RoNModBaseQueryCameraZoomOutLimitV1Fn>(
        GetProcAddress(probe, RONMODBASE_QUERY_CAMERA_ZOOM_OUT_LIMIT_V1_EXPORT));
    const auto shared_fix = reinterpret_cast<RONModBaseRequestSharedFixV1Fn>(
        GetProcAddress(probe, RONMODBASE_REQUEST_SHARED_FIX_V1_EXPORT));
    const auto territory = reinterpret_cast<RONModBaseRequestTerritoryBudgetV1Fn>(
        GetProcAddress(probe, RONMODBASE_REQUEST_TERRITORY_BUDGET_V1_EXPORT));
    const auto game_language = reinterpret_cast<RoNModBaseGetGameLanguageV1Fn>(
        GetProcAddress(probe, RONMODBASE_GET_GAME_LANGUAGE_V1_EXPORT));
    const auto theme = reinterpret_cast<RONModBaseGetDialogStyleV1Fn>(
        GetProcAddress(probe, RONMODBASE_GET_DIALOG_STYLE_V1_EXPORT));
    RONModBaseLoadedPluginSettingsV1 plugin{};
    plugin.size = sizeof(plugin);
    const auto plugin_settings = reinterpret_cast<RONModBaseGetLoadedPluginSettingsV1Fn>(
        GetProcAddress(probe, RONMODBASE_GET_LOADED_PLUGIN_SETTINGS_V1_EXPORT));
    const auto* style = theme ? theme() : nullptr;
    const auto get_widgets = reinterpret_cast<RONModBaseGetSettingWidgetsV1Fn>(
        GetProcAddress(probe, RONMODBASE_GET_SETTING_WIDGETS_V1_EXPORT));
    const auto* widgets = get_widgets ? get_widgets() : nullptr;
    RoNFixesModEventV1 event{};
    const auto hook_list = reinterpret_cast<RONModBaseQueryNativeHooksV1Fn>(
        GetProcAddress(probe, RONMODBASE_QUERY_NATIVE_HOOKS_V1_EXPORT));
    const auto check_hooks = reinterpret_cast<RONModBaseCheckNativeHooksV1Fn>(
        GetProcAddress(probe, RONMODBASE_CHECK_NATIVE_HOOKS_V1_EXPORT));
    const auto image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    RONModBaseNativeHookV1 hook{};
    std::uint32_t untouched = 99;
    const bool ready_contract = observe && observe(0, &event, sizeof(event)) == RF_MOD_EVENT_UNAVAILABLE
        && game_language && game_language() == nullptr
        && style && style->size == sizeof(*style) && style->initialize && style->style_control &&
            style->handle_message && style->notice
        && widgets && widgets->size == sizeof(*widgets) && widgets->create && widgets->get_value &&
            widgets->set_value && widget_round_trip(*widgets)
        && plugin_settings && plugin_settings(0, &plugin) == 0
        && hook_list && hook_list(image, 0, 1, &hook, sizeof(hook), 1, &untouched) == RONMODBASE_HOOK_NOT_READY
        && check_hooks && check_hooks(&untouched) == RONMODBASE_HOOK_NOT_READY && untouched == 99
        && expect_status(query, "farther_zoom", RF_FEATURE_NOT_READY)
        && camera && camera(1) == RF_FEATURE_NOT_READY && camera(0) == RF_FEATURE_INVALID_ARGUMENT
        && camera_request && camera_request(2) == RONMODBASE_CAMERA_ZOOM_NOT_READY
        && camera_request(0) == RONMODBASE_CAMERA_ZOOM_INVALID_ARGUMENT
        && camera_query && camera_query(&untouched) == RONMODBASE_CAMERA_ZOOM_NOT_READY && untouched == 99
        && camera_query(nullptr) == RONMODBASE_CAMERA_ZOOM_INVALID_ARGUMENT
        && shared_fix && shared_fix(RONMODBASE_FIX_UNSIGNED_COMMAND_UID) == RONMODBASE_HOOK_GROUP_UNAVAILABLE
        && shared_fix(0) == RONMODBASE_HOOK_GROUP_REFUSED
        && territory && territory(2048, &untouched) == RONMODBASE_HOOK_GROUP_UNAVAILABLE && untouched == 99
        && !RoNFixesExample_HasFartherZoom(probe)
        && initialized && initialized(nullptr) == 10
        && expect_status(query, "farther_zoom", RF_FEATURE_NOT_READY);
    FreeLibrary(probe);
    return ready_contract ? 0 : 24;
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 3 && std::wstring_view(argv[1]) == L"--api-before-bootstrap") return before_bootstrap(argv[2]);
    std::wstring_view scenario = argc == 5 ? argv[4] : L"";
    if (scenario == L"--context-plugins") {
        const auto probe = GetModuleHandleW(L"RoNFixesProbe.dll");
        return RoNFixesFixtureTarget() == 77 && trace == 1243 && expect_hook_ownership(probe, "ronmodbase", true) ? 0 : 31;
    }
    if (scenario == L"--native-plugin" || scenario == L"--native-hook-plugin") {
        const auto with_hook = scenario == L"--native-hook-plugin";
        const auto module = GetModuleHandleW(with_hook ? L"fixture_hook.dll" : L"fixture_plugin.dll");
        const auto phase = module ? reinterpret_cast<LONG (WINAPI*)()>(
            GetProcAddress(module, "RoNFixesFixturePluginStage")) : nullptr;
        if (!phase || phase() != 2 || RoNFixesFixtureTarget() != (with_hook ? 88 : 7)) return 27;
        if (with_hook) {
            const auto late = reinterpret_cast<std::uint32_t (WINAPI*)()>(GetProcAddress(module, "RoNFixesFixtureLateCheck"));
            const auto probe = GetModuleHandleW(L"RoNFixesProbe.dll");
            const auto list = reinterpret_cast<RONModBaseQueryNativeHooksV1Fn>(
                GetProcAddress(probe, RONMODBASE_QUERY_NATIVE_HOOKS_V1_EXPORT));
            if (!late || !list) return 30;
            std::atomic<bool> observed{}, failed{};
            std::jthread reader([&](std::stop_token stop) {
                do {
                    RONModBaseNativeHookV1 entry{};
                    std::uint32_t count{};
                    const auto status = list(reinterpret_cast<std::uintptr_t>(module), 0, UINT32_MAX,
                                             &entry, sizeof(entry), 1, &count);
                    if (!(status == RONMODBASE_HOOK_NO_MATCH && count == 0) &&
                        !(status == RONMODBASE_HOOK_OK && count == 1 && entry.flags == RONMODBASE_HOOK_LATE &&
                          std::string_view(entry.owner) == "fixture_hook"))
                        failed.store(true);
                    observed.store(true);
                    std::this_thread::yield();
                } while (!stop.stop_requested());
            });
            while (!observed.load()) std::this_thread::yield();
            const auto status = late();
            reader.request_stop();
            reader.join();
            return status == 0 && !failed.load() && expect_hook_ownership(probe, "fixture_hook", true) ? 0 : 30;
        }
        const auto query = resolve_query(GetModuleHandleW(L"RoNFixesProbe.dll"));
        return query && expect_status(query, "fixture_plugin", RF_FEATURE_ACTIVE)
            && expect_status(query, "fixture_option", RF_FEATURE_ACTIVE) ? 0 : 28;
    }
    const bool native_settings = scenario == L"--native-settings";
    const bool all_off = scenario == L"--all-off" || native_settings;
    const bool search_bundle = scenario == L"--search-bundle";
    if ((!all_off && !search_bundle && argc != 4) || std::wstring_view(argv[1]) != L"space argument"
        || std::wstring_view(argv[2]) != L"quote\"argument" || std::wstring_view(argv[3]) != L"trailing\\") return 20;

    const auto value = RoNFixesFixtureTarget();
    std::cout << "Fixture: entry reached after bootstrap; hooked result=" << value << "\n";
    if (value != (all_off ? 7 : 77)) return 21;

    const auto probe = GetModuleHandleW(L"RoNFixesProbe.dll");
    const auto query = resolve_query(probe);
    if (!query) return 23;
    if (!expect_hook_ownership(probe, "ronmodbase", !all_off)) return 30;
    if (native_settings) {
        const auto list = reinterpret_cast<RONModBaseGetLoadedPluginSettingsV1Fn>(
            GetProcAddress(probe, RONMODBASE_GET_LOADED_PLUGIN_SETTINGS_V1_EXPORT));
        RONModBaseLoadedPluginSettingsV1 entry{sizeof(entry), nullptr, nullptr};
        if (!list || list(0, &entry) != 1 || !entry.plugin_id ||
            std::string_view(entry.plugin_id) != "settings_example" || !entry.editor ||
            entry.editor->size != sizeof(*entry.editor) || !entry.editor->mount ||
            !entry.editor->collect || list(1, &entry) != 0) return 29;
    }
    const auto zoom = all_off || search_bundle ? RF_FEATURE_OFF : RF_FEATURE_ACTIVE;
    const auto camera = reinterpret_cast<RoNFixesRequestCameraZoomV1Fn>(
        GetProcAddress(probe, RONFIXES_REQUEST_CAMERA_ZOOM_V1_EXPORT));
    if (!camera || camera(1) != zoom || camera(2) != RF_FEATURE_INVALID_ARGUMENT) return 26;
    const auto unavailable = all_off ? RF_FEATURE_OFF : RF_FEATURE_UNAVAILABLE;
    const char id[]{'f', 'a', 'r', 't', 'h', 'e', 'r', '_', 'z', 'o', 'o', 'm'};
    constexpr char invalid_id[]{'\0'};
    constexpr char oversized_id[RONFIXES_FEATURE_ID_MAX_BYTES + 1]{};
    if (!expect_status(query, {id, sizeof(id)}, zoom)
        || !expect_status(query, "setupwin_save_load", RF_FEATURE_OFF)
        || !expect_status(query, "game_restart", search_bundle ? RF_FEATURE_OFF : unavailable)
        || !expect_status(query, "multiplayer_tick_wrap", unavailable)
        || !expect_status(query, "multiplayer_search_recovery", search_bundle ? RF_FEATURE_ACTIVE : RF_FEATURE_OFF)
        || !expect_status(query, "multiplayer_search_failure", search_bundle ? RF_FEATURE_ACTIVE_VIA_BUNDLE : RF_FEATURE_OFF)
        || !expect_status(query, "no_such_feature", RF_FEATURE_UNKNOWN)
        || !expect_status(query, {invalid_id, sizeof(invalid_id)}, RF_FEATURE_INVALID_ARGUMENT)
        || query(nullptr, 1) != RF_FEATURE_INVALID_ARGUMENT
        || query(id, 0) != RF_FEATURE_INVALID_ARGUMENT
        || query(oversized_id, sizeof(oversized_id)) != RF_FEATURE_INVALID_ARGUMENT
        || bool(RoNFixesExample_HasFartherZoom(probe)) != (zoom == RF_FEATURE_ACTIVE)) return 25;
    return 0;
}
