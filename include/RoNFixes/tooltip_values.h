#ifndef RONMODBASE_TOOLTIP_VALUES_H
#define RONMODBASE_TOOLTIP_VALUES_H

#include <stddef.h>
#include <stdint.h>

#define RONMODBASE_REGISTER_TOOLTIP_VALUE_V1_EXPORT "RoNModBaseRegisterTooltipValueV1"
#define RONMODBASE_TOOLTIP_VALUE_MAX_TEXT 128

enum RONModBaseTooltipValueKind {
    RONMODBASE_TOOLTIP_VALUE_NUMBER = 0,
    RONMODBASE_TOOLTIP_VALUE_STRING = 1
};

enum RONModBaseTooltipValueStatus {
    RONMODBASE_TOOLTIP_VALUE_REGISTERED = 0,
    RONMODBASE_TOOLTIP_VALUE_UNCHANGED = 1,
    RONMODBASE_TOOLTIP_VALUE_UPDATED = 2,
    RONMODBASE_TOOLTIP_VALUE_CONFLICT = 3,
    RONMODBASE_TOOLTIP_VALUE_REPLACED = 4,
    RONMODBASE_TOOLTIP_VALUE_INVALID_ARGUMENT = 5,
    RONMODBASE_TOOLTIP_VALUE_UNAVAILABLE = 6
};

typedef struct RONModBaseTooltipValueEventV1 {
    uint32_t size;
    const wchar_t* help_key;
    uint32_t help_key_length;
    const char* language;
    uint32_t kind;
    uint32_t index;
} RONModBaseTooltipValueEventV1;

typedef struct RONModBaseTooltipValueOutputV1 {
    int32_t number;
    wchar_t text[RONMODBASE_TOOLTIP_VALUE_MAX_TEXT + 1];
} RONModBaseTooltipValueOutputV1;

/* The callback runs synchronously on the game thread while showing a matching
   tooltip. Its event and zero-initialized output are borrowed for this call.
   The key has an explicit length. The language is a terminated two-letter
   code (de, en, es, fr, it). Return nonzero with the requested field filled, or
   zero for the default (0 or empty). Terminate text within the output buffer.
   Read game or plugin state without changing the simulation. The callback
   and its context must remain valid while the plugin is loaded. */
typedef uint32_t (__stdcall *RONModBaseProvideTooltipValueV1Fn)(
    void* context, const RONModBaseTooltipValueEventV1* event, RONModBaseTooltipValueOutputV1* output);

typedef struct RONModBaseTooltipValueRegistrationV1 {
    uint32_t size;
    const wchar_t* help_key;
    uint32_t help_key_length;
    uint32_t kind;
    uint32_t index;
    uint32_t force;
    RONModBaseProvideTooltipValueV1Fn callback;
    void* context;
} RONModBaseTooltipValueRegistrationV1;

typedef struct RONModBaseTooltipValueResultV1 {
    /* Prior owner on CONFLICT or REPLACED, empty on all other results. */
    char owner[64];
} RONModBaseTooltipValueResultV1;

/* Register synchronously during plugin prepare. The host infers the owner and
   copies the key. Use an exact BUILDINGS/, UNITS/, TRIBES/TRIBE<n>[CTW],
   or MODS/ key on a supported help path, and a free index from 0 to 9.
   A native-owned or unsupported slot returns INVALID_ARGUMENT even with force.
   MODS/ is for an unparsed key loaded into a fresh native Scene help list.
   ASCII case is ignored. NUMBER and STRING indices are independent.
   An SDK provider takes precedence over a mod's XML binding for its slot.
   Send force=0 to detect a conflict and force=1 to replace the current owner.
   A later plugin can replace this registration during its own prepare. The
   result pointer is optional. No game data is changed by the registration. */
typedef uint32_t (__stdcall *RoNModBaseRegisterTooltipValueV1Fn)(
    const RONModBaseTooltipValueRegistrationV1* registration, RONModBaseTooltipValueResultV1* result);

#endif
