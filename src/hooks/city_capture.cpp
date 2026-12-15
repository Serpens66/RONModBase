#include "hooks/city_capture.hpp"
#include "core/platform.hpp"
#include "game/ee2024/local_game_message.hpp"
#include "game/ee2024/object_capacity.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <stdexcept>

namespace rf {
namespace {
std::atomic<CityCaptureDispatch*> dispatcher{};
constexpr std::uintptr_t cities_rva = 0x809960;
constexpr std::size_t player_stride = 0x1c;
constexpr std::int32_t player_count = 8;
std::uintptr_t spell_name_image{};

template<class T>
T read(const void* address, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(address) + offset, sizeof(value));
    return value;
}

bool valid_player(std::int32_t player) noexcept { return player >= 0 && player < player_count; }

const void* active_city(const void* cities, std::int32_t player, std::int32_t index) noexcept {
    if (!cities || !valid_player(player) || index < 0) return nullptr;
    const auto list = static_cast<const std::byte*>(cities) + player * player_stride;
    const auto length = read<std::int32_t>(list, 4);
    if (index >= length || length > read<std::int32_t>(list, 8)) return nullptr;
    const auto entries = read<const void* const*>(list, 0x10);
    const auto city = entries ? entries[index] : nullptr;
    if (!city || !(read<std::uint16_t>(city, 4) & 1) || read<std::int16_t>(city, 6) != index ||
        read<std::int8_t>(city, 0x5e) != player) return nullptr;
    return city;
}

bool city_snapshot(const void* cities, std::int32_t player, std::int32_t index, RONModBaseCityV1& result) noexcept {
    const auto city = active_city(cities, player, index);
    if (!city) return false;
    const auto center = read<std::int16_t>(city, 8);
    if (center < 0) return false;
    result = {player, index, center, read<std::int32_t>(city, 0xc), read<std::int32_t>(city, 0x10)};
    return true;
}

template<std::uint32_t Resume, std::uint32_t SkipMessage>
void resolve_spell_city(safetyhook::Context& context) noexcept {
    // ECX is still the target player's city index. ESI also serves the caster lookup after formatting.
    const auto city = active_city(reinterpret_cast<const void*>(spell_name_image + cities_rva),
                                  static_cast<std::int32_t>(context.edi), static_cast<std::int32_t>(context.ecx));
    if (city) context.eax = reinterpret_cast<std::uintptr_t>(city);
    context.eip = spell_name_image + (city ? Resume : SkipMessage);
}

std::uint32_t capture_source(std::uintptr_t caller) noexcept {
    switch (caller) {
    case 0x227dc9: return RONMODBASE_CITY_CAPTURE_COMBAT;
    case 0x271c2a: return RONMODBASE_CITY_CAPTURE_ASSIMILATE;
    case 0x2736be: return RONMODBASE_CITY_CAPTURE_BRIBE;
    case 0x2d1e69: case 0x2d1ea6: return RONMODBASE_CITY_CAPTURE_DEFEAT;
    case 0x5f4780: return RONMODBASE_CITY_CAPTURE_SWITCH_TEAMS;
    case 0x5f4bb4: return RONMODBASE_CITY_CAPTURE_SWITCH_TYPE;
    default: return RONMODBASE_CITY_CAPTURE_UNKNOWN;
    }
}

std::uintptr_t game_base() noexcept { return reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)); }

int __fastcall capture_city(void* cities, void*, int receiver, int city_index, int owner) {
    const auto current = dispatcher.load(std::memory_order_acquire);
    const auto base = game_base();
    const auto source = capture_source(reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - base);
    const RONModBaseCityCaptureRequestV1 request{sizeof(request), source, {owner, city_index, -1, 0, 0}, receiver};
    return current->transfer(cities, request, base);
}

template<std::uint32_t Failure>
void handle_refused_capture(safetyhook::Context& context) noexcept {
    if (static_cast<std::int32_t>(context.eax) < 0) context.eip = game_base() + Failure;
}

template<std::uint32_t Source, std::uint32_t Failure>
void check_spell_capture(safetyhook::Context& context) noexcept {
    const auto current = dispatcher.load(std::memory_order_acquire);
    if (!current) return;
    const PreserveThreadState preserve;
    const auto base = game_base();
    RONModBaseCityCaptureRequestV1 request{sizeof(request), Source, {}, static_cast<std::int32_t>(context.ebx)};
    if (valid_player(request.receiving_player) &&
        city_snapshot(reinterpret_cast<const void*>(base + cities_rva),
                      static_cast<std::int32_t>(context.edi), static_cast<std::int32_t>(context.eax),
                      request.previous) && !current->allowed(request, base)) {
        context.eip = base + Failure;
    }
}
}

CityCaptureDispatch::~CityCaptureDispatch() {
    if (attached_) dispatcher.store(nullptr, std::memory_order_release);
}

bool CityCaptureDispatch::subscribe(std::string_view owner, const RONModBaseCityCaptureSubscriberV1& callbacks) {
    if (attached_ || callbacks.size != sizeof(callbacks) || (!callbacks.check && !callbacks.captured) ||
        std::ranges::any_of(subscribers_, [owner](const auto& subscriber) { return subscriber.owner == owner; }))
        return false;
    subscribers_.push_back({std::string(owner), callbacks});
    return true;
}

void CityCaptureDispatch::subscribe_refusal(RONModBaseOnCityCaptureRefusedV1Fn callback) {
    refusal_observers_.push_back(callback);
}

void CityCaptureDispatch::attach() {
    CityCaptureDispatch* previous{};
    if (!dispatcher.compare_exchange_strong(previous, this, std::memory_order_release))
        throw std::logic_error("City capture adapter is already in use");
    attached_ = true;
}

void CityCaptureDispatch::refused(const RONModBaseCityCaptureRequestV1& request, const char* owner,
                                  std::uintptr_t base) const noexcept {
    if (refusal_observers_.empty()) return;
    const auto console = base ? read<const void*>(reinterpret_cast<const void*>(base), 0x806210) : nullptr;
    const bool local = console && read<int>(console, 0x298) == request.receiving_player;
    const RONModBaseCityCaptureRefusalV1 event{sizeof(event), request, owner, local};
    std::array<char, game_message_capacity> first{};
    for (const auto observe : refusal_observers_) {
        std::array<char, game_message_capacity> text{};
        try { observe(&event, text.data(), static_cast<std::uint32_t>(text.size())); }
        catch (...) {
            runtime_event("city_capture: refusal observer failed");
            continue;
        }
        if (local && !first.front() && text.front() && std::memchr(text.data(), '\0', text.size())) first = text;
    }
    if (first.front()) show_local_game_message(base, first.data());
}

bool CityCaptureDispatch::allowed(const RONModBaseCityCaptureRequestV1& request, std::uintptr_t base) const noexcept {
    for (const auto& subscriber : subscribers_) {
        if (!subscriber.callbacks.check) continue;
        try {
            if (subscriber.callbacks.check(&request) == RONMODBASE_CITY_CAPTURE_DENY) {
                refused(request, subscriber.owner.c_str(), base);
                return false;
            }
        } catch (...) { runtime_event("city_capture: plugin check failed"); }
    }
    return true;
}

void CityCaptureDispatch::captured(const RONModBaseCityCaptureEventV1& event) const noexcept {
    for (const auto& subscriber : subscribers_) {
        if (!subscriber.callbacks.captured) continue;
        try { subscriber.callbacks.captured(&event); }
        catch (...) { runtime_event("city_capture: plugin observer failed"); }
    }
}

int CityCaptureDispatch::transfer(void* cities, const RONModBaseCityCaptureRequestV1& input, std::uintptr_t base) const {
    using NativeTransfer = int(__thiscall*)(void*, int, int, int);
    const auto original = reinterpret_cast<NativeTransfer>(original_);
    if (subscribers_.empty()) return original(cities, input.receiving_player, input.previous.city_index, input.previous.player);
    auto request = input;
    const auto known = valid_player(input.receiving_player) && input.receiving_player != input.previous.player &&
        city_snapshot(cities, input.previous.player, input.previous.city_index, request.previous);
    if (known && request.source != RONMODBASE_CITY_CAPTURE_UNKNOWN &&
        request.source != RONMODBASE_CITY_CAPTURE_ASSIMILATE && request.source != RONMODBASE_CITY_CAPTURE_BRIBE) {
        const PreserveThreadState preserve;
        if (!allowed(request, base)) return -1;
    }
    const auto result = original(cities, input.receiving_player, input.previous.city_index, input.previous.player);
    RONModBaseCityCaptureEventV1 event{sizeof(event), request.source, request.previous, {}};
    if (known && city_snapshot(cities, input.receiving_player, result, event.current)) {
        const PreserveThreadState preserve;
        captured(event);
    }
    return result;
}

HookRequest CityCaptureDispatch::plan() {
    return {"city_capture_transfer", 0x333380, {0x55, 0x8b, 0xec, 0x6a, 0xff}, HookKind::inline_hook,
            reinterpret_cast<void*>(capture_city), &original_, "city_capture", "ronmodbase"};
}

std::vector<HookRequest> CityCaptureDispatch::veto_plans(std::uintptr_t base) {
    std::vector<std::uint8_t> combat{0x8b, 0x0c, 0x8d, 0, 0, 0, 0};
    std::vector<std::uint8_t> spell{0xa1, 0, 0, 0, 0};
    const auto city_list = base + cities_rva + 0x10;
    const auto spell_global = base + 0x806210;
    std::memcpy(combat.data() + 3, &city_list, sizeof(city_list));
    std::memcpy(spell.data() + 1, &spell_global, sizeof(spell_global));
    return {
        {"city_capture_combat_refusal", 0x227dd5, std::move(combat), HookKind::mid_hook,
         reinterpret_cast<void*>(handle_refused_capture<0x227de5>), nullptr, "city_capture", "ronmodbase"},
        {"city_capture_scenario_team_refusal", 0x5f4780, {0x8d, 0x0c, 0xf5, 0, 0, 0, 0}, HookKind::mid_hook,
         reinterpret_cast<void*>(handle_refused_capture<0x5f47b2>), nullptr, "city_capture", "ronmodbase"},
        {"city_capture_scenario_count_refusal", 0x5f4bb4, {0x8b, 0x54, 0x24, 0x0c, 0x42}, HookKind::mid_hook,
         reinterpret_cast<void*>(handle_refused_capture<0x5f4c08>), nullptr, "city_capture", "ronmodbase"},
        {"city_capture_assimilate_preflight", 0x271b2a, spell, HookKind::mid_hook,
         reinterpret_cast<void*>(check_spell_capture<RONMODBASE_CITY_CAPTURE_ASSIMILATE, 0x271b1f>),
         nullptr, "city_capture", "ronmodbase"},
        {"city_capture_bribe_preflight", 0x2735da, std::move(spell), HookKind::mid_hook,
         reinterpret_cast<void*>(check_spell_capture<RONMODBASE_CITY_CAPTURE_BRIBE, 0x272e2a>),
         nullptr, "city_capture", "ronmodbase"},
    };
}

std::vector<HookRequest> city_capture_spell_name_plans(std::uintptr_t base) {
    spell_name_image = base;
    std::vector<std::uint8_t> expected{0x8b, 0x04, 0xb5, 0, 0, 0, 0, 0x8b, 0x04, 0x88};
    const auto city_table = base + cities_rva + 0x10;
    std::memcpy(expected.data() + 3, &city_table, sizeof(city_table));
    return {
        {"assimilate_target_city_name", 0x271b63, expected, HookKind::mid_hook,
         reinterpret_cast<void*>(resolve_spell_city<0x271b6d, 0x271bfc>), nullptr, "city_capture_spell_names", "ronmodbase"},
        {"bribe_target_city_name", 0x273613, std::move(expected), HookKind::mid_hook,
         reinterpret_cast<void*>(resolve_spell_city<0x27361d, 0x273693>), nullptr, "city_capture_spell_names", "ronmodbase"},
    };
}

std::uint32_t building_room(std::uintptr_t base, std::int32_t player) noexcept {
    constexpr std::array<std::uint8_t, 1> push_limit{0x68};
    constexpr std::array<std::uint8_t, 6> call_allocator{0x57, 0xe8, 0xad, 0xdb, 0xff, 0xff};
    constexpr std::array<std::uint8_t, 2> compare_kind{0x81, 0xfa};
    constexpr std::array<std::uint8_t, 7> allocate_building{0x75, 0x3e, 0x68, 0xe0, 0, 0, 0};
    constexpr std::array<std::uint8_t, 6> find_entry{0x55, 0x8b, 0xec, 0x6a, 0xff, 0x68};
    constexpr std::array<std::uint8_t, 26> reuse{
        0xf6, 0x41, 0x08, 0x01, 0x75, 0x2c, 0x66, 0x83, 0x79, 0x32, 0x00, 0x75, 0x25,
        0x8b, 0x01, 0xff, 0x50, 0x18, 0x85, 0xc0, 0x0f, 0x84, 0xa6, 0, 0, 0};
    constexpr std::array<std::uint8_t, 11> grow{0x8b, 0x07, 0x3b, 0x45, 0x10, 0x0f, 0x8d, 0xc9, 0x01, 0, 0};
    constexpr std::array<std::uint8_t, 3> zero{0x33, 0xc0, 0xc3};
    const auto intact = [base](std::uint32_t rva, auto& bytes) {
        return std::memcmp(reinterpret_cast<const void*>(base + rva), bytes.data(), bytes.size()) == 0;
    };
    if (!base || !valid_player(player) || !intact(0x25d1a3, push_limit) || !intact(0x25d1a8, push_limit) ||
        !intact(0x25d1ad, call_allocator) || !intact(0x25af26, compare_kind) || !intact(0x25af2c, allocate_building) ||
        !intact(0x25ad60, find_entry) || !intact(0x25adbc, reuse) || !intact(0x25adf9, grow) || !intact(0x1bff0, zero))
        return RONMODBASE_BUILDING_ROOM_UNKNOWN;
    const auto* code = reinterpret_cast<const void*>(base);
    const auto first = read<int>(code, 0x25d1a9);
    const auto end = read<int>(code, 0x25d1a4);
    if (first < 2000 || first > 31000 || end <= first || end > 32000 ||
        !object_capacity::Layout{first, end - first}.valid() || read<int>(code, 0x25af28) != first)
        return RONMODBASE_BUILDING_ROOM_UNKNOWN;
    const auto objects = *reinterpret_cast<const void* const*>(base + 0x80618c);
    const auto starts = *reinterpret_cast<const int* const*>(base + 0x806198);
    const auto ends = *reinterpret_cast<const int* const*>(base + 0x806190);
    if (!objects || !starts || !ends || starts[1] != first || ends[0] != first || ends[1] != end ||
        read<std::int32_t>(objects, 0x1f4) != 1) return RONMODBASE_BUILDING_ROOM_UNKNOWN;
    const auto offset = player * player_stride;
    const auto length = read<std::int32_t>(objects, 0x08 + offset);
    const auto capacity = read<std::int32_t>(objects, 0x0c + offset);
    const auto entries = read<const void* const*>(objects, 0x14 + offset);
    const auto mark = read<std::int32_t>(objects, 0x184 + player * sizeof(std::int32_t));
    if (!entries || mark < first || mark > end || mark > length || length > capacity || capacity < end)
        return RONMODBASE_BUILDING_ROOM_UNKNOWN;
    if (mark < end) return RONMODBASE_BUILDING_ROOM_AVAILABLE;
    for (auto slot = first; slot < end; ++slot) {
        const auto object = entries[slot];
        if (!object) return RONMODBASE_BUILDING_ROOM_UNKNOWN;
        if ((read<std::uint8_t>(object, 8) & 1) || read<std::uint16_t>(object, 0x32)) continue;
        const auto table = read<std::uintptr_t>(object, 0);
        if ((table != base + 0x742174 && table != base + 0x742cf8) ||
            *reinterpret_cast<const std::uintptr_t*>(table + 0x18) != base + 0x1bff0)
            return RONMODBASE_BUILDING_ROOM_UNKNOWN;
        return RONMODBASE_BUILDING_ROOM_AVAILABLE;
    }
    return RONMODBASE_BUILDING_ROOM_FULL;
}
}

namespace rf {
namespace {
AssimilationUpgradeDispatch* assimilation_upgrades{};
std::uintptr_t upgrade_as_stock{}, skip_upgrade{};

int __stdcall allow_assimilation_upgrade(std::int32_t original) noexcept {
    return !assimilation_upgrades || assimilation_upgrades->allows(original, 0x19f);
}

__declspec(naked) void assimilation_upgrade_hook() {
    __asm {
        pushfd
        push eax
        push ecx
        push edx
        push dword ptr [eax + 06ch]
        call allow_assimilation_upgrade
        test eax, eax
        jz denied
        pop edx
        pop ecx
        pop eax
        popfd
        push 0
        push 019fh
        jmp dword ptr [upgrade_as_stock]
    denied:
        pop edx
        pop ecx
        pop eax
        popfd
        jmp dword ptr [skip_upgrade]
    }
}
}

AssimilationUpgradeDispatch::~AssimilationUpgradeDispatch() {
    if (assimilation_upgrades == this) assimilation_upgrades = nullptr;
}

void AssimilationUpgradeDispatch::attach(std::uintptr_t base) noexcept {
    upgrade_as_stock = base + 0x338f59;
    skip_upgrade = base + 0x338f65;
    assimilation_upgrades = this;
}

bool AssimilationUpgradeDispatch::allows(std::int32_t original, std::int32_t target) const noexcept {
    const RONModBaseAssimilationUpgradeV1 event{sizeof(event), original, target};
    for (const auto callback : callbacks_) {
        if (callback(&event) == RONMODBASE_CITY_CAPTURE_DENY) return false;
    }
    return true;
}

HookRequest AssimilationUpgradeDispatch::plan(std::uintptr_t base) {
    constexpr std::uint32_t rva = 0x338f52;
    const auto relative = reinterpret_cast<std::uintptr_t>(assimilation_upgrade_hook) - (base + rva + 5);
    std::vector<std::uint8_t> patch{0xe9, 0, 0, 0, 0, 0x90, 0x90};
    std::memcpy(patch.data() + 1, &relative, sizeof(relative));
    return {"assimilation_upgrade", rva, {0x6a,0x00,0x68,0x9f,0x01,0,0},
        HookKind::bytes, nullptr, nullptr, "assimilation_upgrade", "ronmodbase", std::move(patch)};
}
}
