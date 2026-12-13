
#ifndef RONMODBASE_NATIVE_HOOKS_H
#define RONMODBASE_NATIVE_HOOKS_H

#include <stdint.h>

#define RONMODBASE_QUERY_NATIVE_HOOKS_V1_EXPORT "RoNModBaseQueryNativeHooksV1"
#define RONMODBASE_CHECK_NATIVE_HOOKS_V1_EXPORT "RoNModBaseCheckNativeHooksV1"

enum RONModBaseNativeHookResult {
    RONMODBASE_HOOK_OK = 0,
    RONMODBASE_HOOK_NO_MATCH = 1,
    RONMODBASE_HOOK_NOT_READY = 2,
    RONMODBASE_HOOK_INVALID_ARGUMENT = 3,
    RONMODBASE_HOOK_BUFFER_TOO_SMALL = 4,
    RONMODBASE_HOOK_INTERNAL_ERROR = 5
};

enum RONModBaseNativeHookFlags {
    RONMODBASE_HOOK_LATE = 1,
    RONMODBASE_HOOK_TEXT_TRUNCATED = 2,
    RONMODBASE_HOOK_PLANNED = 4
};

enum RONModBaseNativePatchKind {
    RONMODBASE_HOOK_BYTES = 3,
    RONMODBASE_HOOK_GUARD = 4 /* Reserved live bytes with no displacement. */
};

typedef struct RONModBaseNativeHookV1 {
    uintptr_t image;
    uint32_t rva;
    uint32_t validated_length;
    uint32_t displaced_length;
    uint32_t kind; /* RF_HOOK_INLINE, RF_HOOK_MID, RONMODBASE_HOOK_BYTES, or RONMODBASE_HOOK_GUARD */
    uint32_t flags;
    char module[260];
    char owner[64];
    char feature[128];
    char site[128];
} RONModBaseNativeHookV1;

/* Query an exact loaded module base, with a nonempty half-open RVA range.
   The host copies every match in one snapshot, ordered by RVA. Pass exactly
   sizeof(RONModBaseNativeHookV1) as entry_size. When capacity is insufficient,
   count receives the required number and entries is untouched. Use a NULL
   buffer and zero capacity to size the query; a retry takes a new snapshot.
   NO_MATCH sets count to zero. Other errors leave caller storage unchanged.
   Strings are zero terminated. Truncation (including a possibly incomplete
   UTF-8 suffix) is flagged. The image value is an identity for this snapshot,
   with no guarantee of future residency. The API is for diagnostics. */
typedef uint32_t (__stdcall *RONModBaseQueryNativeHooksV1Fn)(
    uintptr_t image, uint32_t rva, uint32_t length, RONModBaseNativeHookV1* entries,
    uint32_t entry_size, uint32_t capacity, uint32_t* count);

/* Compare published patch spans and log each newly observed disagreement.
   OK returns the count of modified or unreadable spans. No code is written.
   Call at a diagnostic boundary, not on a frequent engine path. */
typedef uint32_t (__stdcall *RONModBaseCheckNativeHooksV1Fn)(uint32_t* conflicts);

#endif
