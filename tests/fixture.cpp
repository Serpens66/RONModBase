#include <windows.h>
#include "RoNFixes/camera_zoom.h"
#include "RoNFixes/feature_status.h"
#include "RoNFixes/dialog_ui.h"
#include "RoNFixes/game_language.h"
#include "RoNFixes/mod_events.h"
#include "RoNFixes/setting_widgets.h"
#include "RoNFixes/settings_ui.h"
#include <iostream>
#include <string_view>

extern "C" BOOL RoNFixesExample_HasFartherZoom(HMODULE ronfixes);
extern "C" DWORD WINAPI RoNFixesFixtureMarker() { return 0x46585231; }
extern "C" __declspec(naked) DWORD WINAPI RoNFixesFixtureTarget() { __asm { mov eax, 7 } __asm { ret } }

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
    const bool ready_contract = observe && observe(0, &event, sizeof(event)) == RF_MOD_EVENT_UNAVAILABLE
        && game_language && game_language() == nullptr
        && style && style->size == sizeof(*style) && style->initialize && style->style_control &&
            style->handle_message && style->notice
        && widgets && widgets->size == sizeof(*widgets) && widgets->create && widgets->get_value &&
            widgets->set_value && widget_round_trip(*widgets)
        && plugin_settings && plugin_settings(0, &plugin) == 0
        && expect_status(query, "farther_zoom", RF_FEATURE_NOT_READY)
        && camera && camera(1) == RF_FEATURE_NOT_READY && camera(0) == RF_FEATURE_INVALID_ARGUMENT
        && !RoNFixesExample_HasFartherZoom(probe)
        && initialized && initialized(nullptr) == 10
        && expect_status(query, "farther_zoom", RF_FEATURE_NOT_READY);
    FreeLibrary(probe);
    return ready_contract ? 0 : 24;
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 3 && std::wstring_view(argv[1]) == L"--api-before-bootstrap") return before_bootstrap(argv[2]);
    std::wstring_view scenario = argc == 5 ? argv[4] : L"";
    if (scenario == L"--native-plugin" || scenario == L"--native-hook-plugin") {
        const auto with_hook = scenario == L"--native-hook-plugin";
        const auto module = GetModuleHandleW(with_hook ? L"fixture_hook.dll" : L"fixture_plugin.dll");
        const auto phase = module ? reinterpret_cast<LONG (WINAPI*)()>(
            GetProcAddress(module, "RoNFixesFixturePluginStage")) : nullptr;
        if (!phase || phase() != 2 || RoNFixesFixtureTarget() != (with_hook ? 88 : 7)) return 27;
        if (with_hook) return 0;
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
