#pragma once

#include <stdint.h>
#include <RoNFixes/hook_groups.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RONMODBASE_REQUEST_HOST_VIRTUAL_ADDRESS_SPACE_V1_EXPORT "RoNModBaseRequestHostVirtualAddressSpaceV1"
#define RONMODBASE_READ_HOST_VIRTUAL_ADDRESS_SPACE_V1_EXPORT "RoNModBaseReadHostVirtualAddressSpaceV1"

enum RONModBaseHostVirtualAddressSpaceStatusV1 {
    RONMODBASE_HOST_VIRTUAL_ADDRESS_SPACE_WAITING = 0,
    RONMODBASE_HOST_VIRTUAL_ADDRESS_SPACE_MEASURED = 1,
    RONMODBASE_HOST_VIRTUAL_ADDRESS_SPACE_MEASUREMENT_FAILED = 2,
};

typedef struct RONModBaseHostVirtualAddressSpaceV1 {
    uint32_t size;
    uint32_t status;
    uint32_t occupied_mib;
} RONModBaseHostVirtualAddressSpaceV1;

/* Request during Prepare. Requests share one service. The capability is
   required matching multiplayer content. Returns RONMODBASE_HOOK_GROUP_*.
   A running multiplayer game retains the last published value on host change. */
typedef uint32_t (__stdcall *RoNModBaseRequestHostVirtualAddressSpaceV1Fn)(RONModBaseHookConflictV1* conflict);

/* Set size to exactly sizeof(RONModBaseHostVirtualAddressSpaceV1). Read only
   during this game's simulation callback. Success returns 1 and includes
   only the last applied sample. occupied_mib is zero unless status is MEASURED.
   Unavailable service, session, or callback and invalid arguments return 0
   without changing the output. There is no local measurement on playback. */
typedef uint32_t (__stdcall *RoNModBaseReadHostVirtualAddressSpaceV1Fn)(RONModBaseHostVirtualAddressSpaceV1* sample);

#ifdef __cplusplus
}
#endif
