#pragma once

#include "hooks/manager.hpp"
#include <windows.h>

namespace rf::ee2024::bhs_lobby_transport {

struct LobbyPlayers {
    std::uintptr_t setup{}, network{}, local{}, owner{};
};

struct Callbacks {
    void* context{};
    // Must require the game thread, exact authenticated lobby and owner, and
    // a current transfer agreement with peer. Neither address proves identity by itself.
    // Both callbacks must return without pumping the native network or task loop.
    bool (*authorized)(void*, const LobbyPlayers&, std::uintptr_t peer) noexcept{};
    // The packet is borrowed for this call. Copy anything needed after return.
    void (*receive)(void*, const LobbyPlayers&, std::uintptr_t sender,
                    std::span<const std::uint8_t> packet) noexcept{};
};

class Binding {
public:
    Binding() = default;
    ~Binding();
    Binding(const Binding&) = delete;
    Binding& operator=(const Binding&) = delete;

    // The caller submits these plans for CrossplayNetLib.dll and keeps this
    // binding alive until the hook is removed at a quiescent point.
    std::vector<HookRequest> prepare(HMODULE rise, HMODULE net, Callbacks callbacks);
    bool send(std::uintptr_t recipient, std::span<const std::uint8_t> packet) const noexcept;

private:
    static void receive(safetyhook::Context& context) noexcept;
    std::optional<LobbyPlayers> players(std::uintptr_t peer) const noexcept;

    static Binding* active_;
    std::uintptr_t rise_{}, net_{};
    Callbacks callbacks_{};
};

}
