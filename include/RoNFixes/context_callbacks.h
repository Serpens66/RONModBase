
#ifndef RONMODBASE_CONTEXT_CALLBACKS_H
#define RONMODBASE_CONTEXT_CALLBACKS_H

#include <stdint.h>

#define RONMODBASE_REGISTER_CONTEXT_CALLBACKS_V1_EXPORT "RoNModBaseRegisterContextCallbacksV1"

enum RONModBaseContextResult {
    RONMODBASE_CONTEXT_OK = 0,
    RONMODBASE_CONTEXT_UNAVAILABLE = 1,
    RONMODBASE_CONTEXT_INVALID_ARGUMENT = 2,
    RONMODBASE_CONTEXT_DUPLICATE_ID = 3,
    RONMODBASE_CONTEXT_INTERNAL_ERROR = 4
};

enum RONModBaseContextCompletion {
    RONMODBASE_CONTEXT_RETURNED = 0,
    RONMODBASE_CONTEXT_CPP_UNWIND = 1
};

typedef struct RONModBaseContextInvocationV1 {
    uint32_t size;
    const char* mode; /* UTF-8, borrowed for the callback. */
    uint64_t invocation; /* Process-local ID, shared by this Pre/Post pair. */
} RONModBaseContextInvocationV1;

/* Synchronous on the audited dispatcher thread. Pre can store a value in
   state for its paired Post. Keep all callback-owned resources live; do
   not throw across the DLL boundary. A failed Pre forfeits its Post.
   Post-only registrations get zero state. Callbacks observe, with no
   veto, result override or promise of delivery across a hardware fault. */
typedef uint32_t (__stdcall *RONModBaseContextPreV1Fn)(
    const RONModBaseContextInvocationV1* invocation, void* user, uintptr_t* state);
typedef uint32_t (__stdcall *RONModBaseContextPostV1Fn)(
    const RONModBaseContextInvocationV1* invocation, void* user, uintptr_t state, uint32_t completion);

typedef struct RONModBaseContextSubscriptionV1 {
    uint32_t size;
    const char* id; /* Lowercase ASCII letters, digits or underscore, 1 to 63 bytes. */
    int32_t priority; /* Lower first; plugin and registration ID break ties. */
    void* user;
    RONModBaseContextPreV1Fn pre;
    RONModBaseContextPostV1Fn post;
} RONModBaseContextSubscriptionV1;

typedef struct RONModBaseContextHostV1 {
    uint32_t size;
    void* context;
    /* Register synchronously on the thread invoking the bootstrap export. The host
       copies the registration ID and keeps callback pointers and user. */
    uint32_t (__stdcall *subscribe)(void* context, const RONModBaseContextSubscriptionV1* subscription);
    /* Copy this function and context during bootstrap to use them later.
       enabled must be zero or one. Applies only to new invocations.
       An already paired Post still runs. This does not release user data. */
    uint32_t (__stdcall *set_enabled)(void* context, const char* id, uint32_t enabled);
} RONModBaseContextHostV1;

/* Optional undecorated export on an ordinary V1 plugin DLL. Called once
   after plugin start with the mod observation service active. The host
   pointer is borrowed for this call. Return OK to keep the registrations;
   any other result discards this plugin's subscriptions. */
typedef uint32_t (__stdcall *RONModBaseRegisterContextCallbacksV1Fn)(
    const RONModBaseContextHostV1* host);

#endif
