#ifndef RONMODBASE_RENDERER_MODULE_H
#define RONMODBASE_RENDERER_MODULE_H

#include <stdint.h>

#define RONMODBASE_GET_RENDERER_MODULE_CALLBACK_V1_EXPORT "RoNModBaseGetRendererModuleCallbackV1"

#define RONMODBASE_RENDERER_MODULE_LOADED 1u
#define RONMODBASE_RENDERER_MODULE_CLOSING 2u

typedef struct RONModBaseRendererModuleV1 {
    uint32_t size;
    uint32_t phase;
    void* module;
    uint32_t supported;
} RONModBaseRendererModuleV1;

/* Notifications run on the native graphics loader thread. LOADED precedes
   factory resolution. CLOSING follows native graphics shutdown and precedes
   FreeLibrary. The event and borrowed module reference are valid only during
   the callback. supported is 1 for the identified EE June 2024 d3dgl.dll.
   The plugin may use its prepare-stage context and late group functions at
   these boundaries. Do not start or shut down graphics from a callback. */
typedef void (__stdcall *RONModBaseOnRendererModuleV1Fn)(const RONModBaseRendererModuleV1* event);

/* Optional undecorated plugin export queried before prepare. Return NULL to
   decline notifications. Keep the returned function live until process exit.
   Loaded callbacks follow plugin priority, closing callbacks run in reverse. */
typedef RONModBaseOnRendererModuleV1Fn (__stdcall *RONModBaseGetRendererModuleCallbackV1Fn)(void);

#endif
