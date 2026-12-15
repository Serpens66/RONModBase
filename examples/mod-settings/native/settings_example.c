#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <RoNFixes/dialog_ui.h>
#include <RoNFixes/feature_status.h>
#include <RoNFixes/game_language.h>
#include <RoNFixes/plugins.h>
#include <RoNFixes/settings.h>
#include <RoNFixes/settings_ui.h>

#pragma comment(linker, "/EXPORT:RoNFixesGetPluginV1=_RoNFixesGetPluginV1@0")
#pragma comment(linker, "/EXPORT:RoNModBaseApplyStartupSettingsV1=_RoNModBaseApplyStartupSettingsV1@8")
#pragma comment(linker, "/EXPORT:RoNModBaseGetSettingsEditorV1=_RoNModBaseGetSettingsEditorV1@0")
#pragma comment(linker, "/EXPORT:RoNFixesGetPluginNetworkModeV1=_RoNFixesGetPluginNetworkModeV1@4")
#pragma comment(lib, "User32.lib")
#pragma comment(lib, "Gdi32.lib")

static int64_t startup_value;
static BOOL settings_applied;
static uint32_t shared_feature_status;
static const char shared_feature[] = "settings_example_shared";
static const char* const features[] = {shared_feature, NULL};
static const char option_id[] = "startup_value";
static const int edit_id = 100;

uint32_t __stdcall RoNModBaseApplyStartupSettingsV1(const RONModBaseSettingV1* entries, uint32_t count) {
    if (!entries || count != 1 || !entries[0].id || strcmp(entries[0].id, option_id) != 0 ||
        entries[0].kind != RMB_SETTING_INTEGER || entries[0].value < 1 || entries[0].value > 60)
        return ERROR_INVALID_DATA;

    // The host owns the input array. Keep only the validated number.
    startup_value = entries[0].value;
    settings_applied = TRUE;
    return ERROR_SUCCESS;
}

static const wchar_t* option_caption(const char* language) {
    if (strcmp(language, "de") == 0) return L"Wert für das Startprotokoll";
    if (strcmp(language, "fr") == 0) return L"Valeur du journal de démarrage";
    if (strcmp(language, "it") == 0) return L"Valore per il registro di avvio";
    if (strcmp(language, "es") == 0) return L"Valor para el registro de inicio";
    return L"Value for the launch log";
}

static void style(HWND child) {
    const HMODULE base = GetModuleHandleW(L"RONModBase.dll");
    const RONModBaseGetDialogStyleV1Fn getter = base ? (RONModBaseGetDialogStyleV1Fn)
        GetProcAddress(base, RONMODBASE_GET_DIALOG_STYLE_V1_EXPORT) : NULL;
    const RONModBaseDialogStyleV1* theme = getter ? getter() : NULL;
    SendMessageW(child, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
    if (theme && theme->size == sizeof(*theme)) theme->style_control(child);
}

static uint32_t __stdcall mount_editor(HWND panel, const RONModBaseSettingsSessionV1* session) {
    RONModBaseSettingV1 current;
    RONModBaseSettingConstraintV1 limit = {sizeof(limit), 0, 0, 0, 0};
    RECT area;
    wchar_t range[64];
    if (!session || session->size != sizeof(*session) ||
        !session->read_value(session->context, option_id, &current) ||
        !session->read_constraint(session->context, option_id, &limit) ||
        !GetClientRect(panel, &area)) return ERROR_INVALID_DATA;
    if (swprintf_s(range, _countof(range), L"%lld–%lld", (long long)limit.minimum, (long long)limit.maximum) < 0)
        return ERROR_INVALID_DATA;
    const HMODULE base = GetModuleHandleW(L"RONModBase.dll");
    const RoNModBaseGetGameLanguageV1Fn get_language = base ? (RoNModBaseGetGameLanguageV1Fn)
        GetProcAddress(base, RONMODBASE_GET_GAME_LANGUAGE_V1_EXPORT) : NULL;
    const char* language = get_language ? get_language() : NULL;
    const HWND label = CreateWindowExW(0, L"STATIC", option_caption(language ? language : session->language),
        WS_CHILD | WS_VISIBLE, 12, 12, area.right - 24, 24, panel, NULL, NULL, NULL);
    const HWND number = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 12, 44, 104, 28,
        panel, (HMENU)(INT_PTR)edit_id, NULL, NULL);
    const HWND hint = CreateWindowExW(0, L"STATIC", range, WS_CHILD | WS_VISIBLE,
        128, 48, 100, 24, panel, NULL, NULL, NULL);
    if (!label || !number || !hint) return ERROR_NOT_ENOUGH_MEMORY;
    style(label);
    style(number);
    style(hint);
    SendMessageW(number, EM_SETLIMITTEXT, 48, 0);
    SetDlgItemInt(panel, edit_id, (UINT)current.value, FALSE);
    return ERROR_SUCCESS;
}

static uint32_t __stdcall collect_editor(HWND panel, const RONModBaseSettingsSessionV1* session) {
    const HMODULE base = GetModuleHandleW(L"RONModBase.dll");
    const RONModBaseNormalizeSettingV1Fn normalize = base ? (RONModBaseNormalizeSettingV1Fn)
        GetProcAddress(base, RONMODBASE_NORMALIZE_SETTING_V1_EXPORT) : NULL;
    RONModBaseSettingV1 current;
    RONModBaseSettingConstraintV1 limit = {sizeof(limit), 0, 0, 0, 0};
    wchar_t input[64] = {0};
    char text[192];
    int64_t value;
    if (!session || session->size != sizeof(*session) || !normalize ||
        !session->read_value(session->context, option_id, &current) ||
        !session->read_constraint(session->context, option_id, &limit)) return ERROR_INVALID_DATA;
    GetDlgItemTextW(panel, edit_id, input, _countof(input));
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, input, -1,
        text, sizeof(text), NULL, NULL);
    if (size <= 0 || normalize(&limit, text, (uint32_t)(size - 1), current.value, &value) == RMB_NORMALIZE_INVALID ||
        !session->write_value(session->context, option_id, value)) return ERROR_INVALID_DATA;
    SetDlgItemInt(panel, edit_id, (UINT)value, FALSE);
    return ERROR_SUCCESS;
}

const RONModBaseSettingsEditorV1* __stdcall RoNModBaseGetSettingsEditorV1(void) {
    static const RONModBaseSettingsEditorV1 editor = {sizeof(editor), mount_editor, collect_editor};
    return &editor;
}

static uint32_t __stdcall prepare(const RoNFixesPluginHostV1* host) {
    if (!host || host->size != sizeof(*host) || !host->log_path || !settings_applied)
        return ERROR_INVALID_DATA;
    shared_feature_status = host->feature_enabled(host->context, shared_feature) ? RF_FEATURE_ACTIVE : RF_FEATURE_OFF;
    return ERROR_SUCCESS;
}

static uint32_t __stdcall start(const RoNFixesPluginHostV1* host) {
    char message[96];
    const int size = sprintf_s(message, sizeof(message), "SETTINGS_EXAMPLE startup_value=%lld\r\n",
                               (long long)startup_value);
    if (size <= 0) return ERROR_INVALID_DATA;
    HANDLE log = CreateFileW(host->log_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (log == INVALID_HANDLE_VALUE) return GetLastError();
    DWORD written = 0;
    const BOOL success = WriteFile(log, message, (DWORD)size, &written, NULL);
    CloseHandle(log);
    return success && written == (DWORD)size ? ERROR_SUCCESS : ERROR_WRITE_FAULT;
}

uint32_t __stdcall RoNFixesGetPluginNetworkModeV1(const char* id) {
    return id && strcmp(id, shared_feature) == 0 ? RF_NETWORK_REQUIRED : RF_NETWORK_LOCAL;
}

static uint32_t __stdcall feature_status(const char* id) {
    return id && strcmp(id, shared_feature) == 0 ? shared_feature_status : RF_FEATURE_UNKNOWN;
}

const RoNFixesPluginV1* __stdcall RoNFixesGetPluginV1(void) {
    static const RoNFixesPluginV1 plugin = {
        sizeof(RoNFixesPluginV1), "settings_example", "1.0.0", 0, NULL, NULL,
        prepare, start, feature_status, NULL, features
    };
    return &plugin;
}
