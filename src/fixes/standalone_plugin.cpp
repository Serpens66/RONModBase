#include "fixes/plugin_support.hpp"

#pragma comment(linker, "/EXPORT:RoNFixesGetPluginV1=_RoNFixesGetPluginV1@0")

#ifndef RF_FIX_NETWORK_MODE
#define RF_FIX_NETWORK_MODE 0
#endif

namespace rf::RF_FIX_NAMESPACE {
ModuleCheck check(const BuildIdentity& identity);
std::vector<HookRequest> RF_FIX_HOOK_NAME(const BuildIdentity& identity);
}

namespace {
constexpr char feature_id[] = RF_FIX_PLUGIN_ID;

std::uint32_t __stdcall prepare(const RoNFixesPluginHostV1* host) noexcept {
    return rf::plugin_support::prepare(host, [](const auto& api) {
        return rf::plugin_support::prepare_fix(api, feature_id, rf::RF_FIX_NAMESPACE::check,
                                                rf::RF_FIX_NAMESPACE::RF_FIX_HOOK_NAME);
    });
}

constexpr RoNFixesPluginV1 plugin{
    sizeof(RoNFixesPluginV1), feature_id, "1.0.0", RF_FIX_NETWORK_MODE, feature_id, nullptr,
    prepare, rf::plugin_support::start, nullptr, nullptr
};
}

extern "C" const RoNFixesPluginV1* __stdcall RoNFixesGetPluginV1(void) { return &plugin; }
