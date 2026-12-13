#ifndef RONMODBASE_XML_PATHS_H
#define RONMODBASE_XML_PATHS_H

#include <RoNFixes/hook_groups.h>
#include <stddef.h>

#define RONMODBASE_SUBSCRIBE_XML_PATH_V1_EXPORT "RoNModBaseSubscribeXmlPathV1"

typedef struct RONModBaseXmlPathEventV1 {
    uint32_t size;
    const wchar_t* logical_path;
    uint32_t logical_length;
    const wchar_t* resolved_path;
    uint32_t resolved_length;
    const char* accepted_owner;
    const wchar_t* accepted_path;
} RONModBaseXmlPathEventV1;

/* Called before the engine's locale probe, on the thread performing the XML open.
   The event and its strings are borrowed for the callback. Return NULL to pass,
   or a nonempty terminated wide path of up to 32766 characters. The host copies
   the result before invoking another subscriber. Keep it valid until copied.
   Higher priority subscribers run first. Once a path is accepted, later
   subscribers receive its owner and path and their proposed paths are ignored.
   The engine still performs its usual locale probe and XML load.
   A provider is responsible for matching effective gameplay content and locale
   behavior across peers. Callbacks may run repeatedly and must avoid side effects
   on the game state. Callbacks and their code must remain valid until process exit. */
typedef const wchar_t* (__stdcall *RONModBaseResolveXmlPathV1Fn)(const RONModBaseXmlPathEventV1* event);

/* Subscribe once during prepare. Uses RONModBaseHookGroupResult. */
typedef uint32_t (__stdcall *RONModBaseSubscribeXmlPathV1Fn)(RONModBaseResolveXmlPathV1Fn resolve);

#endif
