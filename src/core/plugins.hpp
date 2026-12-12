#pragma once

#include "features.hpp"
#include <RoNFixes/plugins.h>
#include <windows.h>
#include <filesystem>
#include <memory>

namespace rf {
class Log;
struct HookRequest;

class NativePlugins {
    struct State;
    std::unique_ptr<State> state_;
public:
    NativePlugins(const std::filesystem::path& game, const std::filesystem::path& profile,
                  const std::filesystem::path& builtins, const std::filesystem::path& log,
                  std::uintptr_t restart_mapping, std::uintptr_t artifact_mapping);
    ~NativePlugins();
    void queue(void* image, HookRequest hook);
    void prepare(const Config& config, FeatureSnapshot& features, Log& log, bool fixture);
    void start(Log& log);
    void retain() noexcept;
    std::uint32_t status(std::string_view feature, std::uint32_t published) const noexcept;
    FARPROC find_export(std::string_view plugin, const char* name) const noexcept;
};
}
