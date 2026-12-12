#include "module.hpp"
#include "fixes/plugin_support.hpp"
#include <RoNFixes/feature_status.h>
#include <optional>

#pragma comment(linker, "/EXPORT:RoNFixesGetPluginV1=_RoNFixesGetPluginV1@0")

namespace {
constexpr char feature_id[] = "game_restart";
std::optional<rf::game_restart::Binding> binding;

std::uint32_t __stdcall prepare(const RoNFixesPluginHostV1* host) noexcept {
    return rf::plugin_support::prepare(host, [](const auto& api) {
        // A host without a managed launcher has no restart channel.
        if (!api.restart_mapping) return rf::plugin_support::success;
        if (!rf::is_ee2024(rf::inspect_binary(api.game_exe)))
            return static_cast<std::uint32_t>(rf::Status::unsupported_build);
        binding.emplace();
        const auto image = GetModuleHandleW(nullptr);
        const auto hooks = binding->prepare(reinterpret_cast<std::uintptr_t>(image),
                                            rf::plugin_support::duplicate_mapping(api.restart_mapping));
        return rf::plugin_support::submit(api, image, feature_id, hooks);
    });
}

std::uint32_t __stdcall status(const char* id) noexcept {
    if (std::string_view(id) != feature_id) return RF_FEATURE_UNKNOWN;
    return binding ? RF_FEATURE_ACTIVE : RF_FEATURE_UNAVAILABLE;
}

void __stdcall abort_preparation() noexcept { binding.reset(); }

constexpr RoNFixesPluginV1 plugin{
    sizeof(RoNFixesPluginV1), feature_id, "1.0.0", RF_NETWORK_LOCAL, feature_id, nullptr,
    prepare, rf::plugin_support::start, status, abort_preparation
};
}

extern "C" const RoNFixesPluginV1* __stdcall RoNFixesGetPluginV1(void) { return &plugin; }
