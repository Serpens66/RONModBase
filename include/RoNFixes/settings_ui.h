#ifndef RONMODBASE_SETTINGS_UI_H
#define RONMODBASE_SETTINGS_UI_H

#include <stdint.h>
#include <windows.h>
#include <RoNFixes/settings.h>

#define RONMODBASE_GET_SETTINGS_EDITOR_V1_EXPORT "RoNModBaseGetSettingsEditorV1"
#define RONMODBASE_GET_LOADED_PLUGIN_SETTINGS_V1_EXPORT "RoNModBaseGetLoadedPluginSettingsV1"
#define RONMODBASE_GET_LOADED_PLUGIN_SETTINGS_V2_EXPORT "RoNModBaseGetLoadedPluginSettingsV2"

/* Use the session functions only on the game's UI thread. The host owns the
   preset and the Save and Cancel actions. */
typedef struct RONModBaseSettingsSessionV1 {
    uint32_t size;
    /* UTF-8 game language code, with English used if the language is unavailable. */
    const char* language;
    void* context;
    /* Returns 1 on success. Decimal values use fixed-point ticks. */
    uint32_t (__stdcall *read_value)(void* context, const char* id, RONModBaseSettingV1* setting);
    /* Returns 1 on success. Initialize constraint->size before calling. */
    uint32_t (__stdcall *read_constraint)(void* context, const char* id, RONModBaseSettingConstraintV1* constraint);
    /* Returns 1 on success. Only available during collect. An invalid write
       rejects all edits for that save attempt, even if collect returns 0. */
    uint32_t (__stdcall *write_value)(void* context, const char* id, int64_t value);
} RONModBaseSettingsSessionV1;

typedef struct RONModBaseSettingsEditorV1 {
    uint32_t size;
    /* Create child controls in the supplied Win32 panel. Their lifetime is
       bounded by the panel. Query its client rect to position controls.
       Return 0 on success. This call runs on the game's UI thread. */
    uint32_t (__stdcall *mount)(HWND panel, const RONModBaseSettingsSessionV1* session);
    /* Collect values on Save. Return 0 to let the host validate and persist.
       Session and returned strings are borrowed until the panel is destroyed. */
    uint32_t (__stdcall *collect)(HWND panel, const RONModBaseSettingsSessionV1* session);
} RONModBaseSettingsEditorV1;

/* Optionally export this from a loaded native plugin which also implements
   RoNModBaseApplyStartupSettingsV1. The descriptor must live until process exit.
   The plugin must leave game state intact during this descriptor query. */
typedef const RONModBaseSettingsEditorV1* (__stdcall *RONModBaseGetSettingsEditorV1Fn)(void);

typedef struct RONModBaseLoadedPluginSettingsV1 {
    uint32_t size;
    const char* plugin_id;
    const RONModBaseSettingsEditorV1* editor; /* NULL for the standard editor. */
} RONModBaseLoadedPluginSettingsV1;

/* Enumerate the settings of loaded native plugins. Initialize entry->size.
   Returns 1 for an entry and 0 at the end or if the runtime is not ready.
   Borrowed strings and descriptors remain valid until process exit. */
typedef uint32_t (__stdcall *RONModBaseGetLoadedPluginSettingsV1Fn)(uint32_t index,
                                                                  RONModBaseLoadedPluginSettingsV1* entry);

typedef struct RONModBaseLoadedPluginSettingsV2 {
    uint32_t size;
    const char* plugin_id;
    const RONModBaseSettingsEditorV1* editor;
    const wchar_t* manifest_path; /* Absolute path to the definition used at startup. */
} RONModBaseLoadedPluginSettingsV2;

/* As in V1, with the manifest used for the loaded plugin. */
typedef uint32_t (__stdcall *RONModBaseGetLoadedPluginSettingsV2Fn)(uint32_t index,
                                                                  RONModBaseLoadedPluginSettingsV2* entry);

#endif
