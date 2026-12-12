#pragma once

#include "core/module.hpp"
#include "core/platform.hpp"
#include <RoNFixes/plugins.h>
#include <stdexcept>

namespace rf::plugin_support {
inline constexpr std::uint32_t success = static_cast<std::uint32_t>(Status::ok);

inline RoNFixesHookV1 hook(HMODULE image, const char* feature, const HookRequest& request) noexcept {
    return {sizeof(RoNFixesHookV1), image, request.rva, request.name.c_str(),
            request.feature_id.empty() ? feature : request.feature_id.c_str(), request.expected.data(),
            static_cast<std::uint32_t>(request.expected.size()),
            request.kind == HookKind::inline_hook ? RF_HOOK_INLINE : RF_HOOK_MID,
            request.destination, request.original_out};
}

inline std::uint32_t submit(const RoNFixesPluginHostV1& host, HMODULE image,
                            std::string_view default_feature, std::span<const HookRequest> requests) {
    const std::string feature(default_feature);
    for (const auto& request : requests) {
        const auto plan = hook(image, feature.c_str(), request);
        const auto status = host.submit_hook(host.context, &plan);
        if (status != success) return status;
    }
    return success;
}

inline HANDLE duplicate_mapping(std::uintptr_t borrowed) {
    HANDLE duplicate{};
    auto process = GetCurrentProcess();
    if (!DuplicateHandle(process, reinterpret_cast<HANDLE>(borrowed), process, &duplicate,
                         0, FALSE, DUPLICATE_SAME_ACCESS))
        throw std::runtime_error("Cannot duplicate plugin mapping");
    return duplicate;
}

template<class Callback>
std::uint32_t prepare(const RoNFixesPluginHostV1* host, Callback callback) noexcept {
    if (!host || host->size != sizeof(RoNFixesPluginHostV1) || !host->game_exe || !host->profile ||
        !host->log_path || !host->submit_hook)
        return static_cast<std::uint32_t>(Status::invalid_request);
    try {
        configure_runtime_log(host->log_path);
        return callback(*host);
    } catch (const std::exception& error) {
        runtime_event(error.what());
        return static_cast<std::uint32_t>(Status::hook_error);
    } catch (...) {
        return static_cast<std::uint32_t>(Status::internal_error);
    }
}

inline std::uint32_t prepare_fix(const RoNFixesPluginHostV1& host, std::string_view id,
                                 ModuleCheck (*check)(const BuildIdentity&),
                                 std::vector<HookRequest> (*hooks)(const BuildIdentity&)) {
    const auto identity = inspect_binary(host.game_exe);
    const auto result = check(identity);
    if (result.status != Status::ok) {
        runtime_event(std::string(id) + ": NOT ACTIVE: " + std::string(result.reason));
        return static_cast<std::uint32_t>(result.status);
    }
    return submit(host, GetModuleHandleW(nullptr), id, hooks(identity));
}

inline std::uint32_t __stdcall start(const RoNFixesPluginHostV1*) noexcept { return success; }
}
