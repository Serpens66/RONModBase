#include "game/ee2024/map_target_input.hpp"

#include "game/ee2024/command_outbox.hpp"
#include "game/ee2024/local_game_message.hpp"
#include "hooks/preserve_thread_state.hpp"
#include "hooks/simulation.hpp"

#include <atomic>
#include <cstring>

namespace rf::map_target_input {
namespace {

constexpr char feature[] = "map_target_input";
constexpr std::uintptr_t console_rva = 0x806210, options_rva = 0x806204;
constexpr std::uintptr_t player_preferences_rva = 0xacd064, active_minimap_rva = 0xa399ac;
constexpr std::uint32_t main_cleanup = 0x3cd8c8, minimap_exit = 0x4c76e7;
std::atomic<Dispatch*> active;

template<class T>
T read(std::uintptr_t address) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof value);
    return value;
}

void main_bridge(safetyhook::Context& context) noexcept {
    if (const auto* dispatch = active.load(std::memory_order_acquire)) dispatch->main_map(context);
}

void minimap_bridge(safetyhook::Context& context) noexcept {
    if (const auto* dispatch = active.load(std::memory_order_acquire)) dispatch->minimap(context);
}

}

Dispatch::~Dispatch() {
    auto* current = this;
    active.compare_exchange_strong(current, nullptr, std::memory_order_release, std::memory_order_relaxed);
}

void Dispatch::attach(std::uintptr_t base) noexcept {
    image_ = base;
    active.store(this, std::memory_order_release);
}

bool Dispatch::handle(const RONModBaseMapTargetInputV1& input) const noexcept {
    const auto session = command_outbox::local_session(image_);
    if (!session.game || input.world_x < 0 || input.world_y < 0 ||
        input.world_x >= 768LL * read<int>(session.world) ||
        input.world_y >= 768LL * read<int>(session.world + 4)) return false;
    const PreserveThreadState preserve;
    for (const auto& listener : listeners_) {
        const auto* message = [&] {
            const LocalSelectionScope selection{image_};
            return listener.target(listener.context, &input);
        }();
        if (!message) continue;
        show_local_game_message(image_, message);
        return true;
    }
    return false;
}

void Dispatch::main_map(safetyhook::Context& context) const noexcept {
    const auto console = read<std::uintptr_t>(image_ + console_rva);
    const auto options = read<std::uintptr_t>(image_ + options_rva);
    if (!console || console != context.edi || !options || read<int>(options + 0x24) ||
        (read<unsigned>(image_ + player_preferences_rva) & 0x400)) return;
    if (handle({sizeof(RONModBaseMapTargetInputV1), RONMODBASE_MAP_TARGET_MAIN,
                read<int>(console + 0x310), read<int>(console + 0x314)}))
        context.eip = image_ + main_cleanup;
}

void Dispatch::minimap(safetyhook::Context& context) const noexcept {
    const auto map = read<std::uintptr_t>(image_ + active_minimap_rva);
    if (!map || !context.esp || read<std::uintptr_t>(context.esp + 0x0c) != map) return;
    if (handle({sizeof(RONModBaseMapTargetInputV1), RONMODBASE_MAP_TARGET_MINIMAP,
                static_cast<std::int32_t>(context.esi), static_cast<std::int32_t>(context.edi)}))
        context.eip = image_ + minimap_exit;
}

std::array<HookRequest, 4> Dispatch::plans(std::uintptr_t base) {
    std::vector<std::uint8_t> minimap_bytes{0x6a, 0x10, 0xff, 0x15, 0, 0, 0, 0};
    const auto key_state_import = base + 0x6c53e8;
    std::memcpy(minimap_bytes.data() + 4, &key_state_import, sizeof key_state_import);
    return {{
        {"main map target gesture", 0x3cd595, {0x83,0xbf,0xf0,0x02,0,0,0}, HookKind::mid_hook,
            reinterpret_cast<void*>(main_bridge), nullptr, feature, "ronmodbase"},
        {"minimap target gesture", 0x4c725f, std::move(minimap_bytes), HookKind::mid_hook,
            reinterpret_cast<void*>(minimap_bridge), nullptr, feature, "ronmodbase"},
        {"main map target cleanup", main_cleanup,
            {0xc7,0x87,0xdc,0x02,0,0,0,0,0,0,0xc7,0x87,0xf0,0x02,0,0,0,0,0,0,0x5f,0x5e,0x8b,0xe5,0x5d,0xc2,0x08,0},
            HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"minimap target return", minimap_exit, {0x5f,0x5e,0x8b,0xe5,0x5d,0xc2,0x08,0},
            HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}

}
