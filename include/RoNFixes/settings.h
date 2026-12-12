#ifndef RONMODBASE_SETTINGS_H
#define RONMODBASE_SETTINGS_H

#include <stdint.h>

#define RONMODBASE_STARTUP_SETTINGS_V1_EXPORT "RoNModBaseApplyStartupSettingsV1"

enum RONModBaseSettingKindV1 {
    RMB_SETTING_BOOLEAN = 1,
    RMB_SETTING_INTEGER = 2,
    RMB_SETTING_DECIMAL = 3
};

typedef struct RONModBaseSettingV1 {
    const char* id;
    uint32_t kind;
    /* Boolean is 0 or 1. Decimal is the value multiplied by 1000. */
    int64_t value;
} RONModBaseSettingV1;

/* The host calls this before prepare. Entries and IDs are borrowed for
   this call. Copy the values you need. Return 0 to accept. Do not patch the
   game here. Export the undecorated name alongside RoNFixesGetPluginV1. */
typedef uint32_t (__stdcall *RONModBaseApplyStartupSettingsV1Fn)(
    const RONModBaseSettingV1* entries, uint32_t count);

#endif
