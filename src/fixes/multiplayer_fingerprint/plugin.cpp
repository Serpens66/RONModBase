#include "module.hpp"
#include "fixes/plugin_support.hpp"
#include <RoNFixes/feature_status.h>
#include <RoNFixes/hook_groups.h>
#include <cstring>

#include "mods/gameplay_inventory.hpp"

#pragma comment(linker, "/EXPORT:RoNModBasePluginBindRequiredIdsV1=_RoNModBasePluginBindRequiredIdsV1@4")
extern "C" void __stdcall RoNModBasePluginBindRequiredIdsV1(rf::mods::ActiveRequiredId query) noexcept {
    rf::mods::active_required_id = query;
}

#pragma comment(linker, "/EXPORT:RoNFixesGetPluginV1=_RoNFixesGetPluginV1@0")
#pragma comment(linker, "/EXPORT:RoNModBasePluginBindReplayLobbyV1=_RoNModBasePluginBindReplayLobbyV1@4")
#pragma comment(linker, "/EXPORT:RoNModBasePluginConsumeReplayLobbyV1=_RoNModBasePluginConsumeReplayLobbyV1@8")
#pragma comment(linker, "/EXPORT:RoNModBasePluginReadReplaySimulationV1=_RoNModBasePluginReadReplaySimulationV1@12")
#pragma comment(linker, "/EXPORT:RoNModBasePluginReadHostAuthorityV1=_RoNModBasePluginReadHostAuthorityV1@8")
#pragma comment(linker, "/EXPORT:RoNModBasePluginBindBhsLobbyV1=_RoNModBasePluginBindBhsLobbyV1@8")
#pragma comment(linker, "/EXPORT:RoNModBasePluginBindBhsTransferV1=_RoNModBasePluginBindBhsTransferV1@8")
#pragma comment(linker, "/EXPORT:RoNModBasePrepareHookGroupsV2=_RoNModBasePrepareHookGroupsV2@12")

namespace {
namespace support = rf::plugin_support;
constexpr char feature_id[] = "multiplayer_fingerprint";
constexpr const char* features[] = {feature_id, nullptr};
std::unique_ptr<rf::multiplayer_fingerprint::Binding> binding;

std::uint32_t prepare_plugin(const RoNFixesPluginHostV1* host, const RONModBaseHookGroupHostV2* groups) noexcept {
    return support::prepare(host, [groups](const auto& api) {
        const auto proxy = GetModuleHandleW(L"CrossplayProxy.dll");
        if (!proxy || !rf::is_ee2024_proxy(rf::inspect_binary(rf::module_path(proxy))) ||
            !rf::is_ee2024(rf::inspect_binary(api.game_exe)))
            return static_cast<std::uint32_t>(rf::Status::unsupported_build);

        auto next = std::make_unique<rf::multiplayer_fingerprint::Binding>();
        const auto proxy_hooks = next->prepare(proxy, GetModuleHandleW(L"PlayFabMultiplayerWin.dll"), api);
        if (const auto status = support::submit(api, proxy, feature_id, proxy_hooks); status != support::success)
            return status;
        const auto game = GetModuleHandleW(nullptr);
        const auto game_hooks = next->start_hooks();
        if (const auto status = support::submit(api, game, feature_id, game_hooks); status != support::success)
            return status;
        if (groups && groups->size == sizeof(*groups) && groups->try_submit_group) {
            const auto net = GetModuleHandleW(L"CrossplayNetLib.dll");
            const auto transfers = next->bhs_transport_hooks(net);
            if (!transfers.empty()) {
                std::vector<RoNFixesHookV1> hooks;
                std::vector<RONModBaseByteGuardV2> guards;
                for (const auto& request : transfers) {
                    if (request.kind == rf::HookKind::guard) {
                        guards.push_back({sizeof(RONModBaseByteGuardV2), net, request.rva, request.name.c_str(),
                            feature_id, request.expected.data(), static_cast<std::uint32_t>(request.expected.size())});
                    } else {
                        hooks.push_back(support::hook(net, feature_id, request));
                    }
                }
                const RONModBaseHookGroupV2 group{sizeof(group),
                    {sizeof(RONModBaseHookGroupV1), hooks.data(), static_cast<std::uint32_t>(hooks.size()), nullptr, 0},
                    guards.data(), static_cast<std::uint32_t>(guards.size()), 0};
                if (groups->try_submit_group(groups->context, &group, nullptr) == RONMODBASE_HOOK_GROUP_OK)
                    next->enable_bhs_transport();
                else rf::runtime_event("MPFINGERPRINT BHS transport hook group refused");
            }
        }
        binding = std::move(next);
        return support::success;
    });
}

std::uint32_t __stdcall prepare(const RoNFixesPluginHostV1* host) noexcept {
    return prepare_plugin(host, nullptr);
}

std::uint32_t __stdcall start(const RoNFixesPluginHostV1* host) noexcept {
    return support::prepare(host, [](const auto& api) {
        if (!binding) return static_cast<std::uint32_t>(rf::Status::invalid_request);
        binding->start(api);
        return support::success;
    });
}

std::uint32_t __stdcall status(const char* id) noexcept {
    if (!id || std::string_view(id) != feature_id) return RF_FEATURE_UNKNOWN;
    return binding ? RF_FEATURE_ACTIVE : RF_FEATURE_UNAVAILABLE;
}

void __stdcall abort_preparation() noexcept { binding.reset(); }

constexpr RoNFixesPluginV1 plugin{
    sizeof(RoNFixesPluginV1), feature_id, "1.0.0", 0, nullptr, nullptr,
    prepare, start, status, abort_preparation, features
};
}

#pragma comment(linker, "/EXPORT:RoNModBaseVirtualLobbyV1=_RoNModBaseVirtualLobbyV1@0")
extern "C" std::uint32_t __stdcall RoNModBaseVirtualLobbyV1() noexcept { return binding ? 1u : 0u; }

extern "C" const RoNFixesPluginV1* __stdcall RoNFixesGetPluginV1(void) { return &plugin; }

extern "C" std::uint32_t __stdcall RoNModBasePrepareHookGroupsV2(
    const RoNFixesPluginHostV1* host, const RONModBaseHookGroupHostV1*, const RONModBaseHookGroupHostV2* groups) noexcept {
    return prepare_plugin(host, groups);
}

extern "C" std::uint32_t __stdcall RoNModBasePluginBindBhsTransferV1(
    rf::multiplayer_fingerprint::ReadHostBhsBundle provider,
    rf::multiplayer_fingerprint::ConsumeWireBhsBundle consume) noexcept {
    return binding && binding->bind_bhs_transfer(provider, consume) ? 0u : 1u;
}

extern "C" std::uint32_t __stdcall RoNModBasePluginBindReplayLobbyV1(
    rf::multiplayer_fingerprint::ReadReplayOffer provider) noexcept {
    if (!binding) return 1;
    try {
        binding->bind_replay_lobby(provider);
        return 0;
    } catch (...) {
        return 1;
    }
}

extern "C" std::uint32_t __stdcall RoNModBasePluginBindBhsLobbyV1(
    rf::multiplayer_fingerprint::ReadBhsLobbyOffer provider,
    rf::multiplayer_fingerprint::ConsumeBhsLobbyOffer consume) noexcept {
    if (!binding) return 1;
    try {
        binding->bind_bhs_lobby(provider, consume);
        return 0;
    } catch (...) {
        return 1;
    }
}

extern "C" std::uint32_t __stdcall RoNModBasePluginConsumeReplayLobbyV1(const char* manifest,
                                                                      std::uint32_t size) noexcept {
    return binding && manifest && size == 64 && binding->consume_replay_lobby({manifest, size}) ? 1u : 0u;
}

extern "C" std::uint32_t __stdcall RoNModBasePluginReadReplaySimulationV1(std::uintptr_t game, char* output,
                                                                        std::uint32_t size) noexcept {
    if (!binding || !game || !output || size != rf::multiplayer_fingerprint::simulation_digest_size) return 0;
    const auto digest = binding->replay_simulation(game);
    if (digest.size() != size) return 0;
    std::memcpy(output, digest.data(), size);
    return 1;
}

extern "C" std::uint32_t __stdcall RoNModBasePluginReadHostAuthorityV1(std::uintptr_t game,
    rf::multiplayer_fingerprint::HostAuthority* role) noexcept {
    return binding && role && binding->read_host_authority(game, *role) ? 1u : 0u;
}
