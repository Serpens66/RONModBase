#pragma once

#include "core/module.hpp"
#include "replay_lobby.hpp"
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
    void bind_replay_lobby(ReadReplayOffer provider);
    bool consume_replay_lobby(std::string_view manifest) noexcept;
    std::string_view replay_simulation(std::uintptr_t game) const noexcept;
    bool read_host_authority(std::uintptr_t game, HostAuthority& role) const noexcept;
};
}
