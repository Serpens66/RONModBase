#pragma once

#include "features.hpp"
#include <RoNFixes/plugins.h>
#include <RoNFixes/native_hooks.h>
#include <RoNFixes/settings_ui.h>
#include <RoNFixes/xml_paths.h>
#include <windows.h>
#include <filesystem>
#include <memory>
#include <span>

namespace rf {
class Log;
struct HookRequest;
struct WorkshopPlan;

class NativePlugins {
    struct State;
    std::unique_ptr<State> state_;
public:
    NativePlugins(const std::filesystem::path& game, const std::filesystem::path& profile,
                  const std::filesystem::path& builtins, const std::filesystem::path& log,
                  std::uintptr_t restart_mapping, std::uintptr_t artifact_mapping);
    ~NativePlugins();
    bool preparing_plugin() const noexcept;
    std::uint32_t request_territory_budget(void* image, std::uint32_t blocks, std::uint32_t* accepted);
    std::uint32_t subscribe_xml_path(void* image, RONModBaseResolveXmlPathV1Fn resolve);
    void queue(void* image, HookRequest hook);
    std::uint32_t try_queue_shared_group(void* image, std::span<HookRequest> hooks);
    std::uint32_t try_queue_shared(void* image, HookRequest hook, bool replace);
    void prepare(Config& config, FeatureSnapshot& features, Log& log, bool fixture, const WorkshopPlan* workshop);
    void start(Log& log);
    void retain() noexcept;
    void start_context_callbacks(Log& log);
    void* begin_context(const char* mode) noexcept;
    std::uint32_t query_hooks(std::uintptr_t image, std::uint32_t rva, std::uint32_t length,
                              RONModBaseNativeHookV1* entries, std::uint32_t capacity, std::uint32_t& count);
    std::uint32_t check_hooks();
    std::uint32_t status(std::string_view feature, std::uint32_t published) const noexcept;
    bool settings_editor(std::uint32_t index, RONModBaseLoadedPluginSettingsV1& entry) const noexcept;
    FARPROC find_export(std::string_view plugin, const char* name) const noexcept;
};
}
