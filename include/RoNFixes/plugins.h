#ifndef RONFIXES_PLUGINS_H
#define RONFIXES_PLUGINS_H

#include <stddef.h>
#include <stdint.h>

#define RONMODBASE_PLUGIN_ABI 1u
#define RONFIXES_GET_PLUGIN_V1_EXPORT "RoNFixesGetPluginV1"
#define RONFIXES_PLUGIN_NETWORK_MODE_V1_EXPORT "RoNFixesGetPluginNetworkModeV1"

#define RF_NETWORK_LOCAL 0u
#define RF_NETWORK_REQUIRED 1u

#define RF_HOOK_INLINE 1u
#define RF_HOOK_MID 2u

typedef struct RoNFixesHookV1 {
    uint32_t size;
    void* image;
    uint32_t rva;
    const char* name;
    const char* feature_id;
    const uint8_t* expected;
    uint32_t expected_size;
    uint32_t kind;
    void* destination;
    void** original_out;
} RoNFixesHookV1;

typedef struct RoNFixesNetworkedPluginV1 {
    const char* id;
    const char* version;
    const wchar_t* path;
    const char* configuration; /* Required feature IDs, setting values and effective order, separated by LF. */
} RoNFixesNetworkedPluginV1;

/* The host and strings are valid during each stage. Mapping handles are borrowed.
   The host copies hook metadata. Keep callbacks and original_out storage live. */
typedef struct RoNFixesPluginHostV1 {
    uint32_t size;
    const wchar_t* game_exe;
    const wchar_t* profile;
    const wchar_t* log_path;
    uintptr_t restart_mapping;
    uintptr_t artifact_mapping;
    void* context;
    uint32_t (__stdcall *submit_hook)(void* context, const RoNFixesHookV1* hook);
    /* A late group targets one loaded image. Call only at an audited,
       serialized loader boundary, with the original native reference held.
       Removal requires this plugin's installed late group and quiescent
       execution. If its live patch bytes differ, the host keeps its image
       reference and returns failure without restoring those bytes.
       Both functions return zero on success. */
    uint32_t (__stdcall *install_late_hook_group)(void* context, const RoNFixesHookV1* hooks, uint32_t count);
    uint32_t (__stdcall *remove_late_hook_group)(void* context, void* image);
    uint32_t (__stdcall *feature_enabled)(void* context, const char* id);
    /* Enumerate DLLs with network-required behavior during a stage. Prepare
       describes configured features and start describes effective features.
       Returns 1 for an entry and 0 at the end. Strings are borrowed. */
    uint32_t (__stdcall *networked_plugin)(void* context, uint32_t index, RoNFixesNetworkedPluginV1* entry);
} RoNFixesPluginHostV1;

typedef uint32_t (__stdcall *RoNFixesPluginStageV1Fn)(const RoNFixesPluginHostV1* host);

typedef struct RoNFixesPluginV1 {
    uint32_t size;
    const char* id;
    const char* version;
    uint32_t network_mode;
    const char* exclusive_capability;
    const char* required_feature;
    RoNFixesPluginStageV1Fn prepare;
    RoNFixesPluginStageV1Fn start;
    uint32_t (__stdcall *feature_status)(const char* id);
    void (__stdcall *abort)(void);
    /* Optional NULL-terminated array of additional, globally unique feature IDs. */
    const char* const* features;
} RoNFixesPluginV1;

/* Export the undecorated name. The descriptor and its strings must remain
   valid for the process. DllMain and prepare must leave all game state intact.
   Submit startup hooks in prepare. The host checks all plans before enabling
   them and calls start with the hooks installed. Both stages return zero for
   success. On failure the host rolls back hooks before calling abort. */
typedef const RoNFixesPluginV1* (__stdcall *RoNFixesGetPluginV1Fn)(void);

/* Optional undecorated export. For each additional feature, return
   RF_NETWORK_LOCAL or RF_NETWORK_REQUIRED. The V1 descriptor still declares
   the DLL mode and supplies the defaults when this export is absent.
   This query runs before prepare and has no access to game state. */
typedef uint32_t (__stdcall *RoNFixesGetPluginNetworkModeV1Fn)(const char* feature_id);

#endif
