#include "bhs_lobby_transport.hpp"

#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "hooks/preserve_thread_state.hpp"
#include "mods/bhs_lobby_transfer.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>

namespace rf::ee2024::bhs_lobby_transport {
namespace {

// The private wire discriminator is outside both the CrossplayNetLib
// 0x80–0x88 types and the Rise switch, which masks only the 0x40 relay bit.
constexpr std::uint8_t discriminator = 0xf0;
constexpr std::size_t packet_limit = 1024;
constexpr std::uint32_t fifo_arguments = 0x19ea8;
constexpr std::uint32_t receive_cleanup = 0x19ef4;
constexpr std::uint32_t send_entry = 0x177f0;
constexpr std::array<std::uint8_t, 9> send_guard{0x55, 0x8b, 0xec, 0x64, 0xa1, 0, 0, 0, 0};
constexpr std::uint32_t current_setup = 0x8ab3a0;
constexpr std::uint32_t current_network = 0xa335c8;
constexpr std::uint32_t setup_vtable = 0x73ab44;
constexpr std::uint32_t network_vtable = 0x7637c;
constexpr std::uint32_t player_vtable = 0x77c98;

bool read_at(std::uintptr_t address, void* output, std::size_t size) noexcept {
    SIZE_T read{};
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
                                        output, size, &read) && read == size;
}

template<class T> T read_at(std::uintptr_t address) noexcept {
    T value{};
    if (!read_at(address, &value, sizeof(value))) return {};
    return value;
}

}

Binding* Binding::active_{};

Binding::~Binding() {
    if (active_ == this) active_ = nullptr;
}

std::vector<HookRequest> Binding::prepare(HMODULE rise, HMODULE net, Callbacks callbacks) {
    if (active_ || !rise || !net || !callbacks.authorized || !callbacks.receive ||
        !is_ee2024(inspect_binary(module_path(rise))) || !is_ee2024_net(inspect_binary(module_path(net))))
        throw std::runtime_error("Unsupported BHS lobby transport binding");

    // EDI = bytes, EBX = matched sender, ESI = CrossplayNetLibSys,
    // [EBP+0x24] = size. The displaced pushes have no incoming branch.
    // For our frames, jump before the native String and SEH teardown.
    std::vector<HookRequest> requests{
        {"bhs_lobby_receive", fifo_arguments, {0x51, 0x53, 0xff, 0x75, 0x24},
         HookKind::mid_hook, reinterpret_cast<void*>(receive)},
        {"bhs_lobby_receive_cleanup", receive_cleanup, {0xc6, 0x45, 0xfc, 0x00, 0x8d, 0x4d, 0xdc}, HookKind::guard},
        {"bhs_lobby_send", send_entry, {send_guard.begin(), send_guard.end()}, HookKind::guard}
    };
    rise_ = reinterpret_cast<std::uintptr_t>(rise);
    net_ = reinterpret_cast<std::uintptr_t>(net);
    callbacks_ = callbacks;
    active_ = this;
    return requests;
}

std::optional<LobbyPlayers> Binding::players(std::uintptr_t peer) const noexcept {
    if (!peer || active_ != this) return std::nullopt;
    const auto setup = read_at<std::uintptr_t>(rise_ + current_setup);
    const auto network = read_at<std::uintptr_t>(rise_ + current_network);
    std::uint32_t flags{};
    if (!setup || !network || read_at<std::uintptr_t>(setup) != rise_ + setup_vtable ||
        !read_at(setup + 0x1f24, &flags, sizeof(flags)) || (flags & 2) ||
        read_at<std::uintptr_t>(network) != net_ + network_vtable)
        return std::nullopt;

    const auto count = read_at<std::uint32_t>(network + 4);
    const auto local = read_at<std::uintptr_t>(network + 0x28);
    const auto owner = read_at<std::uintptr_t>(network + 0x2c);
    if (!count || count > 8 || !local || !owner || peer == local) return std::nullopt;

    bool found_local = false, found_owner = false, found_peer = false;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto player = read_at<std::uintptr_t>(network + 8 + 4 * i);
        if (!player || read_at<std::uintptr_t>(player) != net_ + player_vtable) return std::nullopt;
        found_local |= player == local;
        found_owner |= player == owner;
        found_peer |= player == peer;
    }
    if (!found_local || !found_owner || !found_peer) return std::nullopt;
    const LobbyPlayers current{setup, network, local, owner};
    if (!callbacks_.authorized(callbacks_.context, current, peer)) return std::nullopt;
    return current;
}

void Binding::receive(safetyhook::Context& context) noexcept {
    const auto* binding = active_;
    if (!binding) return;
    const PreserveThreadState native_state;
    const auto size = read_at<std::uint32_t>(context.ebp + 0x24);
    if (!size || read_at<std::uint8_t>(context.edi) != discriminator) return;

    // Consume every private frame before the uncapped native FIFO copy,
    // including incomplete frames and those outside the authenticated lobby.
    context.eip = binding->net_ + receive_cleanup;
    if (size <= 1 || size > packet_limit) return;
    std::array<std::uint8_t, packet_limit> buffer;
    const auto packet = std::span(buffer).first(size - 1);
    if (!read_at(context.edi + 1, packet.data(), packet.size()) ||
        !mods::bhs_lobby_transfer::is_transfer_packet(packet)) return;
    const auto current = binding->players(context.ebx);
    if (!current || current->network != context.esi) return;
    binding->callbacks_.receive(binding->callbacks_.context, *current, context.ebx, packet);
}

bool Binding::send(std::uintptr_t recipient, std::span<const std::uint8_t> packet) const noexcept {
    if (packet.size() >= packet_limit || !mods::bhs_lobby_transfer::is_transfer_packet(packet)) return false;
    const auto current = players(recipient);
    if (!current || !read_at<std::uintptr_t>(recipient + 0x24) ||
        read_at<std::array<std::uint8_t, send_guard.size()>>(net_ + send_entry) != send_guard)
        return false;

    std::array<std::uint8_t, packet_limit> framed;
    framed.front() = discriminator;
    std::ranges::copy(packet, framed.begin() + 1);
    // The native send checks the active Crossplay state and resolves the
    // recipient's game-network endpoint. A false result leaves transfer pending.
    using NativeSend = bool (__thiscall *)(void*, std::uint8_t*, int, const void*, int);
    try {
        return reinterpret_cast<NativeSend>(net_ + send_entry)(reinterpret_cast<void*>(current->network), framed.data(),
            static_cast<int>(packet.size() + 1), reinterpret_cast<const void*>(recipient), 1);
    } catch (...) {
        return false;
    }
}

}
