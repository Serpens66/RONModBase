#ifndef RONMODBASE_SELECTION_ORDERS_H
#define RONMODBASE_SELECTION_ORDERS_H

#include <RoNFixes/hook_groups.h>
#include <RoNFixes/replay_commands.h>

#define RONMODBASE_REQUEST_FORWARDED_ORDER_FEEDBACK_V1_EXPORT "RoNModBaseRequestForwardedOrderFeedbackV1"
#define RONMODBASE_READ_FORWARDED_ORDER_FEEDBACK_V1_EXPORT "RoNModBaseReadForwardedOrderFeedbackV1"
#define RONMODBASE_REQUEST_SELECTION_OVERFLOW_V1_EXPORT "RoNModBaseRequestSelectionOverflowV1"
#define RONMODBASE_READ_SELECTION_OVERFLOW_DIAGNOSTICS_V1_EXPORT "RoNModBaseReadSelectionOverflowDiagnosticsV1"
#define RONMODBASE_REQUEST_NAMED_SELECTION_SPELLS_V1_EXPORT "RoNModBaseRequestNamedSelectionSpellsV1"
#define RONMODBASE_REQUEST_NAMED_SELECTION_AREA_SPELL_V1_EXPORT "RoNModBaseRequestNamedSelectionAreaSpellV1"
#define RONMODBASE_REQUEST_SELECTION_GROUP_SPELLS_V1_EXPORT "RoNModBaseRequestSelectionGroupSpellsV1"
#define RONMODBASE_REGISTER_NATIVE_GROUP_ORDER_CAPTURE_V1_EXPORT "RoNModBaseRegisterNativeGroupOrderCaptureV1"
#define RONMODBASE_REGISTER_NATIVE_GROUP_ORDER_TURN_V1_EXPORT "RoNModBaseRegisterNativeGroupOrderTurnV1"
#define RONMODBASE_SELECTION_OVERFLOW_MAX_EXTRA 4096u

typedef struct RONModBaseSelectionOverflowClaimV1 {
    uint32_t maximum_extra;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseSelectionOverflowClaimV1;

/* During plugin preparation, extend the active local selection by up to
   maximum_extra records and forward supported native group orders through the
   common turn outbox. The first accepted limit owns the policy. Identical
   requests share the same service; an incompatible request gets the effective
   limit and owner. Native span conflicts include hook_conflict. The caller
   must declare the requesting feature multiplayer-required. */
typedef uint32_t (__stdcall *RONModBaseRequestSelectionOverflowV1Fn)(
    uint32_t maximum_extra, RONModBaseSelectionOverflowClaimV1* claim);

/* During prepare, request local sound suppression for exact native and host
   records sent by the common automatic order outbox. Native error messages
   and other sounds remain active. Identical requests share the hook group. */
typedef uint32_t (__stdcall *RONModBaseRequestForwardedOrderFeedbackV1Fn)(RONModBaseHookConflictV1* conflict);

/* Process-local counters while the feedback service is active. Requested
   includes category INVALID_ORDER even when the native table has no variant.
   Muted counts actual output calls suppressed for an automatic record. */
typedef struct RONModBaseForwardedOrderFeedbackV1 {
    uint64_t requested;
    uint64_t muted;
} RONModBaseForwardedOrderFeedbackV1;

typedef uint32_t (__stdcall *RONModBaseReadForwardedOrderFeedbackV1Fn)(
    RONModBaseForwardedOrderFeedbackV1* snapshot, uint32_t size);

enum {
    RONMODBASE_OVERFLOW_DIAG_NONE = 0,
    RONMODBASE_OVERFLOW_DIAG_PREPARED = 1,
    RONMODBASE_OVERFLOW_DIAG_CONSUMED = 2,
    RONMODBASE_OVERFLOW_DIAG_BUSY = 3,
    RONMODBASE_OVERFLOW_DIAG_ISSUER = 4,
    RONMODBASE_OVERFLOW_DIAG_SESSION = 5,
    RONMODBASE_OVERFLOW_DIAG_QUEUE_FULL = 6,
    RONMODBASE_OVERFLOW_DIAG_GROUP = 7,
    RONMODBASE_OVERFLOW_DIAG_PACKAGE_SIZE = 8,
    RONMODBASE_OVERFLOW_DIAG_PAYLOAD = 9,
    RONMODBASE_OVERFLOW_DIAG_TARGET = 10,
    RONMODBASE_OVERFLOW_DIAG_FILTERED = 11,
    RONMODBASE_OVERFLOW_DIAG_ALLOCATION = 12,
    RONMODBASE_OVERFLOW_DIAG_QUEUED = 13,
    RONMODBASE_OVERFLOW_DIAG_NATIVE_REFUSED = 14,
    RONMODBASE_OVERFLOW_DIAG_STAMP = 15,
    RONMODBASE_OVERFLOW_DIAG_COMMIT_BYTES = 16,
    RONMODBASE_OVERFLOW_DIAG_PACKAGE_BUSY = 17,
    RONMODBASE_OVERFLOW_DIAG_FRAME_USED = 18,
    RONMODBASE_OVERFLOW_DIAG_BUILD_WAITING = 19,
    RONMODBASE_OVERFLOW_DIAG_BUILD_UNSEALED = 20,
    RONMODBASE_OVERFLOW_DIAG_NO_BATCH = 21,
    RONMODBASE_OVERFLOW_DIAG_APPEND_WAITING = 22,
    RONMODBASE_OVERFLOW_DIAG_APPEND_REFUSED = 23,
    RONMODBASE_OVERFLOW_DIAG_APPEND_CLOSED = 24,
    RONMODBASE_OVERFLOW_DIAG_APPENDED = 25,
    RONMODBASE_OVERFLOW_DIAG_APPENDED_BEFORE_CLOSE = 26,
    RONMODBASE_OVERFLOW_DIAG_SOLO_OPEN = 27,
    RONMODBASE_OVERFLOW_DIAG_SOLO_NETWORK = 28,
    RONMODBASE_OVERFLOW_DIAG_SOLO_STOPPING = 29,
    RONMODBASE_OVERFLOW_DIAG_SOLO_AGREEMENT = 30,
    RONMODBASE_OVERFLOW_DIAG_SOLO_WORLD = 31,
    RONMODBASE_OVERFLOW_DIAG_SOLO_LIFETIME = 32
};

typedef struct RONModBaseSelectionOverflowStageV1 {
    uint64_t order; /* Local diagnostic ID, shared by prepare, commit and drain. */
    uint64_t world_generation;
    uint64_t order_generation;
    uint64_t lifetime_revision;
    uint64_t order_lifetime_revision;
    int32_t frame;
    int32_t package_size;
    uint32_t reason;
    uint32_t opcode;
    uint32_t offered;
    uint32_t selected;
    uint32_t identity_filtered;
    uint32_t duplicate_filtered;
    uint32_t military_filtered;
    uint32_t queue_depth;
    uint32_t mode_flags; /* Native game flag bytes when captured by the solo-window check. */
} RONModBaseSelectionOverflowStageV1;

typedef struct RONModBaseSelectionOverflowDiagnosticsV1 {
    uint64_t prepare_calls;
    uint64_t commit_calls;
    uint64_t before_calls;
    uint64_t after_calls;
    RONModBaseSelectionOverflowStageV1 prepare;
    RONModBaseSelectionOverflowStageV1 commit;
    RONModBaseSelectionOverflowStageV1 before_turn;
    RONModBaseSelectionOverflowStageV1 after_turn;
    RONModBaseSelectionOverflowStageV1 drain_terminal;
    RONModBaseSelectionOverflowStageV1 solo_window;
} RONModBaseSelectionOverflowDiagnosticsV1;

/* Read the latest bounded diagnostics from the calling game thread, for example
   in a frame callback. order zero means no observation. A frame or package_size
   of -1 means unavailable. Empty queue ticks preserve the last nonempty results.
   This local query exposes no native pointers or recipient identities. */
typedef uint32_t (__stdcall *RONModBaseReadSelectionOverflowDiagnosticsV1Fn)(
    RONModBaseSelectionOverflowDiagnosticsV1* snapshot, uint32_t size);

/* During prepare, request guarded single-caster spell routing for the active
   extended selection. Requires an accepted selection-overflow request.
   Returns replay command status and reports the previous owner on conflict.
   Requires live simulation-command support for sending. Requesting features
   must be multiplayer-required. Shared between consumers. */
typedef uint32_t (__stdcall *RONModBaseRequestNamedSelectionSpellsV1Fn)(RONModBaseReplayCommandConflictV1* conflict);

/* During prepare, after named selection spells are accepted, admit the native
   Paradrop area spell (0x284) in single-caster mode when enabled by game data.
   Uses its own required command schema and shares the existing caster hooks. */
typedef uint32_t (__stdcall *RONModBaseRequestNamedSelectionAreaSpellV1Fn)(RONModBaseReplayCommandConflictV1* conflict);
typedef uint32_t (__stdcall *RONModBaseRequestSelectionGroupSpellsV1Fn)(RONModBaseReplayCommandConflictV1* conflict);

typedef struct RONModBaseNativeOrderIdentityV1 {
    uint32_t owner;
    uint32_t slot;
    uint32_t uid;
    uint32_t reserved;
    uint64_t generation;
} RONModBaseNativeOrderIdentityV1;

enum {
    RONMODBASE_NATIVE_GROUP_ORDER_WAITING = 0,
    RONMODBASE_NATIVE_GROUP_ORDER_REFUSED = 1,
    RONMODBASE_NATIVE_GROUP_ORDER_SKIPPED = 2,
    RONMODBASE_NATIVE_GROUP_ORDER_APPENDED = 3,
    RONMODBASE_NATIVE_GROUP_ORDER_CLOSED = 4,
    RONMODBASE_NATIVE_GROUP_ORDER_APPENDED_BEFORE_CLOSE = 5
};

/* Only inside the matching turn callback. Submit one checked native group record
   with 1..128 own recipients and an exact target identity for targeted records.
   The output is the prefix consumed, including dead recipients skipped by the
   host. WAITING and REFUSED consume zero. APPENDED_BEFORE_CLOSE reports a
   committed record in the old world. Discard its remaining local work. */
typedef uint32_t (__stdcall *RONModBaseSubmitNativeGroupOrderV1Fn)(uint64_t token,
    const RONModBaseNativeOrderIdentityV1* recipients, uint32_t count,
    const uint8_t* payload, uint32_t size, const RONModBaseNativeOrderIdentityV1* target,
    uint32_t* consumed);

typedef struct RONModBaseNativeGroupOrderTurnV1 {
    uint32_t size;
    int32_t simulation_frame;
    uint32_t owner;
    uint32_t reserved;
    uint64_t world_revision;
    uint64_t token;
    RONModBaseSubmitNativeGroupOrderV1Fn submit;
} RONModBaseNativeGroupOrderTurnV1;

typedef void (__stdcall *RONModBaseOnNativeGroupOrderTurnV1Fn)(void* context,
    const RONModBaseNativeGroupOrderTurnV1* turn);

typedef struct RONModBaseNativeGroupOrderListenerV1 {
    uint32_t size;
    RONModBaseOnNativeGroupOrderTurnV1Fn turn;
    void* context;
} RONModBaseNativeGroupOrderListenerV1;

/* During plugin preparation. Callbacks run in load order, once per eligible
   simulation frame, after existing outboxes and before the original turn.
   The callback may use existing local selection reads. Only one native group
   record can be appended in a frame. Keep local work tied to world_revision.
   The requesting feature must be multiplayer-required. */
typedef uint32_t (__stdcall *RONModBaseRegisterNativeGroupOrderTurnV1Fn)(
    const RONModBaseNativeGroupOrderListenerV1* listener, RONModBaseHookConflictV1* conflict);

typedef struct RONModBaseNativeGroupOrderCaptureV1 {
    uint32_t size;
    uint32_t owner;
    uint64_t world_revision;
    const RONModBaseNativeOrderIdentityV1* recipients;
    uint32_t count;
    const uint8_t* payload;
    uint32_t payload_size;
    const RONModBaseNativeOrderIdentityV1* target;
} RONModBaseNativeGroupOrderCaptureV1;

enum {
    RONMODBASE_NATIVE_GROUP_CAPTURE_PASS = 0,
    RONMODBASE_NATIVE_GROUP_CAPTURE_CONSUME = 1
};

typedef uint32_t (__stdcall *RONModBaseNativeGroupCaptureArmedV1Fn)(void* context);
typedef uint32_t (__stdcall *RONModBaseOnNativeGroupOrderCaptureV1Fn)(void* context,
    const RONModBaseNativeGroupOrderCaptureV1* event);

typedef struct RONModBaseNativeGroupCaptureListenerV1 {
    uint32_t size;
    RONModBaseNativeGroupCaptureArmedV1Fn armed;
    RONModBaseOnNativeGroupOrderCaptureV1Fn capture;
    void* context;
} RONModBaseNativeGroupCaptureListenerV1;

/* During plugin preparation. An armed listener sees the checked local command
   and its exact recipients, including available overflow units. Copy retained
   data during the callback. The first CONSUME suppresses the native command
   and its W44 forwarding while preserving the original native group record.
   Callbacks inspect host state and may keep local drafts. No nested input or
   order submission is supported in this callback. The feature must be
   declared multiplayer-required. */
typedef uint32_t (__stdcall *RONModBaseRegisterNativeGroupOrderCaptureV1Fn)(
    const RONModBaseNativeGroupCaptureListenerV1* listener, RONModBaseHookConflictV1* conflict);

#endif
