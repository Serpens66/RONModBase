#include <RoNFixes/context_callbacks.h>
#include <RoNFixes/plugins.h>
#include <windows.h>
#include <cstdint>

// Build as a Win32 DLL named context_example.dll and enable context_example
// under [plugins] and mod_observation under [fixes] in the launcher profile.
#pragma comment(linker, "/EXPORT:RoNFixesGetPluginV1=_RoNFixesGetPluginV1@0")
#pragma comment(linker, "/EXPORT:RoNModBaseRegisterContextCallbacksV1=_RoNModBaseRegisterContextCallbacksV1@4")

namespace {
std::uint32_t __stdcall prepare(const RoNFixesPluginHostV1*) noexcept { return 0; }
std::uint32_t __stdcall start(const RoNFixesPluginHostV1*) noexcept { return 0; }

std::uint32_t __stdcall on_enter(const RONModBaseContextInvocationV1* invocation, void*,
                                 std::uintptr_t* state) noexcept {
    *state = GetTickCount();
    OutputDebugStringA("context_example entered ");
    OutputDebugStringA(invocation->mode);
    OutputDebugStringA("\n");
    return RONMODBASE_CONTEXT_OK;
}

std::uint32_t __stdcall on_leave(const RONModBaseContextInvocationV1* invocation, void*,
                                 std::uintptr_t state, std::uint32_t completion) noexcept {
    const DWORD elapsed = GetTickCount() - static_cast<DWORD>(state);
    if (elapsed >= 1000 && completion == RONMODBASE_CONTEXT_RETURNED) {
        OutputDebugStringA("context_example completed a context after at least one second ");
        OutputDebugStringA(invocation->mode);
        OutputDebugStringA("\n");
    }
    return RONMODBASE_CONTEXT_OK;
}
}

extern "C" const RoNFixesPluginV1* __stdcall RoNFixesGetPluginV1() noexcept {
    static const RoNFixesPluginV1 plugin{
        sizeof(plugin), "context_example", "1.0.0", RF_NETWORK_LOCAL,
        nullptr, nullptr, prepare, start, nullptr, nullptr, nullptr};
    return &plugin;
}

extern "C" std::uint32_t __stdcall RoNModBaseRegisterContextCallbacksV1(
    const RONModBaseContextHostV1* host) noexcept {
    if (!host || host->size != sizeof(*host) || !host->subscribe)
        return RONMODBASE_CONTEXT_INVALID_ARGUMENT;
    const RONModBaseContextSubscriptionV1 subscription{
        sizeof(subscription), "observe_context", 0, nullptr, on_enter, on_leave};
    return host->subscribe(host->context, &subscription);
}
