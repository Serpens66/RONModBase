#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <RoNFixes/plugins.h>
#include <RoNFixes/settings.h>

#pragma comment(linker, "/EXPORT:RoNFixesGetPluginV1=_RoNFixesGetPluginV1@0")
#pragma comment(linker, "/EXPORT:RoNModBaseApplyStartupSettingsV1=_RoNModBaseApplyStartupSettingsV1@8")

static int64_t startup_value;
static BOOL settings_applied;

uint32_t __stdcall RoNModBaseApplyStartupSettingsV1(const RONModBaseSettingV1* entries, uint32_t count) {
    if (!entries || count != 1 || !entries[0].id || strcmp(entries[0].id, "startup_value") != 0 ||
        entries[0].kind != RMB_SETTING_INTEGER || entries[0].value < 1 || entries[0].value > 60)
        return ERROR_INVALID_DATA;

    // The host owns the input array. Keep only the validated number.
    startup_value = entries[0].value;
    settings_applied = TRUE;
    return ERROR_SUCCESS;
}

static uint32_t __stdcall prepare(const RoNFixesPluginHostV1* host) {
    if (!host || host->size != sizeof(*host) || !host->log_path || !settings_applied)
        return ERROR_INVALID_DATA;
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

const RoNFixesPluginV1* __stdcall RoNFixesGetPluginV1(void) {
    static const RoNFixesPluginV1 plugin = {
        sizeof(RoNFixesPluginV1), "settings_example", "1.0.0", 0, NULL, NULL,
        prepare, start, NULL, NULL, NULL
    };
    return &plugin;
}
