#ifndef RONMODBASE_SELECTION_ORDERS_H
#define RONMODBASE_SELECTION_ORDERS_H

#include <RoNFixes/hook_groups.h>
#include <RoNFixes/replay_commands.h>

#define RONMODBASE_REQUEST_FORWARDED_ORDER_FEEDBACK_V1_EXPORT "RoNModBaseRequestForwardedOrderFeedbackV1"
#define RONMODBASE_READ_FORWARDED_ORDER_FEEDBACK_V1_EXPORT "RoNModBaseReadForwardedOrderFeedbackV1"
#define RONMODBASE_REQUEST_SELECTION_OVERFLOW_V1_EXPORT "RoNModBaseRequestSelectionOverflowV1"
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
