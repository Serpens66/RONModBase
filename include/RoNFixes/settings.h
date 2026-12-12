#ifndef RONMODBASE_SETTINGS_H
#define RONMODBASE_SETTINGS_H

#include <stdint.h>

#define RONMODBASE_STARTUP_SETTINGS_V1_EXPORT "RoNModBaseApplyStartupSettingsV1"
#define RONMODBASE_NORMALIZE_SETTING_V1_EXPORT "RoNModBaseNormalizeSettingV1"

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

typedef struct RONModBaseSettingConstraintV1 {
    uint32_t size;
    uint32_t kind;
    /* Decimal bounds and steps are in thousandths. Boolean ignores these fields. */
    int64_t minimum;
    int64_t maximum;
    int64_t step;
} RONModBaseSettingConstraintV1;

enum RONModBaseSettingNormalizationV1 {
    RMB_NORMALIZE_OK = 0,
    RMB_NORMALIZE_ADJUSTED = 1,
    RMB_NORMALIZE_RESTORED = 2,
    RMB_NORMALIZE_INVALID = 3
};

/* Call after editing finishes. Decimal input accepts '.' or ','. The step grid
   starts at minimum. Numeric input snaps to the nearest allowed value, with
   ties selecting the higher value. An unreadable value restores previous.
   The previous value must already be valid. The result is left untouched for
   invalid arguments. */
typedef uint32_t (__stdcall *RONModBaseNormalizeSettingV1Fn)(
    const RONModBaseSettingConstraintV1* constraint, const char* text, uint32_t length,
    int64_t previous, int64_t* value);

/* The host calls this before prepare. Entries and IDs are borrowed for
   this call. Copy the values you need. Return 0 to accept. Do not patch the
   game here. Export the undecorated name alongside RoNFixesGetPluginV1. */
typedef uint32_t (__stdcall *RONModBaseApplyStartupSettingsV1Fn)(
    const RONModBaseSettingV1* entries, uint32_t count);

#endif
