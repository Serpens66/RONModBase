#ifndef RONMODBASE_COMMAND_PACKAGES_H
#define RONMODBASE_COMMAND_PACKAGES_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_SOLO_CHECKSUM_SHORTCUT_V1_EXPORT "RoNModBaseRequestSoloChecksumShortcutV1"
#define RONMODBASE_SUBSCRIBE_COMMAND_PACKAGES_V1_EXPORT "RoNModBaseSubscribeCommandPackagesV1"
#define RONMODBASE_REQUEST_SENT_GROUP_CACHE_V1_EXPORT "RoNModBaseRequestSentGroupCacheV1"

typedef struct RONModBaseCommandPackageV1 {
    uint32_t size;
    int32_t frame; /* Simulation frame at entry, or -1 without a live game. */
    uint32_t stamp;
    int32_t player;
    const void* native_package; /* Borrowed opaque identity of the package. */
    const uint8_t* payload; /* Borrowed at entry, before native decoding. May be encoded. */
    uint32_t payload_size; /* Zero for an empty or out-of-range native size. */
} RONModBaseCommandPackageV1;

typedef void (__stdcall *RONModBaseOnCommandPackageV1Fn)(const RONModBaseCommandPackageV1* event);

typedef struct RONModBaseCommandPackageSubscriberV1 {
    uint32_t size;
    RONModBaseOnCommandPackageV1Fn before;
    RONModBaseOnCommandPackageV1Fn after;
    const RoNFixesHookV1* companion_hooks;
    uint32_t companion_count;
} RONModBaseCommandPackageSubscriberV1;

/* During plugin prepare, request an observation around native package
   execution and optionally reserve dependent hooks in the game executable.
   The subscription and companion reservations are all accepted or refused
   together. An optional conflict is indexed by companion array position,
   with companion_count designating the shared native package entry.

   Events run synchronously in plugin priority order on the calling thread.
   Nested native calls get their own events. After is called on normal return
   and receives the entry metadata with a NULL payload. Dereference a native
   pointer only during its callback. Do not call the package executor from an observer. The event also runs
   on immediate command paths and is not an admission signal for simulation.
   An observer that changes shared gameplay must declare a required feature. */
typedef uint32_t (__stdcall *RONModBaseSubscribeCommandPackagesV1Fn)(
    const RONModBaseCommandPackageSubscriberV1* subscription, RONModBaseHookConflictV1* conflict);

/* During prepare, request the shorter diagnostic pass for a running solo turn.
   Native script cleanup, replay diagnostics and multiplayer checks are retained.
   Matching requests share the same group. Local only. */
typedef uint32_t (__stdcall *RONModBaseRequestSoloChecksumShortcutV1Fn)(RONModBaseHookConflictV1* conflict);

/* During prepare, request restoration of the sender's previous group cache
   when a native group append returns zero after changing it. Identical
   requests share one native entry. This local policy leaves receiver and
   wire formats unchanged. An optional conflict identifies the prior owner. */
typedef uint32_t (__stdcall *RONModBaseRequestSentGroupCacheV1Fn)(RONModBaseHookConflictV1* conflict);

#endif
