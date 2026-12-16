#include <windows.h>
#include <RoNFixes/feature_status.h>
#include <RoNFixes/hook_groups.h>
#include <string.h>

#pragma comment(linker, "/EXPORT:RoNFixesGetPluginV1=_RoNFixesGetPluginV1@0")
#pragma comment(linker, "/EXPORT:RoNModBasePrepareHookGroupsV1=_RoNModBasePrepareHookGroupsV1@8")
#pragma comment(linker, "/EXPORT:RoNModBasePrepareHookGroupsV2=_RoNModBasePrepareHookGroupsV2@12")
#pragma comment(linker, "/EXPORT:HookGroupFixtureCheckLate=_HookGroupFixtureCheckLate@0")
#pragma comment(linker, "/EXPORT:HookGroupFixtureRoster=_HookGroupFixtureRoster@0")
#pragma comment(linker, "/EXPORT:HookGroupFixtureConfigureMap=_HookGroupFixtureConfigureMap@8")

#if RON_HOOK_GROUP_FIXTURE_OWNER == 1
#define PLUGIN_ID "fixture_group_a"
#define OTHER_ID "fixture_group_b"
#define SHARED_FEATURE "fixture_group_a_shared"
#define PRIVATE_TARGET "HookGroupFixtureA"
#define PRIVATE_VALUE 10
#define INCREMENT 100
#else
#define PLUGIN_ID "fixture_group_b"
#define OTHER_ID "fixture_group_a"
#define SHARED_FEATURE "fixture_group_b_shared"
#define PRIVATE_TARGET "HookGroupFixtureB"
#define PRIVATE_VALUE 11
#define INCREMENT 200
#endif

typedef DWORD (WINAPI *Target)(void);
static void* shared_original;
static void* private_original;
static RONModBaseHookGroupHostV1 group_host;
static Target shared;
static Target shared_raw;
static uint32_t shared_status;
static uint32_t roster;
typedef void (__stdcall *MapPrepare)(void*);
static MapPrepare prepare_map;
static void* map_context;

void __stdcall HookGroupFixtureConfigureMap(MapPrepare prepare, void* context) {
    prepare_map = prepare;
    map_context = context;
}

static DWORD WINAPI on_shared(void) { return ((Target)shared_original)() + INCREMENT; }
static DWORD WINAPI on_private(void) { return ((Target)private_original)() + INCREMENT; }
static uint32_t __stdcall legacy_prepare(const RoNFixesPluginHostV1* host) {
    (void)host;
    return ERROR_OLD_WIN_VERSION;
}
static uint32_t __stdcall feature_status(const char* id) {
    return strcmp(id, SHARED_FEATURE) == 0 ? shared_status : RF_FEATURE_UNKNOWN;
}

uint32_t __stdcall RoNModBasePrepareHookGroupsV1(const RoNFixesPluginHostV1* host,
                                                const RONModBaseHookGroupHostV1* groups) {
    if (!host || host->size != sizeof(*host) || !groups || groups->size != sizeof(*groups))
        return 1;
    group_host = *groups;
    HMODULE image = GetModuleHandleW(NULL);
    shared = (Target)GetProcAddress(image, "HookGroupFixtureShared");
    Target independent = (Target)GetProcAddress(image, PRIVATE_TARGET);
    shared_raw = (Target)GetProcAddress(image, "HookGroupFixtureRaw");
    if (!shared || !independent || !shared_raw) return 2;
    uint8_t bytes_shared[] = {0xb8, 7, 0, 0, 0, 0xc3};
    uint8_t bytes_independent[] = {0xb8, PRIVATE_VALUE, 0, 0, 0, 0xc3};
    const RoNFixesHookV1 hooks[] = {
        {sizeof(RoNFixesHookV1), image, (uint32_t)((uintptr_t)independent - (uintptr_t)image),
            "independent", PLUGIN_ID, bytes_independent, sizeof(bytes_independent),
            RF_HOOK_INLINE, (void*)on_private, &private_original},
        {sizeof(RoNFixesHookV1), image, (uint32_t)((uintptr_t)shared - (uintptr_t)image),
            "shared", SHARED_FEATURE, bytes_shared, sizeof(bytes_shared),
            RF_HOOK_INLINE, (void*)on_shared, &shared_original}
    };
    const uint8_t bytes_raw[] = {20};
    const uint8_t replacement_raw[] = {20 + INCREMENT};
    const RONModBaseBytePatchV1 patch = {sizeof(patch), image,
        (uint32_t)((uintptr_t)shared_raw - (uintptr_t)image) + 1,
        "shared_raw", SHARED_FEATURE, bytes_raw, replacement_raw, sizeof(bytes_raw)};
    RONModBaseHookGroupV1 group = {sizeof(group), hooks, 1, &patch, 0};
    RONModBaseHookConflictV1 conflict = {~0u};
    bytes_independent[1] = 9;
    if (groups->try_submit_group(groups->context, &group, &conflict) != RONMODBASE_HOOK_GROUP_REFUSED ||
        conflict.candidate_index != ~0u || private_original || shared_original) return 3;
    bytes_independent[1] = PRIVATE_VALUE;

    group.hook_count = 2;
    group.patch_count = 1;
    const uint32_t result = groups->try_submit_group(groups->context, &group, &conflict);
    if (result == RONMODBASE_HOOK_GROUP_OK) {
        if (conflict.candidate_index != ~0u) return 4;
        shared_status = RF_FEATURE_ACTIVE;
        return 0;
    }
    if (result != RONMODBASE_HOOK_GROUP_CONFLICT || conflict.candidate_index != 1 ||
        conflict.owner.image != (uintptr_t)image || conflict.owner.rva != hooks[1].rva ||
        conflict.owner.validated_length != sizeof(bytes_shared) || conflict.owner.displaced_length != 0 ||
        conflict.owner.flags != RONMODBASE_HOOK_PLANNED || conflict.owner.kind != RF_HOOK_INLINE ||
        strcmp(conflict.owner.owner, OTHER_ID) || strcmp(conflict.owner.site, "shared") ||
        private_original || shared_original) return 5;

    shared_status = RF_FEATURE_UNAVAILABLE;
    // The failed group must have reserved neither of its compatible sites.
    group.hook_count = 1;
    if (groups->try_submit_group(groups->context, &group, &conflict) != RONMODBASE_HOOK_GROUP_CONFLICT ||
        conflict.candidate_index != 1 || strcmp(conflict.owner.owner, OTHER_ID) ||
        strcmp(conflict.owner.site, "shared_raw") || conflict.owner.rva != patch.rva ||
        conflict.owner.validated_length != 1 || conflict.owner.displaced_length != 0 ||
        conflict.owner.flags != RONMODBASE_HOOK_PLANNED || conflict.owner.kind != RONMODBASE_HOOK_BYTES) return 6;
    group.patch_count = 0;
    return groups->try_submit_group(groups->context, &group, NULL);
}

uint32_t __stdcall RoNModBasePrepareHookGroupsV2(const RoNFixesPluginHostV1* host,
        const RONModBaseHookGroupHostV1* groups, const RONModBaseHookGroupHostV2* v2) {
    if (prepare_map) {
        prepare_map(map_context);
        return 0;
    }
    const uint32_t legacy = RoNModBasePrepareHookGroupsV1(host, groups);
    if (legacy) return legacy;
    if (!v2 || v2->size != sizeof(*v2)) return 20;
    HMODULE image = GetModuleHandleW(NULL);
    const uintptr_t target = (uintptr_t)GetProcAddress(image, "HookGroupFixtureV2");
    if (!target) return 21;
    const uint32_t rva = (uint32_t)(target - (uintptr_t)image);
    const uint8_t expected[] = {42};
    const uint8_t replacement[] = {43};
    const uint8_t different[] = {44};
    const uint8_t zeros[] = {0, 0};
    const uint8_t zero_nop[] = {0, 0x90};
    RONModBaseBytePatchV1 patch = {sizeof(patch), image, rva + 1,
        "equivalent_value", PLUGIN_ID, expected, replacement, sizeof(expected)};
    const RONModBaseByteGuardV2 guard = {sizeof(guard), image, rva + 2 + RON_HOOK_GROUP_FIXTURE_OWNER,
        "shared_guard", PLUGIN_ID, RON_HOOK_GROUP_FIXTURE_OWNER == 1 ? zeros : zero_nop, sizeof(zeros)};
    RONModBaseHookGroupV2 group = {
        sizeof(group), {sizeof(RONModBaseHookGroupV1), NULL, 0, &patch, 1},
        &guard, 1, RONMODBASE_HOOK_GROUP_SHARE_IDENTICAL_BYTES
    };
    if (v2->try_submit_group(v2->context, &group, NULL) != RONMODBASE_HOOK_GROUP_OK) return 22;
    RONModBaseHookConflictV1 conflict = {~0u};
    group.guard_count = 0;
    patch.replacement = different;
    if (v2->try_submit_group(v2->context, &group, &conflict) != RONMODBASE_HOOK_GROUP_CONFLICT ||
        conflict.owner.kind != RONMODBASE_HOOK_BYTES || conflict.owner.rva != rva + 1) return 23;
    patch.rva = rva + 4;
    patch.expected = zeros;
    if (v2->try_submit_group(v2->context, &group, &conflict) != RONMODBASE_HOOK_GROUP_CONFLICT ||
        conflict.owner.kind != RONMODBASE_HOOK_GUARD || conflict.candidate_index != 0) return 24;
    return 0;
}

static uint32_t __stdcall start(const RoNFixesPluginHostV1* host) {
    if (!private_original || ((Target)private_original)() != PRIVATE_VALUE ||
        ((shared_status == RF_FEATURE_ACTIVE) != (shared_original != NULL)))
        return 1;
    for (uint32_t index = 0; index != 2; ++index) {
        RoNFixesNetworkedPluginV1 entry;
        if (!host->networked_plugin(host->context, index, &entry)) return 2;
        if (strcmp(entry.id, PLUGIN_ID) != 0) continue;
        const char* order = strstr(entry.configuration, "load-order:");
        if (order) roster = strcmp(order, "load-order:1\n") == 0 ? 1 :
            (strcmp(order, "load-order:2\n") == 0 ? 2 : 3);
    }
    return 0;
}

uint32_t __stdcall HookGroupFixtureRoster(void) {
    return roster;
}

uint32_t __stdcall HookGroupFixtureCheckLate(void) {
    if (shared_status != RF_FEATURE_UNAVAILABLE) return 1;
    if (group_host.try_submit_group(group_host.context, NULL, NULL) != RONMODBASE_HOOK_GROUP_UNAVAILABLE)
        return 2;
    HMODULE image = GetModuleHandleW(NULL);
    const uint8_t bytes[] = {0xb8, 7, 0, 0, 0, 0xc3};
    const RoNFixesHookV1 hook = {sizeof(hook), image, (uint32_t)((uintptr_t)shared - (uintptr_t)image),
        "late_shared", SHARED_FEATURE, bytes, sizeof(bytes), RF_HOOK_INLINE, (void*)on_shared, &shared_original};
    RONModBaseHookConflictV1 conflict = {~0u};
    const RONModBaseHookGroupV1 group = {sizeof(group), &hook, 1, NULL, 0};
    if (group_host.try_install_late_group(group_host.context, &group, &conflict) != RONMODBASE_HOOK_GROUP_CONFLICT ||
        conflict.candidate_index != 0 || strcmp(conflict.owner.owner, OTHER_ID) ||
        strcmp(conflict.owner.site, "shared") || conflict.owner.rva != hook.rva ||
        conflict.owner.displaced_length != 5 || conflict.owner.flags != 0 || shared_original) return 3;
    return 0;
}

const RoNFixesPluginV1* __stdcall RoNFixesGetPluginV1(void) {
    static const char* const features[] = {SHARED_FEATURE, NULL};
    static const RoNFixesPluginV1 plugin = {sizeof(plugin), PLUGIN_ID, "1.0.0", RF_NETWORK_REQUIRED,
        NULL, NULL, legacy_prepare, start, feature_status, NULL, features};
    static const RoNFixesPluginV1 local_map = {sizeof(local_map), PLUGIN_ID, "1.0.0", RF_NETWORK_LOCAL,
        NULL, NULL, legacy_prepare, start, NULL, NULL, NULL};
    return prepare_map ? &local_map : &plugin;
}
