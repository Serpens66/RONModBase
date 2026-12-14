#ifndef RONMODBASE_REPLAY_COMMANDS_H
#define RONMODBASE_REPLAY_COMMANDS_H

#include <stdint.h>

#define RONMODBASE_REGISTER_REPLAY_COMMAND_V1_EXPORT "RoNModBaseRegisterReplayCommandV1"
#define RONMODBASE_REGISTER_SIMULATION_COMMAND_V1_EXPORT "RoNModBaseRegisterSimulationCommandV1"
#define RONMODBASE_CLAIM_SIMULATION_COMMAND_SENDER_V1_EXPORT "RoNModBaseClaimSimulationCommandSenderV1"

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

/* Uses the same kind namespace, priority rules and result codes as replay
   commands. Validate must be pure. Execute receives the native package seat,
   stamp and current simulation frame. The simulation SDK is available for
   this callback. A stale target is a successful command with no effect.
   The host copies the descriptor and keeps context borrowed from the plugin.
   Use the simulation_commands feature status for live command availability. */
typedef uint32_t (__stdcall *RONModBaseExecuteSimulationCommandV1Fn)(
    void* context, uint32_t stamp, int32_t seat, int32_t frame, const uint8_t* body, uint32_t length);

typedef struct RONModBaseSimulationCommandV1 {
    uint32_t size;
    uint32_t kind;
    uint32_t version;
    RONModBaseValidateReplayCommandV1Fn validate;
    RONModBaseExecuteSimulationCommandV1Fn execute;
    void* context;
} RONModBaseSimulationCommandV1;

typedef uint32_t (__stdcall *RoNModBaseRegisterSimulationCommandV1Fn)(
    const RONModBaseSimulationCommandV1* command, RONModBaseReplayCommandConflictV1* conflict);

enum RONModBaseSimulationSendStatus {
    RONMODBASE_SIMULATION_SEND_QUEUED = 0,
    RONMODBASE_SIMULATION_SEND_UNAVAILABLE = 1,
    RONMODBASE_SIMULATION_SEND_INVALID = 2,
    RONMODBASE_SIMULATION_SEND_FULL = 3
};

typedef uint32_t (__stdcall *RONModBaseSendSimulationCommandV1Fn)(
    uintptr_t context, const uint8_t* body, uint32_t length);

typedef struct RONModBaseSimulationCommandSenderV1 {
    uintptr_t context;
    RONModBaseSendSimulationCommandV1Fn send;
} RONModBaseSimulationCommandSenderV1;

/* During prepare, request a sender for an owned simulation command version.
   Submit only from local player input on the game's main thread. The host
   copies up to 413 body bytes. Queued means accepted for the next eligible
   native turn. Fresh native orders retain priority. A world or participant
   change discards pending sends. No handler executes during submission. */
typedef uint32_t (__stdcall *RoNModBaseClaimSimulationCommandSenderV1Fn)(
    uint32_t kind, uint32_t version, RONModBaseSimulationCommandSenderV1* sender,
    RONModBaseReplayCommandConflictV1* conflict);

#endif
