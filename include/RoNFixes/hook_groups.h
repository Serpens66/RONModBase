#ifndef RONMODBASE_HOOK_GROUPS_H
#define RONMODBASE_HOOK_GROUPS_H

#include <RoNFixes/native_hooks.h>
#include <RoNFixes/plugins.h>

#define RONMODBASE_PREPARE_HOOK_GROUPS_V1_EXPORT "RoNModBasePrepareHookGroupsV1"

enum RONModBaseHookGroupResult {
    RONMODBASE_HOOK_GROUP_OK = 0,
    RONMODBASE_HOOK_GROUP_CONFLICT = 1,
    RONMODBASE_HOOK_GROUP_REFUSED = 2,
    RONMODBASE_HOOK_GROUP_UNAVAILABLE = 3
};

typedef struct RONModBaseHookConflictV1 {
    /* Index in hooks followed by patches. */
    uint32_t candidate_index;
    RONModBaseNativeHookV1 owner;
} RONModBaseHookConflictV1;

typedef struct RONModBaseBytePatchV1 {
    uint32_t size;
    void* image;
    uint32_t rva;
    const char* name;
    const char* feature_id;
    const uint8_t* expected;
    const uint8_t* replacement;
    uint32_t byte_count; /* Both arrays have this length. */
} RONModBaseBytePatchV1;

typedef struct RONModBaseHookGroupV1 {
    uint32_t size;
    const RoNFixesHookV1* hooks;
    uint32_t hook_count;
    const RONModBaseBytePatchV1* patches;
    uint32_t patch_count;
} RONModBaseHookGroupV1;

typedef struct RONModBaseHookGroupHostV1 {
    uint32_t size;
    void* context;
    /* Startup only. On OK all sites are reserved, including across images.
       The host copies metadata and applies the plan after all prepare callbacks. */
    uint32_t (__stdcall *try_submit_group)(void* context, const RONModBaseHookGroupV1* group,
        RONModBaseHookConflictV1* conflict);
    /* Same lifetime and one-image contract as install_late_hook_group.
       Several groups may use one image; remove_late_hook_group removes all
       of this plugin's late groups on that image in one operation.
       Copy this function and context during prepare to call them later. */
    uint32_t (__stdcall *try_install_late_group)(void* context, const RONModBaseHookGroupV1* group,
        RONModBaseHookConflictV1* conflict);
} RONModBaseHookGroupHostV1;

/* Optional undecorated export. If present, this replaces the V1 descriptor's
   prepare callback. The V1 descriptor and fallback prepare remain required.
   Both host structs are borrowed for the call. Return zero for successful
   prepare, even when a group was deliberately skipped.

   Both group operations require at least one hook or byte patch. CONFLICT means a previously
   accepted group or strict hook owns one of the proposed spans. Only CONFLICT
   populates the optional output. The first conflicting candidate and its
   owner are reported, even if further sites overlap. All candidates of a
   refused or conflicting group remain unapplied and unreserved. REFUSED
   includes malformed plans, missing live byte guards and backend errors.
   UNAVAILABLE means the caller is outside the operation's lifecycle.
   Group submissions never replace another owner's hook. Register all sites
   on which a feature depends in a single group. For byte patches submit the
   audited live bytes (including any relocation) and the equal-length exact
   replacement. The host checks ownership and bytes; the consumer audits code,
   relocation, callbacks and native lifecycle. On skip, publish the
   feature's actual status through the existing status callback. */
typedef uint32_t (__stdcall *RONModBasePrepareHookGroupsV1Fn)(
    const RoNFixesPluginHostV1* host, const RONModBaseHookGroupHostV1* groups);

#endif
