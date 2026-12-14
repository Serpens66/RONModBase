#include "game/ee2024/minimap_blip_filter.hpp"
#include "game/ee2024/local_game_message.hpp"
#include "hooks/preserve_thread_state.hpp"
#include "hooks/simulation.hpp"

#include <atomic>
#include <cstring>

namespace rf::minimap_blip_filter {
namespace {

constexpr std::uint32_t add_blip_rva = 0x4ce500;
constexpr std::uint32_t native_left_click = 0x415390, native_right_click = 0x1d760;
constexpr std::uintptr_t scene_rva = 0x80620c;
constexpr std::uintptr_t sound_global_rva = 0xab1b20, play_sound_rva = 0x57f770;
constexpr int feedback_sound = 0x25;
constexpr std::size_t native_arguments = 9 * sizeof(std::uint32_t);
constexpr std::size_t type_pointer_offset = 0x18;
constexpr std::size_t type_id_offset = 4;
constexpr std::size_t first_passenger_offset = 0x28;
std::atomic<Dispatch*> active;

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

void Dispatch::add_button(std::wstring_view name, const RONModBaseMinimapControlV1& control, std::string owner) {
    buttons_.emplace(name, Button{control.context, control.click, std::move(owner)});
}

void Dispatch::remove_button(std::wstring_view name) noexcept {
    const auto found = buttons_.find(name);
    if (found != buttons_.end()) buttons_.erase(found);
}

bool Dispatch::click(void* pane, void* button, int direction) const noexcept {
    if (!pane || !button) return false;
    const auto address = reinterpret_cast<std::uintptr_t>(button);
    if (read<int>(address, 0x0c) != -1 || read<void*>(address, 0x74) != pane) return false;
    const auto length = read<std::uint16_t>(address, 0x18);
    if (!length || length > 63) return false;
    const PreserveThreadState preserve;
    using Text = const wchar_t*(__thiscall*)(const void*);
    const auto name = reinterpret_cast<Text>(image_ + 0x61f0a0)(reinterpret_cast<const void*>(address + 0x10));
    if (!name) return false;
    const auto found = buttons_.find(std::wstring_view(name, length));
    if (found == buttons_.end()) return false;
    const auto* message = [&] {
        const LocalSelectionScope selection{image_};
        return found->second.click(found->second.context, direction);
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
