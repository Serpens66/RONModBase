#ifndef RONMODBASE_SCREEN_EFFECTS_H
#define RONMODBASE_SCREEN_EFFECTS_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_NUKE_SCREEN_EFFECTS_V1_EXPORT "RoNModBaseRequestNukeScreenEffectsV1"

enum RONModBaseNukeScreenEffectsPolicy {
    RONMODBASE_NUKE_SCREEN_EFFECTS_STOCK = 1,
    RONMODBASE_NUKE_SCREEN_EFFECTS_VISIBLE_ONLY = 2,
};

typedef struct RONModBaseNukeScreenEffectsClaimV1 {
    uint32_t policy;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseNukeScreenEffectsClaimV1;

/* During plugin preparation, request the local flash and camera-shake policy
   for the map renderer. The first request owns the policy; identical requests
   share it. A conflicting policy returns the current owner. A native span
   conflict returns hook_conflict. World-space effects keep their stock path. */
typedef uint32_t (__stdcall *RONModBaseRequestNukeScreenEffectsV1Fn)(
    uint32_t policy, RONModBaseNukeScreenEffectsClaimV1* claim);

#endif
