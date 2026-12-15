#include "game/ee2024/minimap_blip_filter.hpp"
#include "game/ee2024/command_outbox.hpp"
#include "game/ee2024/object_lifetimes.hpp"
#include "game/ee2024/local_game_message.hpp"
#include "game/ee2024/selection_call.hpp"
#include "hooks/preserve_thread_state.hpp"
#include "hooks/simulation.hpp"

#include <atomic>
#include <cstring>

namespace rf::minimap_blip_filter {
namespace {

constexpr std::uint32_t add_blip_rva = 0x4ce500;
constexpr std::uint32_t native_left_click = 0x415390, native_right_click = 0x1d760;
constexpr std::uintptr_t scene_rva = 0x80620c, options_rva = 0x806204;
constexpr std::uintptr_t render_blips_rva = 0x4cc700;
constexpr unsigned render_blips_call = 0x4c846c, render_blips_vslot = 0x424;
constexpr std::uintptr_t sound_global_rva = 0xab1b20, play_sound_rva = 0x57f770;
constexpr int feedback_sound = 0x25;
constexpr std::size_t native_arguments = 9 * sizeof(std::uint32_t);
constexpr std::size_t type_pointer_offset = 0x18;
constexpr std::size_t type_id_offset = 4;
constexpr std::size_t first_passenger_offset = 0x28;
constexpr std::uintptr_t mouse_window_rva = 0x64ede0, mouse_window_recurse_rva = 0x64f1e0;
constexpr std::uintptr_t mouse_nonclient_rva = 0xa333bc, mouse_capture_rva = 0xa334f4, nc_capture_rva = 0xa334f0;
constexpr std::uintptr_t active_minimap_rva = 0xa399ac, console_rva = 0x806210;
constexpr std::uintptr_t minimap_vtable_rva = 0x73b058, iface_button_vtable_rva = 0x722fe8;
std::atomic<Dispatch*> active;

struct RenderPass {
    const Dispatch* dispatcher{};
    std::uintptr_t map{};
    const command_outbox::LocalSession& local;
    std::uint64_t revision{};
};

thread_local const RenderPass* marker_pass{};

class MarkerScope {
public:
    explicit MarkerScope(const RenderPass& pass) noexcept : old_(marker_pass) { marker_pass = &pass; }
    ~MarkerScope() { marker_pass = old_; }
private:
    const RenderPass* old_;
};

template<class T>
T read(std::uintptr_t address, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof(value));
    return value;
}

template<int Direction, std::uint32_t Original>
void __fastcall click_button(void* pane, void*, void* button) noexcept {
    const auto* dispatch = active.load(std::memory_order_acquire);
    if (dispatch && dispatch->click(pane, button, Direction)) return;
    const auto image = dispatch ? dispatch->image() : reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    using Native = void(__thiscall*)(void*, void*);
    reinterpret_cast<Native>(image + Original)(pane, button);
}

void* __cdecl pick_floating(int* x, int* y, int ignore_capture) noexcept {
    if (const auto* dispatch = active.load(std::memory_order_acquire))
        return dispatch->pick_floating_button(x, y, ignore_capture);
    using Native = void*(__cdecl*)(int*, int*, int);
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    return reinterpret_cast<Native>(base + mouse_window_rva)(x, y, ignore_capture);
}

void __fastcall observed_blips(void* map, void*) {
    const auto address = reinterpret_cast<std::uintptr_t>(map);
    const auto render = read<Dispatch::NativeRender>(read<std::uintptr_t>(address, 0), render_blips_vslot);
    const auto* dispatch = active.load(std::memory_order_acquire);
    if (dispatch && reinterpret_cast<std::uintptr_t>(render) == dispatch->image() + render_blips_rva)
        dispatch->observe_render(map, render);
    else
        render(map);
}

std::vector<std::uint8_t> address_bytes(std::uintptr_t address) {
    std::vector<std::uint8_t> bytes(sizeof(address));
    std::memcpy(bytes.data(), &address, bytes.size());
    return bytes;
}

template<std::uint32_t Site, std::uint32_t Category>
void filter_call(safetyhook::Context& context) noexcept {
    if (const auto* dispatch = active.load(std::memory_order_acquire)) dispatch->apply(context, Site, Category);
}

template<std::uint32_t Site, std::uint32_t Category>
HookRequest plan(const char* name) {
    std::vector<std::uint8_t> expected{0xe8, 0, 0, 0, 0};
    constexpr auto displacement = add_blip_rva - (Site + 5);
    std::memcpy(expected.data() + 1, &displacement, sizeof(displacement));
    return {name, Site, std::move(expected), HookKind::mid_hook,
            reinterpret_cast<void*>(filter_call<Site, Category>), nullptr, "minimap_blip_categories", "ronmodbase"};
}

}

Dispatch::~Dispatch() {
    auto* current = this;
    active.compare_exchange_strong(current, nullptr, std::memory_order_release, std::memory_order_relaxed);
}

void Dispatch::add(const RONModBaseMinimapBlipFilterV1& filter) { filters_.push_back(filter); }
void Dispatch::remove_last() noexcept { filters_.pop_back(); }

const std::string* Dispatch::button_owner(std::wstring_view name) const noexcept {
    const auto found = buttons_.find(name);
    return found == buttons_.end() ? nullptr : &found->second.owner;
}

void Dispatch::add_button(std::wstring_view name, const RONModBaseMinimapControlV1& control,
                          std::string owner, bool floating) {
    buttons_.emplace(name, Button{control.context, control.click, std::move(owner), floating});
}

void Dispatch::remove_button(std::wstring_view name) noexcept {
    const auto found = buttons_.find(name);
    if (found != buttons_.end()) buttons_.erase(found);
}

const Dispatch::Button* Dispatch::find_button(void* pane, void* button) const noexcept {
    if (!pane || !button) return nullptr;
    const auto address = reinterpret_cast<std::uintptr_t>(button);
    if (read<int>(address, 0x0c) != -1 || read<void*>(address, 0x74) != pane) return nullptr;
    const auto length = read<std::uint16_t>(address, 0x18);
    if (!length || length > 63) return nullptr;
    using Text = const wchar_t*(__thiscall*)(const void*);
    const auto name = reinterpret_cast<Text>(image_ + 0x61f0a0)(reinterpret_cast<const void*>(address + 0x10));
    if (!name) return nullptr;
    const auto found = buttons_.find(std::wstring_view(name, length));
    return found == buttons_.end() ? nullptr : &found->second;
}

bool Dispatch::click(void* pane, void* button, int direction) const noexcept {
    const PreserveThreadState preserve;
    const auto* found = find_button(pane, button);
    if (!found) return false;
    const auto* message = [&] {
        const LocalSelectionScope selection{image_};
        return found->click(found->context, direction);
    }();
    if (!message) return false;
    if (direction == 1) {
        using Play = int(__thiscall*)(void*, int);
        reinterpret_cast<Play>(image_ + play_sound_rva)(reinterpret_cast<void*>(image_ + sound_global_rva), feedback_sound);
    }
    if (const auto scene = read<std::uintptr_t>(image_ + scene_rva, 0))
        *reinterpret_cast<std::uint8_t*>(scene + 0x22e) = 1;
    show_local_game_message(image_, message);
    return true;
}

void* Dispatch::pick_floating_button(int* x, int* y, int ignore_capture) const noexcept {
    using Native = void*(__cdecl*)(int*, int*, int);
    auto pane_x = *x, pane_y = *y;
    const auto native_result = reinterpret_cast<Native>(image_ + mouse_window_rva)(x, y, ignore_capture);
    if (!native_result || native_result != read<void*>(image_ + console_rva, 0) ||
        read<void*>(image_ + mouse_capture_rva, 0) || read<void*>(image_ + nc_capture_rva, 0)) return native_result;

    const auto map = read<std::uintptr_t>(image_ + active_minimap_rva, 0);
    if (!map) return native_result;
    const auto pane = read<std::uintptr_t>(map, 0x74);
    if (!pane || read<std::uintptr_t>(pane, 0) != image_ + minimap_vtable_rva) return native_result;
    const auto count = read<int>(pane, 0x84);
    const auto* children = read<void* const*>(pane, 0x90);
    if (count <= 0 || count > read<int>(pane, 0x88) || !children) return native_result;

    const PreserveThreadState preserve;
    const auto original_nonclient = read<int>(image_ + mouse_nonclient_rva, 0);
    using Enabled = int(__thiscall*)(void*);
    using Localize = void(__thiscall*)(void*, int*, int*);
    reinterpret_cast<Localize>(image_ + 0x6539c0)(reinterpret_cast<void*>(pane), &pane_x, &pane_y);
    using Recurse = void*(__cdecl*)(void*, int*, int*);
    const auto enabled = reinterpret_cast<Enabled>(image_ + 0x2a390);
    const auto recurse = reinterpret_cast<Recurse>(image_ + mouse_window_recurse_rva);
    for (int i = 0; i < count; ++i) {
        auto* button = children[i];
        const auto address = reinterpret_cast<std::uintptr_t>(button);
        if (!address || read<std::uintptr_t>(address, 0) != image_ + iface_button_vtable_rva) continue;
        const auto* found = find_button(reinterpret_cast<void*>(pane), button);
        if (!found || !found->floating || !enabled(button)) continue;
        auto button_x = pane_x, button_y = pane_y;
        // IFaceMiniMap attaches these buttons as native children, including
        // XML entries with CHILD="0". Native recursion uses the pane-local
        // point for children and the stock lookup's original pixels otherwise.
        if (recurse(button, &button_x, &button_y) == button && !read<int>(image_ + mouse_nonclient_rva, 0)) {
            *x = button_x;
            *y = button_y;
            return button;
        }
    }
    std::memcpy(reinterpret_cast<void*>(image_ + mouse_nonclient_rva), &original_nonclient, sizeof original_nonclient);
    return native_result;
}

std::array<HookRequest, 5> Dispatch::floating_button_plans(std::uintptr_t base) {
    const auto call = [base](const char* name, unsigned site) {
        return HookRequest{name, site, selection_call::bytes(base + site, base + mouse_window_rva),
            HookKind::bytes, nullptr, nullptr, "floating_minimap_controls", "ronmodbase",
            selection_call::bytes(base + site, reinterpret_cast<std::uintptr_t>(pick_floating))};
    };
    return {{call("floating button mouse move", 0x149596), call("floating button left down", 0x149674),
        call("floating button left up", 0x14977b), call("floating button right down", 0x149931),
        call("floating button right up", 0x1499bb)}};
}

std::array<HookRequest, 2> Dispatch::button_plans(std::uintptr_t base) {
    return {{
        {"minimap_left_button", 0x73b300, address_bytes(base + native_left_click), HookKind::bytes, nullptr,
         nullptr, "minimap_controls", "ronmodbase", address_bytes(reinterpret_cast<std::uintptr_t>(
            click_button<1, native_left_click>))},
        {"minimap_right_button", 0x73b330, address_bytes(base + native_right_click), HookKind::bytes, nullptr,
         nullptr, "minimap_controls", "ronmodbase", address_bytes(reinterpret_cast<std::uintptr_t>(
            click_button<-1, native_right_click>))},
    }};
}

void Dispatch::attach(std::uintptr_t base) noexcept {
    image_ = base;
    active.store(this, std::memory_order_release);
}

void Dispatch::notify(const RONModBaseMinimapMarkerEventV1& event) const noexcept {
    const PreserveThreadState preserve;
    for (const auto& subscriber : observers_) {
        try { subscriber.observe(subscriber.context, &event); }
        catch (...) {}
    }
}

void Dispatch::observe_render(void* map, NativeRender original) const {
    // A nested draw is never part of the outer world-map pass.
    const auto address = reinterpret_cast<std::uintptr_t>(map);
    const auto local = command_outbox::local_session(image_);
    if (observers_.empty() || marker_pass || address != read<std::uintptr_t>(image_ + active_minimap_rva, 0) ||
        !local.game || !object_lifetimes::on_world_thread(reinterpret_cast<const void*>(local.game))) {
        const RenderPass hidden{nullptr, 0, local, 0};
        const MarkerScope scope{hidden};
        original(map);
        return;
    }

    const RenderPass notification{nullptr, 0, local, 0};
    const MarkerScope notification_scope{notification};
    auto& world = object_lifetimes::live_state();
    const auto revision = world.revision();
    const auto scene = read<std::uintptr_t>(image_ + scene_rva, 0);
    const auto options = read<std::uintptr_t>(image_ + options_rva, 0);
    const auto dirty = [scene] {
        return scene && (read<std::uint8_t>(scene, 0x229) || read<std::uint8_t>(scene, 0x22c) ||
                         read<std::uint8_t>(scene, 0x22e));
    };
    const bool dirty_at_enter = dirty();
    const bool selecting = options && read<int>(options, 0x24);
    RONModBaseMinimapMarkerEventV1 event{};
    event.size = sizeof(event);
    event.stage = RONMODBASE_MINIMAP_MARKER_BEGIN;
    event.world_revision = revision;
    event.player = local.owner;
    notify(event);
    {
        const RenderPass pass{this, address, local, revision};
        const MarkerScope scope{pass};
        original(map);
    }
    event.stage = RONMODBASE_MINIMAP_MARKER_END;
    if (command_outbox::local_session(image_) == local && world.revision() == revision &&
        read<std::uintptr_t>(image_ + scene_rva, 0) == scene &&
        read<std::uintptr_t>(image_ + options_rva, 0) == options &&
        read<std::uintptr_t>(image_ + active_minimap_rva, 0) == address) {
        // Units rebuild every pass. A depth change can mark the full map dirty
        // inside render_blips. Selection mode refreshes layers 1, 2 and 4.
        event.rebuilt_layers = (dirty_at_enter || dirty()) ? 0x1f : (selecting ? 0x1e : 0x08);
    }
    notify(event);
}

HookRequest Dispatch::observation_plan(std::uintptr_t base) {
    std::vector<std::uint8_t> replacement{0xe8, 0, 0, 0, 0, 0x90};
    const auto displacement = reinterpret_cast<std::uintptr_t>(observed_blips) - (base + render_blips_call + 5);
    std::memcpy(replacement.data() + 1, &displacement, sizeof(displacement));
    return {"observe native minimap marker pass", render_blips_call, {0xff,0x90,0x24,0x04,0,0},
        HookKind::bytes, nullptr, nullptr, "minimap_marker_observer", "ronmodbase", std::move(replacement)};
}

void Dispatch::apply(safetyhook::Context& context, std::uint32_t site, std::uint32_t category) const noexcept {
    if (!context.ecx || !context.esp) return;
    RONModBaseMinimapBlipV1 event{};
    event.size = sizeof(event);
    event.category = category;
    // At a call instruction there is no return address on the argument stack yet.
    event.world_x = read<std::int32_t>(context.esp, 0);
    event.world_y = read<std::int32_t>(context.esp, 4);
    event.shape = read<std::int32_t>(context.esp, 24);
    event.layer = read<std::int32_t>(context.esp, 28);
    event.unit_line_id = -1;
    if (category == RONMODBASE_MINIMAP_BLIP_UNIT && context.esi) {
        const auto type = read<std::uintptr_t>(context.esi, type_pointer_offset);
        if (type) event.unit_line_id = read<std::int32_t>(type, type_id_offset);
        event.has_passengers = read<std::int16_t>(context.esi, first_passenger_offset) >= 0;
    }

    if (marker_pass && marker_pass->dispatcher == this && marker_pass->map == context.ecx &&
        event.layer >= 0 && event.layer < 5) {
        RONModBaseMinimapMarkerEventV1 observed{};
        observed.size = sizeof(observed);
        observed.stage = RONMODBASE_MINIMAP_MARKER_POINT;
        observed.world_revision = marker_pass->revision;
        observed.player = marker_pass->local.owner;
        observed.marker = event;
        observed.rgb = read<std::uint32_t>(context.esp, 8) & 0x00ffffff;
        observed.outline_rgb = read<std::uint32_t>(context.esp, 12) & 0x00ffffff;
        notify(observed);
    }

    const PreserveThreadState preserve;
    for (const auto& filter : filters_) {
        if (!filter.hide(filter.context, &event)) continue;
        // The x86 backend resumes with RET from trampoline_esp. Reuse the
        // final argument slot so popping the continuation discards nine DWORDs.
        const auto resume = image_ + site + 5;
        context.trampoline_esp = context.esp + native_arguments - sizeof(resume);
        std::memcpy(reinterpret_cast<void*>(context.trampoline_esp), &resume, sizeof(resume));
        return;
    }
}

std::array<HookRequest, 10> Dispatch::plans() {
    return {{
        plan<0x4cd6b1, RONMODBASE_MINIMAP_BLIP_UNIT>("minimap_unit_marker"),
        plan<0x4cdb09, RONMODBASE_MINIMAP_BLIP_BUILDING>("minimap_building_marker"),
        plan<0x4cdbe5, RONMODBASE_MINIMAP_BLIP_BUILDING>("minimap_selected_building_marker"),
        plan<0x4cde0b, RONMODBASE_MINIMAP_BLIP_BUILDING>("minimap_city_alert_marker"),
        plan<0x4cde42, RONMODBASE_MINIMAP_BLIP_BUILDING>("minimap_city_selection_marker"),
        plan<0x4cdeb1, RONMODBASE_MINIMAP_BLIP_BUILDING>("minimap_city_marker"),
        plan<0x4ce28d, RONMODBASE_MINIMAP_BLIP_BUILDING>("minimap_extra_building_marker"),
        plan<0x4cc935, RONMODBASE_MINIMAP_BLIP_RESOURCE>("minimap_ruin_marker"),
        plan<0x4ccd5d, RONMODBASE_MINIMAP_BLIP_RESOURCE>("minimap_resource_alert_marker"),
        plan<0x4ccfab, RONMODBASE_MINIMAP_BLIP_RESOURCE>("minimap_resource_marker"),
    }};
}

}
