#ifndef RONMODBASE_SHARED_FIXES_H
#define RONMODBASE_SHARED_FIXES_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_SHARED_FIX_V1_EXPORT "RoNModBaseRequestSharedFixV1"

enum RONModBaseSharedFix {
    RONMODBASE_FIX_UNSIGNED_COMMAND_UID = 1,
    RONMODBASE_FIX_MINING_NEAREST_GEOGRAPHY = 2
};

/* Call during prepare on the bootstrap thread. Return values are defined by
   RONModBaseHookGroupResult. Multiple successful requests for one fix share
   the same patch. OK accepts the whole fix for startup; bytes are still intact.
   The command UID and mining fixes change deterministic gameplay. A requesting
   plugin must publish each accepted fix as a network-required feature. */
typedef uint32_t (__stdcall *RONModBaseRequestSharedFixV1Fn)(uint32_t fix);

#endif
