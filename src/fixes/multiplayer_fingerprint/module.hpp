#pragma once

#include "core/module.hpp"
#include "bhs_lobby.hpp"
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
    std::vector<HookRequest> bhs_transport_hooks(HMODULE net);
    void enable_bhs_transport() noexcept;
    void start(const RoNFixesPluginHostV1& host);
    void bind_replay_lobby(ReadReplayOffer provider);
    void bind_bhs_lobby(ReadBhsLobbyOffer provider, ConsumeBhsLobbyOffer consume);
    bool bind_bhs_transfer(ReadHostBhsBundle provider, ConsumeWireBhsBundle consume) noexcept;
    bool consume_replay_lobby(std::string_view manifest) noexcept;
    std::string_view replay_simulation(std::uintptr_t game) const noexcept;
    bool read_host_authority(std::uintptr_t game, HostAuthority& role) const noexcept;
};
}
