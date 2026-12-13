
#include <windows.h>
#include <RoNFixes/context_callbacks.h>
#include <RoNFixes/plugins.h>
#include <string.h>

#pragma comment(linker, "/EXPORT:RoNFixesGetPluginV1=_RoNFixesGetPluginV1@0")
#pragma comment(linker, "/EXPORT:RoNModBaseRegisterContextCallbacksV1=_RoNModBaseRegisterContextCallbacksV1@4")

#if RON_CONTEXT_FIXTURE_OWNER == 1
#define PLUGIN_ID "fixture_context_a"
#define BEFORE 1
#define AFTER 3
#else
#define PLUGIN_ID "fixture_context_b"
#define BEFORE 2
#define AFTER 4
#endif

typedef void (WINAPI *RecordFn)(unsigned);
static RecordFn record;

static uint32_t __stdcall phase(const RoNFixesPluginHostV1* host) {
    RoNFixesNetworkedPluginV1 entry;
    return host && host->size == sizeof(*host) && host->networked_plugin &&
        !host->networked_plugin(host->context, 0, &entry) ? 0u : 1u;
}

static uint32_t __stdcall pre(const RONModBaseContextInvocationV1* call, void* user, uintptr_t* state) {
    (void)user;
    if (strcmp(call->mode, "fixture") != 0 || !call->invocation) return 1;
    *state = (uintptr_t)call->invocation + BEFORE;
    record(BEFORE);
    return 0;
}

static uint32_t __stdcall post(const RONModBaseContextInvocationV1* call, void* user, uintptr_t state, uint32_t completion) {
    (void)user;
    if (state != (uintptr_t)call->invocation + BEFORE || completion != RONMODBASE_CONTEXT_RETURNED) return 1;
    record(AFTER);
    return 0;
}

const RoNFixesPluginV1* __stdcall RoNFixesGetPluginV1(void) {
    static const RoNFixesPluginV1 plugin = {sizeof(plugin), PLUGIN_ID, "1.0.0", RF_NETWORK_LOCAL,
        NULL, NULL, phase, phase, NULL, NULL, NULL};
    return &plugin;
}

uint32_t __stdcall RoNModBaseRegisterContextCallbacksV1(const RONModBaseContextHostV1* host) {
    const RONModBaseContextSubscriptionV1 spec = {sizeof(spec), "fixture", 0, NULL, pre, post};
    record = (RecordFn)GetProcAddress(GetModuleHandleW(NULL), "RoNFixesFixtureRecord");
    if (!host || host->size != sizeof(*host) || !record) return 1;
    return host->subscribe(host->context, &spec);
}
