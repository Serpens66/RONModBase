#ifndef RONMODBASE_REPLAY_COMMANDS_H
#define RONMODBASE_REPLAY_COMMANDS_H

#include <stdint.h>

#define RONMODBASE_REGISTER_REPLAY_COMMAND_V1_EXPORT "RoNModBaseRegisterReplayCommandV1"

enum RONModBaseReplayCommandStatus {
    RONMODBASE_REPLAY_COMMAND_OK = 0,
    RONMODBASE_REPLAY_COMMAND_INVALID_ARGUMENT = 1,
    RONMODBASE_REPLAY_COMMAND_UNAVAILABLE = 2,
    RONMODBASE_REPLAY_COMMAND_CONFLICT = 3
};

/* Return nonzero for a valid body. Validation must be pure and may run before
   native replay execution. An obsolete target is a successful execution with
   no effect. The body and context fields remain borrowed for the call. */
typedef uint32_t (__stdcall *RONModBaseValidateReplayCommandV1Fn)(
    void* context, const uint8_t* body, uint32_t length);
typedef uint32_t (__stdcall *RONModBaseExecuteReplayCommandV1Fn)(
    void* context, uint32_t stamp, int32_t seat, const uint8_t* body, uint32_t length);

typedef struct RONModBaseReplayCommandV1 {
    uint32_t size;
    uint32_t kind;
    uint32_t version;
    RONModBaseValidateReplayCommandV1Fn validate;
    RONModBaseExecuteReplayCommandV1Fn execute;
    void* context;
} RONModBaseReplayCommandV1;

typedef struct RONModBaseReplayCommandConflictV1 {
    char owner[64];
} RONModBaseReplayCommandConflictV1;

/* Register during plugin prepare. Kind and version are in 1..255. One plugin
   owns a kind and may register several distinct versions. Higher priority
   claims take precedence. Check replay_archive's feature status after startup.
   These callbacks receive declared commands from admitted archives only. */
typedef uint32_t (__stdcall *RoNModBaseRegisterReplayCommandV1Fn)(
    const RONModBaseReplayCommandV1* command, RONModBaseReplayCommandConflictV1* conflict);

#endif
