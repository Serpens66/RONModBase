#ifndef RONMODBASE_AUDIO_BACKEND_H
#define RONMODBASE_AUDIO_BACKEND_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_AUDIO_BACKEND_V1_EXPORT "RoNModBaseRequestAudioBackendV1"

enum RONModBaseAudioBackend {
    RONMODBASE_AUDIO_BACKEND_STOCK = 1,
    RONMODBASE_AUDIO_BACKEND_XASL = 2,
};

typedef struct RONModBaseAudioBackendClaimV1 {
    uint32_t backend;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseAudioBackendClaimV1;

/* During plugin preparation, request a local backend for the native audio
   loader. Identical policies share the first owner. XASL falls back to the
   original load if the identified EE 2024 DLL cannot be opened. */
typedef uint32_t (__stdcall *RONModBaseRequestAudioBackendV1Fn)(
    uint32_t backend, RONModBaseAudioBackendClaimV1* claim);

#endif
