#pragma once

#include "core/module.hpp"
#include <RoNFixes/plugins.h>
#include <filesystem>
#include <memory>

namespace rf::multiplayer_fingerprint {
struct State;

class Binding {
    std::unique_ptr<State> state_;
public:
    Binding();
    ~Binding();
    std::vector<HookRequest> prepare(HMODULE proxy, HMODULE sdk, const RoNFixesPluginHostV1& host);
    std::vector<HookRequest> start_hooks() const;
    void start(const RoNFixesPluginHostV1& host);
};
}
