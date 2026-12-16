#include <RoNFixes/feature_status.h>
#include <RoNFixes/plugins.h>
#include <RoNFixes/settings.h>
#include <string.h>

#pragma comment(linker, "/EXPORT:RoNFixesGetPluginV1=_RoNFixesGetPluginV1@0")
#pragma comment(linker, "/EXPORT:RoNModBaseApplyStartupSettingsV1=_RoNModBaseApplyStartupSettingsV1@8")
#pragma comment(linker, "/EXPORT:RoNFixesGetPluginNetworkModeV1=_RoNFixesGetPluginNetworkModeV1@4")

static const char feature[] = "new_worlds_ai_land_army_growth";
static const char* const features[] = {feature, NULL};
static uint32_t enabled;

uint32_t __stdcall RoNModBaseApplyStartupSettingsV1(const RONModBaseSettingV1* entries, uint32_t count) {
    return !entries || count != 1 || !entries[0].id || strcmp(entries[0].id, "memory_mb") != 0 ||
        entries[0].kind != RMB_SETTING_INTEGER || entries[0].value < 1500 || entries[0].value > 3900;
}

uint32_t __stdcall RoNFixesGetPluginNetworkModeV1(const char* id) {
    return id && strcmp(id, feature) == 0 ? RF_NETWORK_REQUIRED : RF_NETWORK_LOCAL;
}

static uint32_t __stdcall prepare(const RoNFixesPluginHostV1* host) {
    enabled = host->feature_enabled(host->context, feature);
    return 0;
}

static uint32_t __stdcall start(const RoNFixesPluginHostV1* host) { return !host; }

static uint32_t __stdcall status(const char* id) {
    if (!id || strcmp(id, feature) != 0) return RF_FEATURE_UNKNOWN;
    return enabled ? RF_FEATURE_ACTIVE : RF_FEATURE_OFF;
}

const RoNFixesPluginV1* __stdcall RoNFixesGetPluginV1(void) {
    static const RoNFixesPluginV1 plugin = {sizeof(plugin), "fixture_growth_settings", "1.0.0", RF_NETWORK_LOCAL,
        NULL, NULL, prepare, start, status, NULL, features};
    return &plugin;
}
