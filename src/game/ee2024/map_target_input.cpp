#include "game/ee2024/map_target_input.hpp"

#include "game/ee2024/command_outbox.hpp"
#include "game/ee2024/local_game_message.hpp"
#include "game/ee2024/object_lifetimes.hpp"
#include "game/ee2024/selection_orders.hpp"
#include "hooks/preserve_thread_state.hpp"
#include "hooks/simulation.hpp"

#include <atomic>
#include <cstring>
#include <utility>

namespace rf::map_target_input {
namespace {

constexpr char feature[] = "map_target_input";
constexpr std::uintptr_t console_rva = 0x806210, options_rva = 0x806204;
constexpr std::uintptr_t player_preferences_rva = 0xacd064, active_minimap_rva = 0xa399ac;
constexpr std::uint32_t main_cleanup = 0x3cd8c8, minimap_exit = 0x4c76e7;
constexpr std::uintptr_t right_click_rva = 0x3c4e70;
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

bool on_world(const command_outbox::LocalSession& session, int x, int y) noexcept {
    return session.game && x >= 0 && y >= 0 && x < 768LL * read<int>(session.world) &&
        y < 768LL * read<int>(session.world + 4);
}

RONModBaseMapTargetInputV2 projected(const RONModBaseMapTargetInputV1& input, std::uint64_t revision) noexcept {
    return {sizeof(RONModBaseMapTargetInputV2), input.surface, input.world_x, input.world_y,
        RONMODBASE_MAP_TARGET_PROJECTED, input.world_x, input.world_y, -1, -1, 0, 0, revision};
}

struct NativeClick {
    std::uintptr_t base;
    command_outbox::LocalSession session;
    std::uintptr_t primary_group;
    std::uint32_t stamp;
    std::uint32_t options;
    RONModBaseMapTargetInputV2 input;
    const void* last_group{};
    bool captured{};
    bool other_command{};
    bool cancelled{};

    bool open() const noexcept {
        const auto& lifetimes = object_lifetimes::live_state();
        return !cancelled && lifetimes.revision() == input.world_revision &&
            object_lifetimes::on_world_thread(reinterpret_cast<const void*>(session.game)) &&
            command_outbox::local_session(base) == session &&
            read<std::uint32_t>(base + command_outbox::stamp_rva) == stamp;
    }
};

thread_local NativeClick* active_click{};

void classify_native_click(NativeClick& click, std::uintptr_t console, std::uintptr_t implementation) {
    using NativeRightClick = void (__thiscall *)(std::uintptr_t);
    active_click = &click;
    // Drop the borrowed gesture even if a native exception leaves RightClick.
    __try { reinterpret_cast<NativeRightClick>(implementation)(console); }
    __finally { active_click = nullptr; }
}

std::uint32_t native_point_size(std::uint8_t opcode) noexcept {
    switch (opcode) {
    case 0x07: return 22;
    case 0x08: return 26;
    case 0x09:
    case 0x0a: return 10;
    case 0x0b: return 25;
    case 0x16: return 17;
    default: return 0;
    }
}

void minimap_bridge(safetyhook::Context& context) noexcept {
    if (const auto* dispatch = active.load(std::memory_order_acquire)) dispatch->minimap(context);
}

}

void observe_group(void* package, const void* group) noexcept {
    auto* click = active_click;
    if (click && package == reinterpret_cast<void*>(click->base + command_outbox::package_rva))
        click->last_group = group;
}

bool capture_command(void* package, const std::uint8_t* payload, std::int16_t size) noexcept {
    auto* click = active_click;
    if (!click || package != reinterpret_cast<void*>(click->base + command_outbox::package_rva)) return false;
    const auto* group = std::exchange(click->last_group, nullptr);
    if (!payload || size <= 0 || !click->open()) return false;
    const bool primary = reinterpret_cast<std::uintptr_t>(group) == click->primary_group;
    if (click->captured) return primary && (click->options & RONMODBASE_MAP_CAPTURE_SELECTION_FOLLOWUPS);
    const bool allowed = primary || (!group && (click->options & RONMODBASE_MAP_CAPTURE_WITHOUT_GROUP));

    const auto opcode = payload[0];
    const bool object = opcode == 0x1c && size == 25;
    const auto point_size = native_point_size(opcode);
    const bool point = point_size && static_cast<std::uint32_t>(size) == point_size;
    const auto address = reinterpret_cast<std::uintptr_t>(payload);
    if (!allowed || (!object && !point)) {
        // Vanilla can set this selection flag before choosing the target.
        const bool preliminary_unitmask = primary && opcode == 0x20 && size == 9 &&
            read<std::uint32_t>(address + 1) == 0x40000 && read<std::uint32_t>(address + 5) == 1;
        click->other_command |= !preliminary_unitmask;
        return false;
    }

    const auto first = read<std::int32_t>(address + 1);
    const auto second = read<std::int32_t>(address + 5);
    auto& input = click->input;
    if (object) {
        const auto position = selection_orders::target_position(click->base, object_lifetimes::live_state(), second, first);
        if (position && on_world(click->session, position->x, position->y)) {
            input.anchor_kind = RONMODBASE_MAP_TARGET_NATIVE_OBJECT;
            input.anchor_x = position->x;
            input.anchor_y = position->y;
            input.target_owner = second;
            input.target_slot = first;
            input.target_uid = position->identity.uid;
            input.target_generation = position->identity.generation;
        }
    } else if (on_world(click->session, first, second)) {
        input.anchor_kind = RONMODBASE_MAP_TARGET_NATIVE_POSITION;
        input.anchor_x = first;
        input.anchor_y = second;
    }
    click->captured = input.anchor_kind != RONMODBASE_MAP_TARGET_PROJECTED;
    click->other_command |= !click->captured;
    return click->captured;
}

Dispatch::~Dispatch() {
    auto* current = this;
    active.compare_exchange_strong(current, nullptr, std::memory_order_release, std::memory_order_relaxed);
}

void Dispatch::add(const RONModBaseMapTargetListenerV1& listener) { listeners_.push_back({listener, {}}); }

void Dispatch::add(const RONModBaseMapTargetListenerV2& listener) { listeners_.push_back({{}, listener}); }

void Dispatch::attach(std::uintptr_t base) noexcept {
    image_ = base;
    active.store(this, std::memory_order_release);
}

bool Dispatch::handle(const RONModBaseMapTargetInputV1& input, std::uintptr_t click_console) const noexcept {
    const auto session = command_outbox::local_session(image_);
    if (!on_world(session, input.world_x, input.world_y)) return false;
    if (active_click) {
        active_click->cancelled = true;
        return false;
    }

    constexpr auto valid_capture_flags = RONMODBASE_MAP_CAPTURE_SELECTION | RONMODBASE_MAP_CAPTURE_WITHOUT_GROUP |
        RONMODBASE_MAP_CAPTURE_SELECTION_FOLLOWUPS;
    for (const auto& listener : listeners_) {
        if (listener.projected.target) {
            const auto* message = [&] {
                const PreserveThreadState preserve;
                const LocalSelectionScope selection{image_};
                return listener.projected.target(listener.projected.context, &input);
            }();
            if (!message) continue;
            show_local_game_message(image_, message);
            return true;
        }
        const auto options = [&] {
            const PreserveThreadState preserve;
            const LocalSelectionScope selection{image_};
            try { return listener.native.arm(listener.native.context, &input); }
            catch (...) { return std::uint32_t{}; }
        }();
        if (!(options & RONMODBASE_MAP_CAPTURE_SELECTION) || (options & ~valid_capture_flags)) continue;

        const auto& lifetimes = object_lifetimes::live_state();
        auto native = projected(input, lifetimes.revision());
        const auto group = selection_orders::primary_group(image_, session.seat);
        if (click_console && group &&
            object_lifetimes::on_world_thread(reinterpret_cast<const void*>(session.game))) {
            NativeClick click{image_, session, group, read<std::uint32_t>(image_ + command_outbox::stamp_rva), options, native};
            try { classify_native_click(click, click_console, image_ + right_click_rva); }
            catch (...) { click.cancelled = true; }
            if (click.open() && (click.captured || !click.other_command)) {
                native = click.input;
                if (native.anchor_kind == RONMODBASE_MAP_TARGET_NATIVE_OBJECT) {
                    const auto current = selection_orders::target_position(image_, lifetimes,
                        native.target_owner, native.target_slot);
                    if (!current || current->identity.uid != native.target_uid ||
                        (native.target_generation && current->identity.generation != native.target_generation)) {
                        native = projected(input, click.input.world_revision);
                        native.anchor_kind = RONMODBASE_MAP_TARGET_UNAVAILABLE;
                    }
                }
            } else {
                native.anchor_kind = RONMODBASE_MAP_TARGET_UNAVAILABLE;
            }
        }
        const PreserveThreadState preserve;
        const LocalSelectionScope selection{image_};
        try {
            if (const auto* message = listener.native.target(listener.native.context, &native))
                show_local_game_message(image_, message);
        } catch (...) {}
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
                read<int>(console + 0x310), read<int>(console + 0x314)}, read<int>(console + 0x2f0) ? console : 0))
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

HookRequest Dispatch::native_target_guard() {
    return {"main map native right click", 0x3cd5a0, {0xe8,0xcb,0x78,0xff,0xff}, HookKind::guard,
        nullptr, nullptr, feature, "ronmodbase"};
}

}
