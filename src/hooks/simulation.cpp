#include "hooks/simulation.hpp"
#include "game/ee2024/aircraft_orders.hpp"
#include "game/ee2024/command_outbox.hpp"
#include "game/ee2024/gather_edge_refresh.hpp"
#include "core/platform.hpp"
#include "game/ee2024/local_game_message.hpp"
#include "game/ee2024/object_lifetimes.hpp"
#include "game/ee2024/selection_call.hpp"
#include "game/ee2024/simulation_work.hpp"
#include "hooks/city_capture.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <bitset>
#include <cstdlib>
#include <cstring>
#include <new>
#include <optional>
#include <stdexcept>
#include <unordered_set>
#include <vector>

namespace rf {
namespace {
std::atomic<SimulationDispatch*> dispatcher{};
std::uintptr_t frame_work_image{};
std::uintptr_t script_work_image{};
void* original_popup{};
void* original_modal_idle{};
void* original_error_report{};
void* original_objectives{};

struct ScriptOrigin {
    const std::byte* game;
    std::int32_t frame;
};
thread_local const ScriptOrigin* script_origin{};

class ScriptCall {
    const ScriptOrigin* enclosing_ = script_origin;
public:
    explicit ScriptCall(const ScriptOrigin& origin) noexcept { script_origin = &origin; }
    ~ScriptCall() { script_origin = enclosing_; }
    ScriptCall(const ScriptCall&) = delete;
    ScriptCall& operator=(const ScriptCall&) = delete;
};

int __cdecl run_frame_script(void* runtime, const void* script, int count) {
    const auto* game = simulation_work::live_game(script_work_image);
    const ScriptOrigin origin{game, simulation_work::frame(game)};
    const ScriptCall call{origin};
    // The short native wrapper reads all three arguments from the stack and returns with RET.
    return reinterpret_cast<int(__cdecl*)(void*, const void*, int)>(script_work_image + 0x3d0e0)(runtime, script, count);
}

void* __fastcall dispatch_script_function(void* self, void*, int function, void* parameters) {
    const auto native = reinterpret_cast<void*(__thiscall*)(void*, int, void*)>(script_work_image + 0x5d5500);
    if (!script_origin || !script_origin->game) {
        const ScriptOrigin outside{nullptr, -1};
        const ScriptCall call{outside};
        return native(self, function, parameters);
    }
    // Only the engine function dispatched by the VM receives this scope. The
    // compiler, bytecode scheduler and breakpoint callbacks retain their context.
    const simulation_work::Scope work{script_work_image, script_origin->game, script_origin->frame};
    return native(self, function, parameters);
}

bool suspend_local_work() noexcept {
    // A top-level UI pump may start an ordinary game. Only nested local work cancels admission.
    return script_origin || simulation_work::admitted_frame() >= 0;
}

long __fastcall show_script_popup(void* popup, void*, int source, int (__cdecl* callback)()) {
    const simulation_work::Suspension modal{suspend_local_work()};
    return reinterpret_cast<long(__thiscall*)(void*, int, int (__cdecl*)())>(original_popup)(popup, source, callback);
}

void __cdecl run_modal_idle() {
    const simulation_work::Suspension modal{suspend_local_work()};
    reinterpret_cast<void(__cdecl*)()>(original_modal_idle)();
}

int __fastcall report_script_error(void* reporter, void*, int first, const void* message, int line,
                                  const void* file, unsigned char* ignore, int severity) {
    const simulation_work::Suspension modal{suspend_local_work()};
    return reinterpret_cast<int(__thiscall*)(void*, int, const void*, int, const void*, unsigned char*, int)>(
        original_error_report)(reporter, first, message, line, file, ignore, severity);
}

void __fastcall show_script_objectives(void* dialog, void*, int mode) {
    const simulation_work::Suspension modal{suspend_local_work()};
    reinterpret_cast<void(__thiscall*)(void*, int)>(original_objectives)(dialog, mode);
}

template<std::uintptr_t Target, class... Args>
void __fastcall native_frame_work(void* self, void*, Args... args) {
    const auto* game = simulation_work::live_game(frame_work_image);
    const simulation_work::Scope work{frame_work_image, game, simulation_work::frame(game)};
    reinterpret_cast<void(__thiscall*)(void*, Args...)>(frame_work_image + Target)(self, args...);
}

template<std::uintptr_t Target, class... Args>
HookRequest native_work_call(std::uintptr_t base, const char* name, unsigned call) {
    const auto site = base + call;
    return {name, call, selection_call::bytes(site, base + Target), HookKind::bytes, nullptr, nullptr,
        "simulation_frame_work", "ronmodbase", selection_call::bytes(site,
            reinterpret_cast<std::uintptr_t>(native_frame_work<Target, Args...>))};
}

template<class T>
T field(const void* ptr, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(ptr) + offset, sizeof(value));
    return value;
}

std::int32_t object_coordinate(const void* object, std::size_t offset) noexcept {
    return std::bit_cast<std::int32_t>(field<std::uint32_t>(object, offset) ^ 0x63637u);
}

struct FramePing {
    int color_player, x, y;
};

struct FrameView {
    std::uintptr_t base;
    const void* game;
    const void* world;
    const std::byte* cells;
    std::uint32_t count;
    int width;
    int height;
    int message_player{-1};
    std::size_t message_count{};
    std::array<std::array<char, game_message_capacity>, 8> messages{};
    int ping_player{-1};
    std::size_t ping_count{};
    std::array<FramePing, 8> pings{};
};
thread_local FrameView* active_frame{};
thread_local std::uintptr_t local_selection_image{};

int local_player(std::uintptr_t base) noexcept {
    const auto* console = *reinterpret_cast<const void* const*>(base + 0x806210);
    return console ? field<int>(console, 0x298) : -1;
}

template<class Visit>
void visit_cities(std::uintptr_t base, Visit visit) noexcept {
    const auto city_lists = reinterpret_cast<const std::byte*>(base + 0x809960);
    const auto leaders = reinterpret_cast<const std::byte*>(base + 0xa3a390);
    for (int owner = 0; owner < 8; ++owner) {
        const auto leader = leaders + owner * 0x6eec;
        if (!(field<std::uint32_t>(leader, 0) & 1)) continue;
        const auto list = city_lists + owner * 0x1c;
        const auto length = field<std::int32_t>(list, 4);
        const auto capacity = field<std::int32_t>(list, 8);
        const auto table = field<const void* const*>(list, 0x10);
        if (!table || length <= 0 || length > capacity) continue;
        const auto count = std::min(field<std::int32_t>(leader, 0x408), length);
        for (int slot = 0; slot < count; ++slot) {
            const auto city = table[slot];
            if (reinterpret_cast<std::uintptr_t>(city) < 0x10000) continue;
            const auto flags = field<std::uint16_t>(city, 4);
            if ((flags & 1) && field<std::int8_t>(city, 0x5e) == owner && field<std::int16_t>(city, 6) == slot)
                visit(city, owner, slot, (flags & 0x10) != 0);
        }
    }
}

struct UnitList {
    const void* const* table;
    int length;
};

bool pointer_entry(const void* ptr) noexcept {
    return reinterpret_cast<std::uintptr_t>(ptr) >= 0x10000;
}

UnitList unit_list(const void* descriptor) noexcept {
    const auto length = field<int>(descriptor, 4);
    const auto table = field<const void* const*>(descriptor, 0x10);
    if (length <= 0 || length > field<int>(descriptor, 8) || !pointer_entry(table)) return {};
    return {table, length};
}

bool object_identity(const void* entry, int owner, int slot) noexcept {
    return pointer_entry(entry) && field<std::uint8_t>(entry, 9) == owner &&
        field<std::int16_t>(entry, 0xa) == slot;
}

bool active_object(const void* entry, int owner, int slot) noexcept {
    return object_identity(entry, owner, slot) && (field<std::uint8_t>(entry, 8) & 1);
}

constexpr int object_owners = 10;
constexpr int object_slots = 32768;
constexpr std::size_t owner_list_stride = 0x1c;

bool regular_garrison_id(const RONModBaseGarrisonObjectV1* id) noexcept {
    return id && id->owner >= 0 && id->owner < 8 && id->object_slot >= 0 && id->object_slot < object_slots &&
        id->object_uid <= 0xffff;
}

const void* object_entry(const UnitList& list, int slot) noexcept {
    return slot >= 0 && slot < list.length ? list.table[slot] : nullptr;
}

struct GarrisonView {
    std::uintptr_t image;
    const std::byte* objects;
    const std::byte* units;
    const void* container;
};

RONModBaseReadGarrisonResult garrison_view(int owner, int slot, std::uint32_t uid, GarrisonView& view) noexcept {
    if (owner < 0 || owner >= object_owners || slot < 0 || slot >= object_slots || uid > 0xffff)
        return RONMODBASE_READ_GARRISON_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!frame || !frame->cells) return RONMODBASE_READ_GARRISON_UNAVAILABLE;
    const auto objects = *reinterpret_cast<const std::byte* const*>(frame->base + 0x80618c);
    if (!pointer_entry(objects) || field<int>(objects, 0x1f4) != 1) return RONMODBASE_READ_GARRISON_UNAVAILABLE;
    const auto container = object_entry(unit_list(objects + 4 + owner * owner_list_stride), slot);
    if (!active_object(container, owner, slot) || field<std::uint16_t>(container, 0x30) != uid)
        return RONMODBASE_READ_GARRISON_CONTAINER_MISSING;
    view = {frame->base, objects, reinterpret_cast<const std::byte*>(frame->base + 0x80aeb0), container};
    return RONMODBASE_READ_GARRISON_OK;
}

template<class Visit>
bool walk_garrison(const GarrisonView& view, int container_owner, int container_slot, Visit visit) noexcept {
    const void* previous = view.container;
    int previous_owner = container_owner;
    int previous_slot = container_slot;
    for (int visited = 0; visited < object_owners * object_slots; ++visited) {
        const auto slot = field<std::int16_t>(previous, 0x28);
        if (slot < 0) return true;
        const auto owner = field<std::int8_t>(previous, 0x3e);
        if (owner < 0 || owner >= object_owners || (owner == container_owner && slot == container_slot) ||
            slot >= field<int>(view.objects, 0x15c + owner * sizeof(int))) return false;
        const auto object = object_entry(unit_list(view.objects + 4 + owner * owner_list_stride), slot);
        const auto unit = object_entry(unit_list(view.units + owner * owner_list_stride), slot);
        if (!object_identity(object, owner, slot) || !object_identity(unit, owner, slot)) return false;
        const auto uid = field<std::uint16_t>(object, 0x30);
        // A contained member can be absent from the terrain lists. The links,
        // both slot identities and the shared UID identify its unit record.
        if (field<std::uint16_t>(unit, 0x30) != uid || field<std::int16_t>(unit, 0x82) != previous_slot ||
            field<std::int8_t>(unit, 0xb4) != previous_owner) return false;
        const auto type = field<const void*>(unit, 0x18);
        if (!pointer_entry(type)) return false;
        visit(RONModBaseGarrisonOccupantV1{owner, slot, uid, field<int>(type, 4), field<int>(type, 0x218)});
        previous = object;
        previous_owner = owner;
        previous_slot = slot;
    }
    return false;
}

using NativeGarrisonQuery = int (__thiscall *)(const void*, int);

struct GarrisonUnit {
    const void* object;
    const void* data;
};

GarrisonUnit resident_unit(const GarrisonView& view, const RONModBaseGarrisonObjectV1& id) noexcept {
    if (id.object_slot >= field<int>(view.objects, 0x15c + id.owner * sizeof(int))) return {};
    const auto object = object_entry(unit_list(view.objects + 4 + id.owner * owner_list_stride), id.object_slot);
    const auto unit = object_entry(unit_list(view.units + id.owner * owner_list_stride), id.object_slot);
    if (!object_identity(object, id.owner, id.object_slot) || !object_identity(unit, id.owner, id.object_slot) ||
        field<std::uint16_t>(object, 0x30) != id.object_uid || field<std::uint16_t>(unit, 0x30) != id.object_uid)
        return {};
    if (field<std::uint8_t>(object, 8) & 1) return {object, unit};

    // Transport cargo may still belong to its source garrison despite being off the terrain lists.
    const auto parent_slot = field<std::int16_t>(unit, 0x82);
    const auto parent_owner = field<std::int8_t>(unit, 0xb4);
    if (parent_owner < 0 || parent_owner >= object_owners) return {};
    const auto parent = object_entry(unit_list(view.objects + 4 + parent_owner * owner_list_stride), parent_slot);
    if (!object_identity(parent, parent_owner, parent_slot) || field<std::int16_t>(parent, 0x28) != id.object_slot ||
        field<std::int8_t>(parent, 0x3e) != id.owner) return {};
    return {object, unit};
}

bool blocks_garrison_entry(const void* unit) noexcept {
    const auto head = field<const void*>(unit, 0xdc);
    if (!head) return false;
    if (!pointer_entry(head)) return true;
    const auto tail = field<const void*>(head, 4);
    if (!pointer_entry(tail)) return true;
    const auto order = field<const void*>(tail, 8);
    if (!order) return false;
    if (!pointer_entry(order)) return true;
    const auto vtable = field<const void*>(order, 0);
    if (!pointer_entry(vtable)) return true;
    using SpecialOrder = const void* (__thiscall *)(const void*);
    const auto query = field<SpecialOrder>(vtable, 0x11c);
    if (!query) return true;
    // The native check moves the order-list cursor to the tail first. Read the tail directly.
    const auto special = query(order);
    return special && (!pointer_entry(special) || field<std::uint32_t>(special, 8) <= 1);
}

bool permits_garrison_owner(std::uintptr_t base, int unit_owner, int building_owner) noexcept {
    constexpr std::size_t leader_stride = 0x6eec;
    const auto leaders = reinterpret_cast<const std::byte*>(base + 0xa3a390);
    const auto actor = leaders + unit_owner * leader_stride;
    const auto actor_id = field<int>(actor, 8);
    if (actor_id < 0 || actor_id >= 8) return false;
    if (actor_id == building_owner) return true;
    const auto leaders_view = *reinterpret_cast<const std::byte* const*>(base + 0x8061e0);
    return pointer_entry(leaders_view) &&
        field<int>(actor, 0x74 + building_owner * sizeof(int)) == 2 &&
        field<int>(leaders_view + building_owner * leader_stride, 0x74 + actor_id * sizeof(int)) == 2;
}

bool permits_garrison_city(const GarrisonView& view, int owner, const void* building_type) noexcept {
    const auto city_slot = field<std::int16_t>(view.container, 0x72);
    if (city_slot < 0) return true;
    const auto cities = *reinterpret_cast<const std::byte* const*>(view.image + 0x8061d4);
    if (!pointer_entry(cities)) return false;
    const auto city = object_entry(unit_list(cities + owner * owner_list_stride), city_slot);
    if (!pointer_entry(city)) return false;
    return field<std::int8_t>(city, 0x5f) == owner ||
        (!(field<std::uint8_t>(view.container, 8) & 0x20) && (field<std::uint32_t>(building_type, 0x2c0) & 0x10));
}

template<class Visit>
void visit_owner_units(const FrameView& view, const std::byte* objects, int owner, bool require_active_data,
    bool off_map_only, Visit visit) noexcept {
    const auto mark = field<int>(objects, 0x15c + owner * sizeof(int));
    if (mark <= 0) return;
    const auto data = reinterpret_cast<const std::byte*>(view.base + 0x80aeb0);
    const auto object_list = unit_list(objects + 4 + owner * owner_list_stride);
    const auto units_list = unit_list(data + owner * owner_list_stride);
    const auto limit = std::min({mark, object_list.length, units_list.length, object_slots});
    const auto max_x = static_cast<std::int64_t>(view.width) * 768;
    const auto max_y = static_cast<std::int64_t>(view.height) * 768;
    for (int slot = 0; slot < limit; ++slot) {
        const auto object = object_list.table[slot];
        if (!active_object(object, owner, slot)) continue;
        const auto unit = units_list.table[slot];
        const auto uid = field<std::uint16_t>(object, 0x30);
        // Recycled slots may hold free-list links. Match the separate UnitData entry.
        if (unit != object && (!object_identity(unit, owner, slot) || field<std::uint16_t>(unit, 0x30) != uid ||
            (require_active_data && !(field<std::uint8_t>(unit, 8) & 1)))) continue;
        const auto x = object_coordinate(object, 0x10);
        const auto y = object_coordinate(object, 0x14);
        const bool outside = x < 0 || y < 0 || x >= max_x || y >= max_y;
        if (!off_map_only || outside) visit(unit, owner, slot, uid, x, y, outside);
    }
}

template<class Visit>
void visit_units(const FrameView& view, const std::byte* objects, bool off_map_only, Visit visit) noexcept {
    for (int owner = 0; owner < 8; ++owner)
        visit_owner_units(view, objects, owner, true, off_map_only, visit);
}

void frame_hook(safetyhook::Context& context) noexcept {
    const auto current = dispatcher.load(std::memory_order_acquire);
    if (!current) return;
    const PreserveThreadState preserve;
    current->frame(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)),
                   reinterpret_cast<const void*>(context.ebx));
}
}

SimulationDispatch::~SimulationDispatch() {
    if (attached_) dispatcher.store(nullptr, std::memory_order_release);
}

void SimulationDispatch::attach() {
    SimulationDispatch* previous{};
    if (!dispatcher.compare_exchange_strong(previous, this, std::memory_order_release))
        throw std::logic_error("Simulation dispatcher is already in use");
    attached_ = true;
}

void SimulationDispatch::subscribe(RONModBaseOnSimulationFrameV1Fn callback) {
    if (attached_ || !callback) throw std::invalid_argument("Invalid simulation frame subscription");
    callbacks_.push_back(callback);
}

void SimulationDispatch::remove_last() noexcept { callbacks_.pop_back(); }

HookRequest SimulationDispatch::plan() {
    return {"begin_simulation_frame", 0x191fc0, {0xe8, 0xab, 0x0a, 0x3a, 0x00}, HookKind::mid_hook,
            reinterpret_cast<void*>(frame_hook), nullptr, "simulation_frame", "ronmodbase"};
}

std::array<HookRequest, 10> SimulationDispatch::work_plans(std::uintptr_t base) {
    frame_work_image = base;
    // The audited call sites admit only the original engine work. Network pumps,
    // restore calls and UI work between them retain their own execution context.
    return {{
        native_work_call<0x398880>(base, "simulate_reinforcements", 0x19210a),
        native_work_call<0x2ed2a0>(base, "simulate_leaders", 0x19224f),
        native_work_call<0x2ec6a0, int, int>(base, "simulate_rush_rule_diplomacy", 0x1923a8),
        native_work_call<0x2ed430>(base, "simulate_strategy", 0x192448),
        native_work_call<0x332700>(base, "simulate_game_daemon", 0x19244d),
        native_work_call<0x2f3b00>(base, "simulate_armies", 0x192460),
        native_work_call<0x25dce0>(base, "simulate_objects", 0x19246f),
        native_work_call<0x25db70>(base, "simulate_object_timers", 0x192474),
        native_work_call<0x2ed070>(base, "simulate_leader_completion", 0x192488),
        native_work_call<0x2ec180>(base, "simulate_leader_events", 0x1924ac),
    }};
}

std::array<HookRequest, 7> SimulationDispatch::script_work_plans(std::uintptr_t base) {
    script_work_image = base;
    constexpr auto feature = "simulation_script_work";
    const auto redirect_call = [base, feature](const char* name, unsigned call, unsigned target, auto thunk) {
        return HookRequest{name, call, selection_call::bytes(base + call, base + target), HookKind::bytes,
            nullptr, nullptr, feature, "ronmodbase", selection_call::bytes(base + call,
                reinterpret_cast<std::uintptr_t>(thunk))};
    };
    return {{
        redirect_call("run_scenario_frame_script", 0x1920b6, 0x3d0e0, run_frame_script),
        redirect_call("run_conquest_frame_script", 0x1920f3, 0x3d0e0, run_frame_script),
        redirect_call("run_native_script_function", 0x5e0685, 0x5d5500, dispatch_script_function),
        {"suspend_simulation_for_popup", 0x12d970, {0x55,0x8b,0xec,0x6a,0xff}, HookKind::inline_hook,
         reinterpret_cast<void*>(show_script_popup), &original_popup, feature, "ronmodbase"},
        {"suspend_simulation_for_modal_idle", 0x1994a0, {0x55,0x8b,0xec,0x83,0xe4,0xf8}, HookKind::inline_hook,
         reinterpret_cast<void*>(run_modal_idle), &original_modal_idle, feature, "ronmodbase"},
        {"suspend_simulation_for_error_dialog", 0x62e550, {0x55,0x8b,0xec,0x6a,0xff}, HookKind::inline_hook,
         reinterpret_cast<void*>(report_script_error), &original_error_report, feature, "ronmodbase"},
        {"suspend_simulation_for_objectives", 0x3bec20, {0x55,0x8b,0xec,0x6a,0xff}, HookKind::inline_hook,
         reinterpret_cast<void*>(show_script_objectives), &original_objectives, feature, "ronmodbase"},
    }};
}

namespace {
FrameView make_frame_view(std::uintptr_t base, const void* game, const void* world) noexcept {
    const auto width = world ? field<int>(world, 0) : 0;
    const auto height = world ? field<int>(world, 4) : 0;
    const auto count = world ? field<int>(world, 8) : 0;
    const auto cells = world ? field<const std::byte*>(world, 0x134) : nullptr;
    const bool ready = cells && width > 0 && height > 0 && count > 0 && static_cast<std::int64_t>(width) * height == count;
    return {base, game, world, ready ? cells : nullptr, ready ? static_cast<std::uint32_t>(count) : 0,
            ready ? width : 0, ready ? height : 0};
}

bool live_world_frame(const FrameView* frame) noexcept {
    return frame && frame->cells && simulation_work::live_game(frame->base) == frame->game &&
        *reinterpret_cast<const void* const*>(frame->base + 0x806188) == frame->world &&
        !simulation_work::editing(static_cast<const std::byte*>(frame->game));
}

bool on_world_map(const FrameView& frame, int x, int y) noexcept {
    return x >= 0 && y >= 0 && x < 768LL * frame.width && y < 768LL * frame.height;
}

constexpr std::uintptr_t add_scene_ping_rva = 0x4c0e50;

void* scene_for_ping(const FrameView& view) noexcept {
    if (!live_world_frame(&view) || *reinterpret_cast<const void* const*>(view.base + 0x8061e8) != view.game ||
        !*reinterpret_cast<const void* const*>(view.base + 0x806208))
        return nullptr;
    // The prologue and relative call to Scene::clear_pings have no PE relocations.
    constexpr std::uint8_t expected[]{0x55,0x8b,0xec,0x51,0x53,0x56,0x57,0x8b,0xd9,0xe8,0x02,0x95,0xff,0xff};
    if (std::memcmp(reinterpret_cast<const void*>(view.base + add_scene_ping_rva), expected, sizeof expected))
        return nullptr;
    return *reinterpret_cast<void* const*>(view.base + 0x80620c);
}

void show_frame_feedback(const FrameView& view) noexcept {
    if (simulation_work::live_game(view.base) != view.game) return;
    if (view.message_count && local_player(view.base) == view.message_player) {
        for (std::size_t i = 0; i < view.message_count; ++i)
            show_local_game_message(view.base, view.messages[i].data());
    }
    if (!view.ping_count || local_player(view.base) != view.ping_player) return;
    auto* scene = scene_for_ping(view);
    if (!scene) return;
    using AddPing = void(__thiscall*)(void*, int, int, int, int);
    const auto add_ping = reinterpret_cast<AddPing>(view.base + add_scene_ping_rva);
    for (std::size_t i = 0; i < view.ping_count; ++i) {
        const auto& ping = view.pings[i];
        add_ping(scene, ping.x, ping.y, ping.color_player, 1);
    }
}
}

SimulationDispatch::CommandWorld SimulationDispatch::command_world(std::uintptr_t base) noexcept {
    const auto* game = simulation_work::live_game(base);
    if (!game || !field<int>(game, 0x558) || simulation_work::editing(game)) return {};
    const auto frame = simulation_work::frame(game);
    const auto* world = *reinterpret_cast<const void* const*>(base + 0x806188);
    return world && frame >= 0 ? CommandWorld{game, world, frame} : CommandWorld{};
}

bool SimulationDispatch::apply_command(std::uintptr_t base, const CommandWorld& expected, ExecuteCommand execute,
                                       void* context) noexcept {
    if (active_frame || !expected.game || expected != command_world(base)) return false;
    auto view = make_frame_view(base, expected.game, expected.world);
    if (!view.cells) return false;
    const simulation_work::Scope observers_excluded;
    active_frame = &view;
    const auto accepted = execute(context, expected.frame);
    active_frame = nullptr;
    if (accepted) show_frame_feedback(view);
    return accepted;
}

void SimulationDispatch::frame(std::uintptr_t base, const void* game) const noexcept {
    if (!game || active_frame || *reinterpret_cast<const void* const*>(base + 0x8061ec) != game) return;
    const simulation_work::Scope observers_excluded;
    const auto world = *reinterpret_cast<const void* const*>(base + 0x806188);
    auto view = make_frame_view(base, game, world);
    const auto game_frame = field<std::int32_t>(game, 0x550);
    if (gather_edge_interval_ && view.cells && !simulation_work::editing(static_cast<const std::byte*>(game)))
        gather_edge_refresh::on_frame(base, world, view.width, view.height, game_frame, gather_edge_interval_);
    const RONModBaseSimulationFrameV1 event{sizeof(event), game_frame, view.width, view.height};
    active_frame = &view;
    for (const auto callback : callbacks_) {
        try { callback(&event); }
        catch (...) { runtime_event("simulation_frame: plugin callback failed"); }
    }
    active_frame = nullptr;
    show_frame_feedback(view);
}

std::uint32_t SimulationDispatch::queue_message(std::int32_t player, const char* message,
                                                std::uint32_t length) noexcept {
    if (player < 0 || !message || !length || length >= game_message_capacity)
        return RONMODBASE_SIMULATION_MESSAGE_INVALID_ARGUMENT;
    auto* view = active_frame;
    if (!view) return RONMODBASE_SIMULATION_MESSAGE_UNAVAILABLE;
    const auto current = local_player(view->base);
    if (current < 0) return RONMODBASE_SIMULATION_MESSAGE_UNAVAILABLE;
    if (player != current || (view->message_count && view->message_player != player))
        return RONMODBASE_SIMULATION_MESSAGE_OTHER_PLAYER;
    if (std::memchr(message, '\0', length)) return RONMODBASE_SIMULATION_MESSAGE_INVALID_ARGUMENT;
    if (view->message_count == view->messages.size()) return RONMODBASE_SIMULATION_MESSAGE_FULL;
    view->message_player = player;
    auto& output = view->messages[view->message_count++];
    std::memcpy(output.data(), message, length);
    output[length] = '\0';
    return RONMODBASE_SIMULATION_MESSAGE_QUEUED;
}

std::uint32_t SimulationDispatch::queue_ping(std::int32_t player, std::int32_t color_player,
                                            std::int32_t x, std::int32_t y) noexcept {
    if (player < 0 || player >= 8 || color_player < 0 || color_player >= 8 || x < 0 || y < 0)
        return RONMODBASE_SIMULATION_MESSAGE_INVALID_ARGUMENT;
    auto* view = active_frame;
    if (!view || !view->cells) return RONMODBASE_SIMULATION_MESSAGE_UNAVAILABLE;
    const auto current = local_player(view->base);
    if (current < 0 || current >= 8) return RONMODBASE_SIMULATION_MESSAGE_UNAVAILABLE;
    if (player != current || (view->ping_count && view->ping_player != player))
        return RONMODBASE_SIMULATION_MESSAGE_OTHER_PLAYER;
    if (!on_world_map(*view, x, y)) return RONMODBASE_SIMULATION_MESSAGE_INVALID_ARGUMENT;
    if (!scene_for_ping(*view)) return RONMODBASE_SIMULATION_MESSAGE_UNAVAILABLE;
    if (view->ping_count == view->pings.size()) return RONMODBASE_SIMULATION_MESSAGE_FULL;
    view->ping_player = player;
    view->pings[view->ping_count++] = {color_player, x, y};
    return RONMODBASE_SIMULATION_MESSAGE_QUEUED;
}

std::uint32_t SimulationDispatch::read_units(std::uint32_t flags, RONModBaseSimulationUnitV1* units,
    std::uint32_t capacity, std::uint32_t* count) noexcept {
    constexpr auto off_map = RONMODBASE_SIMULATION_UNITS_OFF_MAP_ONLY;
    if (!count || (flags & ~static_cast<std::uint32_t>(off_map)))
        return RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT;
    *count = 0;
    const auto* view = active_frame;
    if (!view || !view->cells) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
    const auto objects = *reinterpret_cast<const std::byte* const*>(view->base + 0x80618c);
    if (!pointer_entry(objects)) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;

    visit_units(*view, objects, flags & off_map, [&](auto...) { ++*count; });
    if (!units) return RONMODBASE_SIMULATION_UNITS_OK;
    if (capacity < *count) return RONMODBASE_SIMULATION_UNITS_BUFFER_TOO_SMALL;
    std::uint32_t index{};
    visit_units(*view, objects, flags & off_map, [&](const void* unit, int owner, int slot, std::uint16_t uid,
                                                   int x, int y, bool outside) {
        const auto type = field<const void*>(unit, 0x18);
        units[index++] = {owner, slot, uid, pointer_entry(type) ? field<int>(type, 4) : -1, x, y, outside};
    });
    return RONMODBASE_SIMULATION_UNITS_OK;
}

std::uint32_t SimulationDispatch::read_garrison(std::int32_t owner, std::int32_t slot, std::uint32_t uid,
    RONModBaseGarrisonOccupantV1* occupants, std::uint32_t capacity, std::uint32_t* count) noexcept {
    if (!count) return RONMODBASE_READ_GARRISON_INVALID_ARGUMENT;
    *count = 0;
    GarrisonView view{};
    const auto status = garrison_view(owner, slot, uid, view);
    if (status != RONMODBASE_READ_GARRISON_OK) return status;
    std::uint32_t length{};
    if (!walk_garrison(view, owner, slot, [&](const auto&) { ++length; }))
        return RONMODBASE_READ_GARRISON_INVALID_CHAIN;
    *count = length;
    if (occupants && capacity < length) return RONMODBASE_READ_GARRISON_BUFFER_TOO_SMALL;
    if (occupants) walk_garrison(view, owner, slot, [&](const auto& occupant) {
        *occupants++ = occupant;
    });
    return RONMODBASE_READ_GARRISON_OK;
}

std::uint32_t SimulationDispatch::read_building_garrison_room(std::int32_t owner, std::int32_t slot,
    std::uint32_t uid, RONModBaseBuildingGarrisonRoomV1* room) noexcept {
    if (!room || owner < 0 || owner >= 8) return RONMODBASE_READ_GARRISON_INVALID_ARGUMENT;
    GarrisonView view{};
    const auto status = garrison_view(owner, slot, uid, view);
    if (status != RONMODBASE_READ_GARRISON_OK) return status;
    if (field<std::uintptr_t>(view.container, 0) != view.image + 0x742174)
        return RONMODBASE_READ_GARRISON_NOT_BUILDING;
    const auto type = field<const void*>(view.container, 0x18);
    // The native counter follows the global Objects table, not a passed-in list.
    if (!pointer_entry(type) || reinterpret_cast<std::uintptr_t>(view.objects) != view.image + 0x80ab70)
        return RONMODBASE_READ_GARRISON_UNAVAILABLE;
    if (!walk_garrison(view, owner, slot, [](const auto&) {})) return RONMODBASE_READ_GARRISON_INVALID_CHAIN;

    const auto capacity = reinterpret_cast<NativeGarrisonQuery>(view.image + 0x233f50)(type, owner);
    const auto occupied = reinterpret_cast<NativeGarrisonQuery>(view.image + 0x246d50)(view.container, 0);
    if (capacity < 0 || occupied < 0) return RONMODBASE_READ_GARRISON_UNAVAILABLE;
    *room = {static_cast<std::uint32_t>(capacity), static_cast<std::uint32_t>(occupied),
             static_cast<std::uint32_t>(std::max(0, capacity - occupied))};
    return RONMODBASE_READ_GARRISON_OK;
}

namespace {
std::uint32_t check_garrison_admission(const RONModBaseGarrisonObjectV1* candidate,
    const RONModBaseGarrisonObjectV1* building, std::uint32_t* incoming_cost, bool verified_resident) noexcept {
    if (!incoming_cost) return RONMODBASE_CHECK_GARRISON_INVALID_ARGUMENT;
    *incoming_cost = 0;
    if (!regular_garrison_id(candidate) || !regular_garrison_id(building)) return RONMODBASE_CHECK_GARRISON_INVALID_ARGUMENT;

    GarrisonView view{};
    const auto status = garrison_view(building->owner, building->object_slot, building->object_uid, view);
    if (status == RONMODBASE_READ_GARRISON_CONTAINER_MISSING) return RONMODBASE_CHECK_GARRISON_BUILDING_MISSING;
    if (status != RONMODBASE_READ_GARRISON_OK) return RONMODBASE_CHECK_GARRISON_UNAVAILABLE;
    if (field<std::uintptr_t>(view.container, 0) != view.image + 0x742174)
        return RONMODBASE_CHECK_GARRISON_BUILDING_MISSING;
    if (!permits_garrison_owner(view.image, candidate->owner, building->owner))
        return RONMODBASE_CHECK_GARRISON_OWNERSHIP;

    const auto building_type = field<const void*>(view.container, 0x18);
    if (!pointer_entry(building_type)) return RONMODBASE_CHECK_GARRISON_UNAVAILABLE;
    if (!permits_garrison_city(view, building->owner, building_type)) return RONMODBASE_CHECK_GARRISON_BUILDING_STATE;
    const auto unit = resident_unit(view, *candidate);
    if (!unit.data) return RONMODBASE_CHECK_GARRISON_UNIT_MISSING;
    const auto type = field<const void*>(unit.data, 0x18);
    const auto vtable = field<const void*>(unit.object, 0);
    if (!pointer_entry(type) || !pointer_entry(vtable)) return RONMODBASE_CHECK_GARRISON_UNAVAILABLE;
    using ObjectPredicate = int (__thiscall *)(const void*);
    // Group::action_garrison starts from the map. A transfer has already
    // verified direct source membership and must accept its off-map residents.
    const auto is_active = field<ObjectPredicate>(vtable, 8);
    const auto is_on_map = field<ObjectPredicate>(vtable, 0xbc);
    if ((!verified_resident && (!is_active || !is_active(unit.object) || !is_on_map || !is_on_map(unit.object))) ||
        blocks_garrison_entry(unit.data))
        return RONMODBASE_CHECK_GARRISON_UNIT_STATE;
    if (field<int>(type, 0x218) == 2 && !(field<std::uint8_t>(type, 0x2b4) & 0x20))
        return RONMODBASE_CHECK_GARRISON_UNIT_TYPE;

    const auto target_type = field<int>(building_type, 4);
    const auto buildtypes = unit_list(reinterpret_cast<const void*>(view.image + 0x80aa90));
    if (!pointer_entry(object_entry(buildtypes, target_type))) return RONMODBASE_CHECK_GARRISON_UNAVAILABLE;
    if (!reinterpret_cast<NativeGarrisonQuery>(view.image + 0x21d7d0)(type, target_type))
        return RONMODBASE_CHECK_GARRISON_UNIT_TYPE;

    bool already_inside{};
    if (!walk_garrison(view, building->owner, building->object_slot, [&](const auto& member) {
            already_inside |= member.owner == candidate->owner && member.object_slot == candidate->object_slot &&
                member.object_uid == candidate->object_uid;
        })) return RONMODBASE_CHECK_GARRISON_UNAVAILABLE;
    if (already_inside) return RONMODBASE_CHECK_GARRISON_ALREADY_INSIDE;

    RONModBaseBuildingGarrisonRoomV1 room{};
    if (SimulationDispatch::read_building_garrison_room(building->owner, building->object_slot, building->object_uid, &room) !=
        RONMODBASE_READ_GARRISON_OK) return RONMODBASE_CHECK_GARRISON_UNAVAILABLE;
    if (!room.capacity) return RONMODBASE_CHECK_GARRISON_BUILDING_STATE;
    const auto cost = (field<std::uint8_t>(unit.data, 0x68) & 1) ? 0 : field<int>(type, 0x2f0);
    if (cost < 0) return RONMODBASE_CHECK_GARRISON_UNAVAILABLE;
    *incoming_cost = static_cast<std::uint32_t>(cost);
    return static_cast<std::uint64_t>(room.occupied) + *incoming_cost <= room.capacity
        ? RONMODBASE_CHECK_GARRISON_OK : RONMODBASE_CHECK_GARRISON_NO_ROOM;
}
}

std::uint32_t SimulationDispatch::check_building_garrison(const RONModBaseGarrisonObjectV1* candidate,
    const RONModBaseGarrisonObjectV1* building, std::uint32_t* incoming_cost) noexcept {
    return check_garrison_admission(candidate, building, incoming_cost, false);
}

namespace {
bool is_mapped_building(const FrameView& frame, const void* object) noexcept {
    return field<std::uintptr_t>(object, 0) == frame.base + 0x742174 &&
        on_world_map(frame, object_coordinate(object, 0x10), object_coordinate(object, 0x14));
}

using NativeObjectPredicate = int (__thiscall *)(const void*);

template<class T>
void set_garrison_field(const void* object, std::size_t offset, T value) noexcept {
    std::memcpy(static_cast<std::byte*>(const_cast<void*>(object)) + offset, &value, sizeof value);
}

void set_garrison_next(const void* object, std::int16_t slot, std::int8_t owner) noexcept {
    set_garrison_field(object, 0x28, slot);
    set_garrison_field(object, 0x3e, owner);
}

void set_garrison_previous(const void* unit, std::int16_t slot, std::int8_t owner) noexcept {
    set_garrison_field(unit, 0x82, slot);
    set_garrison_field(unit, 0xb4, owner);
}

const void* garrison_object_record(const GarrisonView& view, int owner, int slot) noexcept {
    return object_entry(unit_list(view.objects + 4 + owner * owner_list_stride), slot);
}

const void* garrison_unit_record(const GarrisonView& view, int owner, int slot) noexcept {
    return object_entry(unit_list(view.units + owner * owner_list_stride), slot);
}

bool valid_aircraft_order(const RONModBaseGarrisonObjectV1* aircraft,
    const RONModBaseAirborneAircraftOrderV1* order) noexcept {
    if (!regular_garrison_id(aircraft) || !order || order->size != sizeof *order) return false;
    const bool patrol = order->kind == RONMODBASE_AIRBORNE_AIRCRAFT_PATROL;
    const bool attack = order->kind == RONMODBASE_AIRBORNE_AIRCRAFT_ATTACK;
    const bool returning = order->kind == RONMODBASE_AIRBORNE_AIRCRAFT_RETURN;
    if (!patrol && !attack && !returning) return false;
    if (attack) {
        if (!regular_garrison_id(order->target) || order->target->owner == aircraft->owner) return false;
    } else if (order->target) return false;
    if (order->home) return !patrol && regular_garrison_id(order->home) && order->home->owner == aircraft->owner;
    return !returning;
}

bool is_mapped_target(const FrameView& frame, const std::byte* objects, const RONModBaseGarrisonObjectV1& id) noexcept {
    const auto* target = object_entry(unit_list(objects + 4 + id.owner * owner_list_stride), id.object_slot);
    return active_object(target, id.owner, id.object_slot) && field<std::uint16_t>(target, 0x30) == id.object_uid &&
        on_world_map(frame, object_coordinate(target, 0x10), object_coordinate(target, 0x14));
}

bool individually_orderable_aircraft(const void* unit) noexcept {
    const auto* type = field<const void*>(unit, 0x18);
    const auto* vtable = field<const void*>(unit, 0);
    if (!pointer_entry(type) || !pointer_entry(vtable) || field<int>(type, 0x218) != 2 ||
        (field<std::uint8_t>(type, 0x2b4) & 0x20) || (field<std::uint32_t>(type, 0x1e4) & 0x8000000))
        return false;
    using IsCaptain = int (__thiscall *)(const void*);
    const auto is_captain = field<IsCaptain>(vtable, 0xe8);
    return is_captain && is_captain(unit);
}

RONModBaseAircraftPatrolResult find_parked_aircraft(const FrameView& frame, const RONModBaseGarrisonObjectV1& aircraft,
    const RONModBaseGarrisonObjectV1& source, GarrisonUnit& unit, bool require_active = true) noexcept {
    GarrisonView view{};
    const auto status = garrison_view(source.owner, source.object_slot, source.object_uid, view);
    if (status == RONMODBASE_READ_GARRISON_CONTAINER_MISSING) return RONMODBASE_AIRCRAFT_PATROL_SOURCE_MISSING;
    if (status != RONMODBASE_READ_GARRISON_OK) return RONMODBASE_AIRCRAFT_PATROL_UNAVAILABLE;
    if (!is_mapped_building(frame, view.container)) return RONMODBASE_AIRCRAFT_PATROL_SOURCE_MISSING;

    unit = resident_unit(view, aircraft);
    if (!unit.data || (require_active && !active_object(unit.object, aircraft.owner, aircraft.object_slot)))
        return RONMODBASE_AIRCRAFT_PATROL_AIRCRAFT_MISSING;
    if (!individually_orderable_aircraft(unit.data)) return RONMODBASE_AIRCRAFT_PATROL_UNSUPPORTED_TYPE;

    bool parked{};
    if (!walk_garrison(view, source.owner, source.object_slot, [&](const auto& member) {
            parked |= member.owner == aircraft.owner && member.object_slot == aircraft.object_slot &&
                member.object_uid == aircraft.object_uid;
        })) return RONMODBASE_AIRCRAFT_PATROL_UNAVAILABLE;
    if (!parked || blocks_garrison_entry(unit.data)) return RONMODBASE_AIRCRAFT_PATROL_NOT_PARKED;
    return RONMODBASE_AIRCRAFT_PATROL_ORDERED;
}
}

std::uint64_t SimulationDispatch::read_building_generation(const RONModBaseGarrisonObjectV1* building,
    std::int32_t type_index) noexcept {
    if (!regular_garrison_id(building) || type_index < 0 || !live_world_frame(active_frame)) return 0;
    GarrisonView view{};
    if (garrison_view(building->owner, building->object_slot, building->object_uid, view) != RONMODBASE_READ_GARRISON_OK ||
        !is_mapped_building(*active_frame, view.container)) return 0;
    const auto* type = field<const void*>(view.container, 0x18);
    if (!pointer_entry(type) || field<std::int32_t>(type, 4) != type_index) return 0;
    return object_lifetimes::live_state().generation(building->owner, building->object_slot,
        static_cast<std::uint16_t>(building->object_uid));
}

std::int32_t SimulationDispatch::read_player_owner(std::int32_t seat) noexcept {
    const auto* frame = active_frame;
    return live_world_frame(frame)
        ? command_outbox::playing_owner(reinterpret_cast<std::uintptr_t>(frame->game), seat) : -1;
}

LocalSelectionScope::LocalSelectionScope(std::uintptr_t image) noexcept
    : enclosing_(local_selection_image) {
    local_selection_image = image;
}

LocalSelectionScope::~LocalSelectionScope() { local_selection_image = enclosing_; }

namespace {

struct LocalBuildingView {
    FrameView view;
    UnitList objects;
    int seat;
    int owner;
};

std::optional<LocalBuildingView> local_building_view() noexcept {
    const auto base = local_selection_image;
    if (!base) return {};
    const auto* game = simulation_work::live_game(base);
    if (!object_lifetimes::on_world_thread(game)) return {};
    const auto local = command_outbox::local_session(base);
    if (!local.game || !object_lifetimes::live_state().active()) return {};
    const auto view = make_frame_view(base, game, reinterpret_cast<const void*>(local.world));
    const auto* objects = *reinterpret_cast<const std::byte* const*>(base + 0x80618c);
    if (!view.cells || !pointer_entry(objects) || field<int>(objects, 0x1f4) != 1) return {};
    return LocalBuildingView{view, unit_list(objects + 4 + local.owner * owner_list_stride),
        local.seat, local.owner};
}

std::optional<RONModBaseLocalSelectedBuildingV1> identify_local_building(
    const LocalBuildingView& local, const void* object, int slot, int type_index) noexcept {
    if (!active_object(object, local.owner, slot) || !is_mapped_building(local.view, object)) return {};
    const auto* type = field<const void*>(object, 0x18);
    if (!pointer_entry(type)) return {};
    const auto index = field<std::int32_t>(type, 4);
    if (index < 0 || (type_index >= 0 && index != type_index)) return {};
    const auto uid = field<std::uint16_t>(object, 0x30);
    const auto generation = object_lifetimes::live_state().generation(local.owner, slot, uid);
    if (!generation) return {};
    return RONModBaseLocalSelectedBuildingV1{slot, uid, generation, index};
}

}

bool SimulationDispatch::read_local_selected_buildings(std::int32_t type_index,
    RONModBaseLocalSelectedBuildingV1* buildings, std::uint32_t capacity,
    RONModBaseLocalBuildingSelectionV1* selection) noexcept {
    if (!selection || type_index < -1 || (!buildings && capacity)) return false;
    const auto local = local_building_view();
    if (!local) return false;

    const auto* groups = reinterpret_cast<const void*>(local->view.base + 0xa8d434);
    const auto count = field<int>(groups, 4);
    const auto* data = field<const std::byte*>(groups, 0x10);
    if (count <= local->seat || count > field<int>(groups, 8) || !pointer_entry(data)) return false;
    const auto* group = data + local->seat * command_outbox::group_size;
    const auto members = field<int>(group, 0x0c);
    if (members < 0 || members > static_cast<int>(command_outbox::group_capacity)) return false;

    RONModBaseLocalBuildingSelectionV1 result{object_lifetimes::live_state().revision(), local->owner, 0};
    if (members && field<std::uint8_t>(group, 0x4a) == local->owner) {
        for (int i = 0; i < members; ++i) {
            const auto slot = field<std::int16_t>(group, 0x8cc + i * sizeof(std::int16_t));
            const auto candidate = identify_local_building(*local, object_entry(local->objects, slot), slot, type_index);
            if (!candidate) continue;
            if (result.count < capacity) buildings[result.count] = *candidate;
            ++result.count;
        }
    }
    *selection = result;
    return true;
}

bool SimulationDispatch::find_local_building_near(std::int32_t type_index, std::int32_t world_x,
    std::int32_t world_y, std::uint32_t maximum_distance, const RONModBaseLocalBuildingSelectionV1* origin,
    RONModBaseLocalSelectedBuildingV1* building) noexcept {
    if (!origin || !building || type_index < -1) return false;
    const auto local = local_building_view();
    if (!local || origin->owner != local->owner || origin->world_revision != object_lifetimes::live_state().revision() ||
        !on_world_map(local->view, world_x, world_y)) return false;

    auto best = static_cast<std::int64_t>(maximum_distance) + 1;
    std::optional<RONModBaseLocalSelectedBuildingV1> nearest;
    const int limit = std::min(local->objects.length, object_slots);
    for (int slot = 0; slot < limit; ++slot) {
        const auto* object = local->objects.table[slot];
        const auto candidate = identify_local_building(*local, object, slot, type_index);
        if (!candidate) continue;
        constexpr std::uint32_t coord_mask = 0x63637;
        const auto x = std::bit_cast<std::int32_t>(field<std::uint32_t>(object, 0x10) ^ coord_mask);
        const auto y = std::bit_cast<std::int32_t>(field<std::uint32_t>(object, 0x14) ^ coord_mask);
        const auto distance = std::abs(static_cast<std::int64_t>(x) - world_x) +
                              std::abs(static_cast<std::int64_t>(y) - world_y);
        if (distance >= best) continue;
        best = distance;
        nearest = candidate;
        if (!distance) break;
    }
    if (!nearest) return false;
    *building = *nearest;
    return true;
}

namespace {
bool native_aircraft_speed(std::uintptr_t base, const void* unit, std::int32_t& result) noexcept {
    const auto vtable = field<const void*>(unit, 0);
    const auto get_speed = base + 0x208720;
    if (!pointer_entry(vtable) || field<std::uintptr_t>(vtable, 0x17c) != get_speed) return false;

    constexpr std::uint8_t speed_entry[]{0x55,0x8b,0xec,0x51,0x53,0x57,0x8b,0xd9,0xe8,0xb3,0x23,0,0};
    constexpr std::uint8_t base_speed_entry[]{0x53,0x57,0x8b,0xf9,0x8b,0x4f,0x18,0x0f,0xbf,0x9f,0x9a,0,0,0};
    constexpr std::uint8_t action_entry[]{0x56,0x8b,0xf1,0x83,0xbe,0xdc,0,0,0,0};
    if (std::memcmp(reinterpret_cast<const void*>(get_speed), speed_entry, sizeof speed_entry) ||
        std::memcmp(reinterpret_cast<const void*>(base + 0x20aae0), base_speed_entry, sizeof base_speed_entry) ||
        std::memcmp(reinterpret_cast<const void*>(base + 0x208450), action_entry, sizeof action_entry))
        return false;

    // Air mode bypasses land modifiers. Mode 1 bypasses the group speed cap.
    // The order lookup writes only to the copied cursor fields through +0xd4.
    alignas(4) std::array<std::byte, 0xe4> snapshot;
    std::memcpy(snapshot.data(), unit, snapshot.size());
    using NativeSpeed = int (__thiscall *)(void*, int, int, int);
    result = reinterpret_cast<NativeSpeed>(get_speed)(snapshot.data(), 0, 0, 1);
    return result >= 3;
}

std::uint32_t read_aircraft_sample(const RONModBaseGarrisonObjectV1* aircraft,
    RONModBaseAircraftFuelV1* fuel, std::int32_t* speed) noexcept {
    if (!fuel) return RONMODBASE_READ_AIRCRAFT_FUEL_INVALID_ARGUMENT;
    *fuel = {};
    if (!regular_garrison_id(aircraft)) return RONMODBASE_READ_AIRCRAFT_FUEL_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!live_world_frame(frame)) return RONMODBASE_READ_AIRCRAFT_FUEL_UNAVAILABLE;

    const auto objects = *reinterpret_cast<const std::byte* const*>(frame->base + 0x80618c);
    const auto constants = *reinterpret_cast<const void* const*>(frame->base + 0x8061f0);
    if (!pointer_entry(objects) || !pointer_entry(constants) || field<int>(objects, 0x1f4) != 1)
        return RONMODBASE_READ_AIRCRAFT_FUEL_UNAVAILABLE;
    const GarrisonView view{frame->base, objects, reinterpret_cast<const std::byte*>(frame->base + 0x80aeb0), nullptr};
    const auto unit = resident_unit(view, *aircraft);
    if (!unit.data) return RONMODBASE_READ_AIRCRAFT_FUEL_AIRCRAFT_MISSING;
    const auto type = field<const void*>(unit.data, 0x18);
    if (!pointer_entry(type) || field<const void*>(unit.object, 0x18) != type || field<int>(type, 0x218) != 2)
        return RONMODBASE_READ_AIRCRAFT_FUEL_UNSUPPORTED_TYPE;

    const auto consumed = field<std::int16_t>(unit.data, 0x96);
    const auto recharge = field<int>(constants, 0xa0);
    if (consumed < 0 || recharge < 0) return RONMODBASE_READ_AIRCRAFT_FUEL_UNAVAILABLE;
    constexpr int space_program_type = 542;
    const auto types = unit_list(reinterpret_cast<const void*>(frame->base + 0xa85dcc));
    const auto wonder_type = object_entry(types, space_program_type);
    const auto leaders = *reinterpret_cast<const void* const*>(frame->base + 0x8061e0);
    const auto constants_view = *reinterpret_cast<const void* const*>(frame->base + 0x8061e4);
    if (field<int>(type, 0x2ec) != 0 &&
        (!pointer_entry(leaders) || !pointer_entry(constants_view) || !pointer_entry(wonder_type) ||
         !pointer_entry(field<const void*>(wonder_type, 0))))
        return RONMODBASE_READ_AIRCRAFT_FUEL_UNAVAILABLE;

    constexpr std::uint8_t mana_entry[]{0x56,0x57,0x8b,0xf9,0x8b,0x4f,0x18,0x8b,0xb1,0xec,0x02,0,0};
    const auto mana = frame->base + 0x209a50;
    if (std::memcmp(reinterpret_cast<const void*>(mana), mana_entry, sizeof mana_entry))
        return RONMODBASE_READ_AIRCRAFT_FUEL_UNAVAILABLE;
    using NativeMana = int (__thiscall *)(const void*);
    const auto capacity = reinterpret_cast<NativeMana>(mana)(unit.data);
    if (capacity < 0) return RONMODBASE_READ_AIRCRAFT_FUEL_UNAVAILABLE;
    std::int32_t speed_value{};
    if (speed && !native_aircraft_speed(frame->base, unit.data, speed_value))
        return RONMODBASE_READ_AIRCRAFT_FUEL_UNAVAILABLE;
    *fuel = {capacity, consumed, std::max(0, capacity - consumed), recharge};
    if (speed) *speed = speed_value;
    return RONMODBASE_READ_AIRCRAFT_FUEL_OK;
}
}

namespace {
using NativeTypeMatch = int(__thiscall*)(const void*, int, int);
NativeTypeMatch trusted_type_match(std::uintptr_t image) noexcept {
    const auto address = image + aircraft_orders::type_is_rva;
    const auto& entry = aircraft_orders::type_is_entry;
    return !std::memcmp(reinterpret_cast<const void*>(address), entry.data(), entry.size())
        ? reinterpret_cast<NativeTypeMatch>(address) : nullptr;
}
}

std::uint32_t SimulationDispatch::match_resident_unit_type(const RONModBaseGarrisonObjectV1* unit,
    std::int32_t family, std::uint32_t* matched) noexcept {
    if (matched) *matched = 0;
    if (!matched || !regular_garrison_id(unit) || family < 0 || family > 0xffff)
        return RONMODBASE_READ_GARRISON_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!live_world_frame(frame)) return RONMODBASE_READ_GARRISON_UNAVAILABLE;
    const auto objects = *reinterpret_cast<const std::byte* const*>(frame->base + 0x80618c);
    if (!pointer_entry(objects) || field<int>(objects, 0x1f4) != 1)
        return RONMODBASE_READ_GARRISON_UNAVAILABLE;

    const GarrisonView view{frame->base, objects, reinterpret_cast<const std::byte*>(frame->base + 0x80aeb0), nullptr};
    const auto occupant = resident_unit(view, *unit);
    if (!occupant.data) return RONMODBASE_READ_GARRISON_UNIT_MISSING;
    const auto* type = field<const void*>(occupant.data, 0x18);
    if (!pointer_entry(type) || !pointer_entry(field<const void*>(type, 0)))
        return RONMODBASE_READ_GARRISON_UNAVAILABLE;
    const auto match = trusted_type_match(frame->base);
    if (!match) return RONMODBASE_READ_GARRISON_UNAVAILABLE;
    *matched = match(type, family, 0) != 0;
    return RONMODBASE_READ_GARRISON_OK;
}

std::uint32_t SimulationDispatch::read_simulation_players(RONModBaseSimulationPlayersV1* players) noexcept {
    if (!players) return RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT;
    *players = {};
    const auto* frame = active_frame;
    if (!live_world_frame(frame)) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
    const auto leaders = reinterpret_cast<const std::byte*>(frame->base + 0xa3a390);
    const auto leaders_view = *reinterpret_cast<const std::byte* const*>(frame->base + 0x8061e0);
    if (!pointer_entry(leaders_view)) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;

    constexpr std::size_t leader_stride = 0x6eec;
    RONModBaseSimulationPlayersV1 snapshot{};
    for (int owner = 0; owner < 8; ++owner) {
        const auto* leader = leaders + owner * leader_stride;
        const auto flags = field<std::uint32_t>(leader, 0);
        if (!(flags & 1)) continue;
        if (field<int>(leader, 8) != owner) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
        snapshot.active_mask |= 1u << owner;
        if (flags & 4) snapshot.human_mask |= 1u << owner;
    }
    for (int owner = 0; owner < 8; ++owner) {
        if (!(snapshot.active_mask & (1u << owner))) continue;
        const auto* leader = leaders + owner * leader_stride;
        for (int other = 0; other < 8; ++other) {
            const auto bit = 1u << other;
            if (owner == other || !(snapshot.active_mask & bit)) continue;
            const auto* opponent = leaders_view + other * leader_stride;
            const auto outgoing = field<int>(leader, 0x74 + other * sizeof(int)) == 0;
            if (outgoing) snapshot.outgoing_enemy_mask[owner] |= bit;
            if (outgoing || field<int>(opponent, 0x74 + owner * sizeof(int)) == 0)
                snapshot.enemy_mask[owner] |= bit;
        }
    }
    *players = snapshot;
    return RONMODBASE_SIMULATION_UNITS_OK;
}

std::uint32_t SimulationDispatch::read_resident_unit_location(const RONModBaseGarrisonObjectV1* unit,
    RONModBaseResidentUnitLocationV1* location) noexcept {
    if (location) *location = {};
    if (!location || !regular_garrison_id(unit)) return RONMODBASE_READ_GARRISON_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!live_world_frame(frame)) return RONMODBASE_READ_GARRISON_UNAVAILABLE;
    const auto objects = *reinterpret_cast<const std::byte* const*>(frame->base + 0x80618c);
    if (!pointer_entry(objects) || field<int>(objects, 0x1f4) != 1)
        return RONMODBASE_READ_GARRISON_UNAVAILABLE;

    const GarrisonView view{frame->base, objects, reinterpret_cast<const std::byte*>(frame->base + 0x80aeb0), nullptr};
    const auto resident = resident_unit(view, *unit);
    if (!resident.data) return RONMODBASE_READ_GARRISON_UNIT_MISSING;
    const auto* type = field<const void*>(resident.data, 0x18);
    if (!pointer_entry(type)) return RONMODBASE_READ_GARRISON_UNAVAILABLE;
    *location = {object_coordinate(resident.object, 0x10), object_coordinate(resident.object, 0x14),
        field<int>(type, 0x218), field<std::int16_t>(resident.data, 0x82) >= 0};
    return RONMODBASE_READ_GARRISON_OK;
}

namespace {
template<class Visit>
void visit_resident_units(const GarrisonView& view, int owner, int domain, Visit accept) noexcept {
    const auto object_list = unit_list(view.objects + 4 + owner * owner_list_stride);
    const auto data_list = unit_list(view.units + owner * owner_list_stride);
    const auto limit = std::min({field<int>(view.objects, 0x15c + owner * sizeof(int)),
        object_list.length, data_list.length, object_slots});
    for (int slot = 0; slot < limit; ++slot) {
        const auto* data = data_list.table[slot];
        if (!object_identity(data, owner, slot)) continue;
        const auto* type = field<const void*>(data, 0x18);
        if (!pointer_entry(type)) continue;
        const auto movement = field<int>(type, 0x218);
        if (domain >= 0 && movement != domain) continue;
        const auto uid = field<std::uint16_t>(data, 0x30);
        if (resident_unit(view, {owner, slot, uid}).data)
            accept(RONModBaseGarrisonOccupantV1{owner, slot, uid, field<int>(type, 4), movement}, type);
    }
}

GarrisonView resident_view() noexcept {
    const auto* frame = active_frame;
    if (!live_world_frame(frame)) return {};
    const auto* objects = *reinterpret_cast<const std::byte* const*>(frame->base + 0x80618c);
    if (!pointer_entry(objects) || field<int>(objects, 0x1f4) != 1) return {};
    return {frame->base, objects, reinterpret_cast<const std::byte*>(frame->base + 0x80aeb0), nullptr};
}
}

std::uint32_t SimulationDispatch::read_resident_units(std::int32_t owner, std::int32_t domain,
    RONModBaseGarrisonOccupantV1* units, std::uint32_t capacity, std::uint32_t* count) noexcept {
    if (count) *count = 0;
    if (!count || owner < 0 || owner >= 8 || domain < -1) return RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT;
    const auto view = resident_view();
    if (!view.objects) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;

    visit_resident_units(view, owner, domain, [&](const auto&, const void*) { ++*count; });
    if (!units) return RONMODBASE_SIMULATION_UNITS_OK;
    if (capacity < *count) return RONMODBASE_SIMULATION_UNITS_BUFFER_TOO_SMALL;
    std::uint32_t index{};
    visit_resident_units(view, owner, domain, [&](const auto& unit, const void*) { units[index++] = unit; });
    return RONMODBASE_SIMULATION_UNITS_OK;
}

std::uint32_t SimulationDispatch::count_resident_units(std::int32_t owner, std::int32_t domain,
    std::uint32_t role_mask, std::uint32_t* count) noexcept {
    if (count) *count = 0;
    if (!count || owner < 0 || owner >= 8 || domain < -1) return RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT;
    const auto view = resident_view();
    if (!view.objects) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
    visit_resident_units(view, owner, domain, [&](const auto&, const void* type) {
        if ((field<std::uint32_t>(type, 0x2c8) & role_mask) == role_mask) ++*count;
    });
    return RONMODBASE_SIMULATION_UNITS_OK;
}

namespace {
using ReadBuildingHits = int (__thiscall *)(const void*, int);

ReadBuildingHits trusted_building_hits(std::uintptr_t base) noexcept {
    constexpr std::uint8_t entry[]{0x55,0x8b,0xec,0x83,0x7d,0x08,0x00,0x56,0x57,0x8b,0xf1};
    const auto* vtable = reinterpret_cast<const void*>(base + 0x742174);
    const auto hits = base + 0x22e740;
    if (field<std::uintptr_t>(vtable, 0x11c) != hits ||
        field<std::uintptr_t>(vtable, 0x4c) != base + 0x72350 ||
        std::memcmp(reinterpret_cast<const void*>(hits), entry, sizeof entry))
        return nullptr;
    return reinterpret_cast<ReadBuildingHits>(hits);
}

RONModBaseSimulationBuildingV1 sample_building(const void* object, int owner, int slot,
    int type, ReadBuildingHits hits) noexcept {
    const auto active = field<std::uint8_t>(object, 8) & 1u;
    return {{owner, slot, field<std::uint16_t>(object, 0x30)},
        object_coordinate(object, 0x10), object_coordinate(object, 0x14), type,
        active ? hits(object, 0) : 0, field<int>(object, 0x24), active};
}
}

std::uint32_t SimulationDispatch::read_filtered_units(std::int32_t owner, std::int32_t domain, std::uint32_t role_mask,
    RONModBaseSimulationUnitV1* units, std::uint32_t capacity, std::uint32_t* count) noexcept {
    if (count) *count = 0;
    if (!count || owner < 0 || owner >= 8 || domain < -1) return RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!live_world_frame(frame)) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
    const auto objects = *reinterpret_cast<const std::byte* const*>(frame->base + 0x80618c);
    if (!pointer_entry(objects) || field<int>(objects, 0x1f4) != 1)
        return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;

    const auto visit = [&](auto accept) {
        visit_owner_units(*frame, objects, owner, false, false,
            [&](const void* unit, int, int slot, std::uint16_t uid, int x, int y, bool outside) {
                if (outside || field<std::int16_t>(unit, 0x82) >= 0) return;
                const auto* type = field<const void*>(unit, 0x18);
                if (!pointer_entry(type) || (domain >= 0 && field<int>(type, 0x218) != domain) ||
                    (field<std::uint32_t>(type, 0x2c8) & role_mask) != role_mask) return;
                accept(RONModBaseSimulationUnitV1{owner, slot, uid, field<int>(type, 4), x, y, 0});
            });
    };
    visit([&](const auto&) { ++*count; });
    if (!units) return RONMODBASE_SIMULATION_UNITS_OK;
    if (capacity < *count) return RONMODBASE_SIMULATION_UNITS_BUFFER_TOO_SMALL;
    std::uint32_t index{};
    visit([&](const auto& unit) { units[index++] = unit; });
    return RONMODBASE_SIMULATION_UNITS_OK;
}

namespace {
constexpr int min_trainable_type = 50, max_trainable_type = 413;

bool trainable_unit_index(int index) noexcept {
    return index >= min_trainable_type && index <= max_trainable_type;
}

bool live_ai_frame(const FrameView* frame) noexcept {
    return live_world_frame(frame) && simulation_work::frame(static_cast<const std::byte*>(frame->game)) > 0 &&
        *reinterpret_cast<const void* const*>(frame->base + 0x8061e8) == frame->game;
}

void* active_ai_leader(std::uintptr_t image, int owner) noexcept {
    auto* leader = reinterpret_cast<void*>(image + 0xa3a390 + owner * 0x6eec);
    return (field<std::uint32_t>(leader, 0) & 5) == 1 && field<int>(leader, 8) == owner ? leader : nullptr;
}

const void* production_unit_type(std::uintptr_t image, int index) noexcept {
    if (!trainable_unit_index(index)) return nullptr;
    const auto* unit_types = *reinterpret_cast<const void* const*>(image + 0x8061fc);
    if (unit_types != reinterpret_cast<const void*>(image + 0x80a264)) return nullptr;
    const auto* type = object_entry(unit_list(unit_types), index);
    if (!pointer_entry(type) || field<std::uintptr_t>(type, 0) != image + 0x741fd4 ||
        field<int>(type, 4) != index ||
        object_entry(unit_list(reinterpret_cast<const void*>(image + 0xa85dc8)), index) != type) return nullptr;
    return type;
}

template<std::size_t N>
bool production_entry(std::uintptr_t image, std::uintptr_t rva, const std::uint8_t (&expected)[N]) noexcept {
    return !std::memcmp(reinterpret_cast<const void*>(image + rva), expected, N);
}

using NativeTypeAvailable = int(__thiscall*)(const void*, int, int);
NativeTypeAvailable trusted_type_available(std::uintptr_t image) noexcept {
    constexpr std::uintptr_t rva = 0x2e33a0;
    constexpr std::uint8_t entry[]{0x55,0x8b,0xec,0x51,0x56,0x57,0x8b,0x7d,0x08};
    return production_entry(image, rva, entry) ? reinterpret_cast<NativeTypeAvailable>(image + rva) : nullptr;
}

using NativeCanPay = int(__thiscall*)(const void*, int, int, int, int);
NativeCanPay trusted_production_cost(std::uintptr_t image, const void* type) noexcept {
    constexpr std::uintptr_t rva = 0x267570;
    constexpr std::uint8_t entry[]{0x55,0x8b,0xec,0xa1};
    const auto* vtable = field<const void*>(type, 0);
    if (!production_entry(image, rva, entry) ||
        field<std::uintptr_t>(reinterpret_cast<const void*>(image + rva), 4) != image + 0x8061e8 ||
        field<std::uintptr_t>(vtable, 0x84) != image + rva) return nullptr;
    return reinterpret_cast<NativeCanPay>(image + rva);
}
}

std::uint32_t SimulationDispatch::count_resident_unit_families(std::int32_t owner, std::int32_t domain,
    std::uint32_t role_mask, const std::int32_t* families, std::uint32_t family_count,
    std::uint32_t* counts, std::uint32_t* total) noexcept {
    if (total) *total = 0;
    if (!total || !counts || !families || owner < 0 || owner >= 8 || domain < -1 ||
        !family_count || family_count > max_trainable_type - min_trainable_type + 1)
        return RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT;
    const std::span requested(families, family_count);
    if (!std::ranges::all_of(requested, trainable_unit_index)) return RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT;
    const auto view = resident_view();
    const auto match = view.objects ? trusted_type_match(view.image) : nullptr;
    if (!match) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;

    struct Bucket {
        const void* type{};
        std::uint32_t count{};
    };
    std::array<Bucket, max_trainable_type - min_trainable_type + 1> buckets{};
    bool unsupported{};
    visit_resident_units(view, owner, domain, [&](const auto& unit, const void* type) {
        if ((field<std::uint32_t>(type, 0x2c8) & role_mask) != role_mask) return;
        if (!trainable_unit_index(unit.type_index)) {
            unsupported = true;
            return;
        }
        auto& bucket = buckets[unit.type_index - min_trainable_type];
        if (bucket.type && bucket.type != type) {
            unsupported = true;
            return;
        }
        bucket.type = type;
        ++bucket.count;
    });
    if (unsupported) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;

    std::fill_n(counts, family_count, 0u);
    for (const auto& bucket : buckets) {
        if (!bucket.count) continue;
        *total += bucket.count;
        // Classify once per live type, preserving the caller's first-family priority.
        for (std::uint32_t index = 0; index < family_count; ++index) {
            if (!match(bucket.type, families[index], 0)) continue;
            counts[index] += bucket.count;
            break;
        }
    }
    return RONMODBASE_SIMULATION_UNITS_OK;
}

std::uint32_t SimulationDispatch::read_ai_population(std::int32_t owner, RONModBaseAiPopulationV1* population) noexcept {
    if (population) *population = {};
    if (!population || owner < 0 || owner >= 8) return RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!live_ai_frame(frame)) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
    const auto* leader = active_ai_leader(frame->base, owner);
    if (!leader) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
    *population = {field<int>(leader, 0x7e4), field<int>(leader, 0x940), field<int>(leader, 0x9e0)};
    return RONMODBASE_SIMULATION_UNITS_OK;
}

std::uint32_t SimulationDispatch::read_ai_unit_training(std::int32_t owner, std::int32_t family,
    RONModBaseAiUnitTrainingV1* training) noexcept {
    if (training) *training = {-1, 0, 0, 0};
    if (!training || owner < 0 || owner >= 8 || !trainable_unit_index(family))
        return RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!live_ai_frame(frame)) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
    const auto image = frame->base;
    const auto* leader = active_ai_leader(image, owner);
    if (!leader || !production_unit_type(image, family)) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;

    constexpr std::uintptr_t graft = 0x2e30f0, upgrade = 0x2e3140;
    constexpr std::uint8_t graft_entry[]{0x55,0x8b,0xec,0x53,0x56,0x8b,0x75,0x08};
    constexpr std::uint8_t upgrade_entry[]{0x55,0x8b,0xec,0x53,0x8b,0x5d,0x08,0x56,0x57};
    const auto available = trusted_type_available(image);
    if (!available || !production_entry(image, graft, graft_entry) || !production_entry(image, upgrade, upgrade_entry))
        return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
    training->controlled_population = field<int>(leader, 0x940);
    using Resolve = int(__thiscall*)(const void*, int);
    const auto player_family = reinterpret_cast<Resolve>(image + graft)(leader, family);
    if (!production_unit_type(image, player_family)) return RONMODBASE_SIMULATION_UNITS_OK;
    const auto type = reinterpret_cast<Resolve>(image + upgrade)(leader, player_family);
    if (!production_unit_type(image, type)) return RONMODBASE_SIMULATION_UNITS_OK;
    training->type_index = type;
    training->queued = field<std::uint16_t>(leader, 0x5a22 + type * 2);
    training->available = available(leader, type, 1) == 4;
    return RONMODBASE_SIMULATION_UNITS_OK;
}

std::uint32_t SimulationDispatch::read_ai_unit_training_v2(std::int32_t owner, std::int32_t family,
    RONModBaseAiUnitTrainingV2* training) noexcept {
    if (!training) return RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT;
    *training = {};
    const auto status = read_ai_unit_training(owner, family, &training->unit);
    if (status != RONMODBASE_SIMULATION_UNITS_OK || training->unit.type_index < 0) return status;
    const auto* type = production_unit_type(active_frame->base, training->unit.type_index);
    if (!type) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
    const auto cost = field<int>(type, 0x2f0);
    const auto slots = field<int>(type, 0x308);
    if (cost < 0 || slots <= 0 || slots > object_slots) {
        training->unit.available = 0;
    } else {
        training->population_cost = static_cast<std::uint32_t>(cost);
        training->unit_slots = static_cast<std::uint32_t>(slots);
    }
    return RONMODBASE_SIMULATION_UNITS_OK;
}

std::uint32_t SimulationDispatch::read_player_unit_budget(std::int32_t owner,
    RONModBasePlayerUnitBudgetV1* budget) noexcept {
    if (budget) *budget = {};
    if (!budget || owner < 0 || owner >= 8) return RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT;
    const auto view = resident_view();
    if (!view.objects) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
    const auto image = view.image;
    const auto* leader = reinterpret_cast<const void*>(image + 0xa3a390 + owner * 0x6eec);
    if (!(field<std::uint32_t>(leader, 0) & 1) || field<int>(leader, 8) != owner)
        return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;

    constexpr std::uint8_t range_push[]{0x68};
    constexpr std::uint8_t allocate[]{0x6a,0x00,0x57,0x8b,0xca,0xe8,0x24,0xcc,0xff,0xff};
    constexpr std::uint8_t reuse[]{0xf6,0x41,0x08,0x01,0x75,0x2c,0x66,0x83,0x79,0x32,0x00,0x75,0x25,
        0x8b,0x01,0xff,0x50,0x18,0x85,0xc0,0x0f,0x84,0xa6,0x00,0x00,0x00};
    constexpr std::uint8_t check_subordinate[]{0x8b,0x04,0xb0,0x66,0x83,0xb8,0x8e,0x00,0x00,0x00,0x00,
        0x0f,0x8c,0x8e,0x00,0x00,0x00};
    const auto end = *reinterpret_cast<const int*>(image + 0x8ab300);
    if (end <= 0 || end > object_slots || !production_entry(image, 0x25e12d, range_push) ||
        !production_entry(image, 0x25e132, allocate) || !production_entry(image, 0x25adbc, reuse) ||
        !production_entry(image, 0x25addd, check_subordinate) ||
        field<int>(reinterpret_cast<const void*>(image + 0x25e12d), 1) != end)
        return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;

    const auto* descriptor = view.objects + 4 + owner * owner_list_stride;
    const auto objects = unit_list(descriptor);
    const auto units = unit_list(view.units + owner * owner_list_stride);
    const auto mark = field<int>(view.objects, 0x15c + owner * sizeof(int));
    if (!objects.table || mark < 0 || mark > end || mark > objects.length || field<int>(descriptor, 8) < end)
        return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;

    RONModBasePlayerUnitBudgetV1 result{};
    result.free_slots = static_cast<std::uint32_t>(end - mark);
    visit_resident_units(view, owner, -1, [&](const auto&, const void*) { ++result.live_slots; });
    for (int slot = 0; slot < mark; ++slot) {
        const auto* object = object_entry(objects, slot);
        const auto* unit = object_entry(units, slot);
        if (!object_identity(object, owner, slot) || (field<std::uint8_t>(object, 8) & 1) ||
            field<std::uint16_t>(object, 0x32) || !object_identity(unit, owner, slot) ||
            field<std::int16_t>(unit, 0x8e) >= 0) continue;
        // A physically contained resident can have an inactive terrain record.
        if (resident_unit(view, {owner, slot, field<std::uint16_t>(object, 0x30)}).data) continue;
        ++result.free_slots;
    }

    for (int index = min_trainable_type; index <= max_trainable_type; ++index) {
        const auto queued = field<std::uint16_t>(leader, 0x5a22 + index * 2);
        if (!queued) continue;
        const auto* type = production_unit_type(image, index);
        if (!type) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
        const auto cost = field<int>(type, 0x2f0);
        const auto slots = field<int>(type, 0x308);
        if (cost < 0 || slots <= 0 || slots > object_slots) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
        result.queued_population += static_cast<std::uint64_t>(queued) * cost;
        result.queued_slots += static_cast<std::uint64_t>(queued) * slots;
    }
    *budget = result;
    return RONMODBASE_SIMULATION_UNITS_OK;
}

std::uint32_t SimulationDispatch::queue_ai_unit_training(const RONModBaseGarrisonObjectV1* trainer,
    std::int32_t type_index) noexcept {
    if (!regular_garrison_id(trainer) || !trainable_unit_index(type_index))
        return RONMODBASE_AI_UNIT_TRAINING_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!live_ai_frame(frame)) return RONMODBASE_AI_UNIT_TRAINING_UNAVAILABLE;
    const auto image = frame->base;
    const auto* leader = active_ai_leader(image, trainer->owner);
    GarrisonView view{};
    if (!leader || garrison_view(trainer->owner, trainer->object_slot, trainer->object_uid, view) != RONMODBASE_READ_GARRISON_OK ||
        !is_mapped_building(*frame, view.container) || !(field<std::uint8_t>(view.container, 8) & 4))
        return RONMODBASE_AI_UNIT_TRAINING_TRAINER_MISSING;
    const auto* type = production_unit_type(image, type_index);
    if (!type) return RONMODBASE_AI_UNIT_TRAINING_TYPE_UNAVAILABLE;
    constexpr std::uintptr_t queue = 0x220f40;
    constexpr std::uint8_t queue_entry[]{0x55,0x8b,0xec,0x6a,0xff,0x68};
    const auto available = trusted_type_available(image);
    const auto can_pay = trusted_production_cost(image, type);
    if (!available || !can_pay || !production_entry(image, queue, queue_entry) ||
        field<std::uintptr_t>(reinterpret_cast<const void*>(image + queue), 6) != image + 0x6892b6)
        return RONMODBASE_AI_UNIT_TRAINING_UNAVAILABLE;
    if (available(leader, type_index, 1) != 4) return RONMODBASE_AI_UNIT_TRAINING_TYPE_UNAVAILABLE;
    if (can_pay(type, trainer->owner, -1, trainer->object_slot, 0) <= 0)
        return RONMODBASE_AI_UNIT_TRAINING_CANNOT_PAY;
    using Queue = int(__thiscall*)(void*, int, int);
    return reinterpret_cast<Queue>(image + queue)(const_cast<void*>(view.container), type_index, 0) == 0
        ? RONMODBASE_AI_UNIT_TRAINING_QUEUED : RONMODBASE_AI_UNIT_TRAINING_NATIVE_REFUSAL;
}

std::uint32_t SimulationDispatch::raise_ai_air_weight(std::int32_t owner, std::int32_t minimum) noexcept {
    if (owner < 0 || owner >= 8 || minimum < 1 || minimum > 0x8000)
        return RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!live_ai_frame(frame)) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
    auto* leader = active_ai_leader(frame->base, owner);
    if (!leader) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
    auto& weight = *reinterpret_cast<std::int32_t*>(static_cast<std::byte*>(leader) + 0x79c);
    weight = std::max(weight, minimum);
    return RONMODBASE_SIMULATION_UNITS_OK;
}

std::uint32_t SimulationDispatch::produce_ai_city_building(const RONModBaseGarrisonObjectV1* center,
    std::int32_t city_slot, std::int32_t building_type) noexcept {
    constexpr int first_build_type = 0x19e, last_build_type = 0x21e;
    if (!regular_garrison_id(center) || city_slot < 0 || city_slot >= object_slots ||
        building_type < first_build_type || building_type > last_build_type)
        return RONMODBASE_AI_CITY_BUILDING_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!live_ai_frame(frame)) return RONMODBASE_AI_CITY_BUILDING_UNAVAILABLE;

    const auto image = frame->base;
    const int owner = center->owner;
    auto* leader = active_ai_leader(image, owner);
    if (!leader) return RONMODBASE_AI_CITY_BUILDING_CITY_MISSING;
    const auto cities = unit_list(reinterpret_cast<const void*>(image + 0x809960 + owner * owner_list_stride));
    const auto* city = object_entry(cities, city_slot);
    if (!pointer_entry(city) || city_slot >= field<int>(leader, 0x408) || !(field<std::uint16_t>(city, 4) & 1) ||
        field<std::int16_t>(city, 6) != city_slot || field<std::int16_t>(city, 8) != center->object_slot ||
        field<std::int8_t>(city, 0x5e) != owner) return RONMODBASE_AI_CITY_BUILDING_CITY_MISSING;

    GarrisonView view{};
    if (garrison_view(owner, center->object_slot, center->object_uid, view) != RONMODBASE_READ_GARRISON_OK ||
        !is_mapped_building(*frame, view.container) || (field<std::uint8_t>(view.container, 8) & 0x24) != 0x24 ||
        field<std::int16_t>(view.container, 0x72) != city_slot)
        return RONMODBASE_AI_CITY_BUILDING_CITY_MISSING;

    const auto room = building_room(image, owner);
    if (room != RONMODBASE_BUILDING_ROOM_AVAILABLE)
        return room == RONMODBASE_BUILDING_ROOM_FULL ? RONMODBASE_AI_CITY_BUILDING_NO_ROOM
                                                   : RONMODBASE_AI_CITY_BUILDING_UNAVAILABLE;
    const auto* build_types = *reinterpret_cast<const void* const*>(image + 0x8061f4);
    if (build_types != reinterpret_cast<const void*>(image + 0x80aa90))
        return RONMODBASE_AI_CITY_BUILDING_UNAVAILABLE;
    const auto* type = object_entry(unit_list(build_types), building_type);
    const auto types = unit_list(reinterpret_cast<const void*>(image + 0xa85dc8));
    if (!pointer_entry(type) || field<std::uintptr_t>(type, 0) != image + 0x742b94 ||
        field<int>(type, 4) != building_type || object_entry(types, building_type) != type)
        return RONMODBASE_AI_CITY_BUILDING_TYPE_UNAVAILABLE;

    constexpr std::uintptr_t produce = 0x2e1400;
    constexpr std::uint8_t produce_entry[]{0x55,0x8b,0xec,0x81,0xec,0x98,0x0a,0,0,0x53,0x8b,0xd9};
    const auto available = trusted_type_available(image);
    const auto can_pay = trusted_production_cost(image, type);
    if (!available || !can_pay || !production_entry(image, produce, produce_entry))
        return RONMODBASE_AI_CITY_BUILDING_UNAVAILABLE;

    using Produce = int(__thiscall*)(void*, int, int, int);
    if (available(leader, building_type, 1) != 4) return RONMODBASE_AI_CITY_BUILDING_TYPE_UNAVAILABLE;
    // The raw balance may still include resources reserved by the normal AI planner.
    if (can_pay(type, owner, city_slot, -1, 0) <= 0)
        return RONMODBASE_AI_CITY_BUILDING_CANNOT_PAY;
    return reinterpret_cast<Produce>(image + produce)(leader, building_type, center->object_slot, 0) == 0
        ? RONMODBASE_AI_CITY_BUILDING_CREATED : RONMODBASE_AI_CITY_BUILDING_NATIVE_REFUSAL;
}

std::uint32_t SimulationDispatch::read_simulation_buildings(std::int32_t owner, std::int32_t type_index,
    RONModBaseSimulationBuildingV1* buildings, std::uint32_t capacity, std::uint32_t* count) noexcept {
    if (count) *count = 0;
    if (!count || owner < 0 || owner >= 8 || type_index < -1) return RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!live_world_frame(frame)) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
    const auto base = frame->base;
    const auto objects = *reinterpret_cast<const std::byte* const*>(base + 0x80618c);
    const auto first = *reinterpret_cast<const int*>(base + 0x8ab300);
    const auto end = *reinterpret_cast<const int*>(base + 0x8ab304);
    if (!pointer_entry(objects) || field<int>(objects, 0x1f4) != 1 || first < 0 || end <= first || end > object_slots)
        return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;

    const auto list = unit_list(objects + 4 + owner * owner_list_stride);
    const auto limit = std::min({field<int>(objects, 0x184 + owner * sizeof(int)), end, list.length});
    const auto visit = [&](auto accept) {
        for (int slot = first; slot < limit; ++slot) {
            const auto* object = list.table[slot];
            if (!active_object(object, owner, slot) || !is_mapped_building(*frame, object)) continue;
            const auto* type = field<const void*>(object, 0x18);
            if (!pointer_entry(type)) continue;
            const auto index = field<int>(type, 4);
            if (type_index < 0 || index == type_index) accept(object, slot, index);
        }
    };
    visit([&](auto...) { ++*count; });
    if (!buildings || !*count) return RONMODBASE_SIMULATION_UNITS_OK;
    if (capacity < *count) return RONMODBASE_SIMULATION_UNITS_BUFFER_TOO_SMALL;
    const auto hits = trusted_building_hits(base);
    if (!hits) {
        *count = 0;
        return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
    }
    std::uint32_t index{};
    visit([&](const void* object, int slot, int type) {
        buildings[index++] = sample_building(object, owner, slot, type, hits);
    });
    return RONMODBASE_SIMULATION_UNITS_OK;
}

std::uint32_t SimulationDispatch::read_ai_trainers(std::int32_t owner, std::int32_t family,
    RONModBaseAiTrainerV1* trainers, std::uint32_t capacity, std::uint32_t* count) noexcept {
    if (count) *count = 0;
    if (!count || owner < 0 || owner >= 8 || family < 0 || family > 0xffff)
        return RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!live_ai_frame(frame) || !active_ai_leader(frame->base, owner))
        return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
    const auto view = resident_view();
    const auto match = view.objects ? trusted_type_match(view.image) : nullptr;
    if (!match) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;

    const auto first = *reinterpret_cast<const int*>(view.image + 0x8ab300);
    const auto end = *reinterpret_cast<const int*>(view.image + 0x8ab304);
    if (first < 0 || end <= first || end > object_slots) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
    const auto list = unit_list(view.objects + 4 + owner * owner_list_stride);
    const auto limit = std::min({field<int>(view.objects, 0x184 + owner * sizeof(int)), end, list.length});
    const auto visit = [&](auto accept) {
        for (int slot = first; slot < limit; ++slot) {
            const auto* building = list.table[slot];
            if (!active_object(building, owner, slot) || !(field<std::uint8_t>(building, 8) & 4) ||
                !is_mapped_building(*frame, building)) continue;
            const auto* type = field<const void*>(building, 0x18);
            if (!pointer_entry(type) || !pointer_entry(field<const void*>(type, 0)) || !match(type, family, 0)) continue;
            const auto queued = field<std::uint8_t>(building, 0x82);
            const auto slots = field<int>(building, 0x88);
            if (slots <= 0 || queued > slots) continue;
            accept(building, slot, queued, slots);
        }
    };
    visit([&](auto...) { ++*count; });
    if (!trainers) return RONMODBASE_SIMULATION_UNITS_OK;
    if (capacity < *count) return RONMODBASE_SIMULATION_UNITS_BUFFER_TOO_SMALL;
    std::uint32_t index{};
    visit([&](const void* building, int slot, std::uint8_t queued, int slots) {
        trainers[index++] = {{owner, slot, field<std::uint16_t>(building, 0x30)}, queued, static_cast<std::uint32_t>(slots)};
    });
    return RONMODBASE_SIMULATION_UNITS_OK;
}

std::uint32_t SimulationDispatch::read_simulation_city_centers(RONModBaseSimulationCityCenterV1* cities,
    std::uint32_t capacity, std::uint32_t* count) noexcept {
    if (!count) return RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT;
    *count = 0;
    const auto* frame = active_frame;
    if (!live_world_frame(frame)) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;
    const auto view = resident_view();
    if (!view.objects) return RONMODBASE_SIMULATION_UNITS_UNAVAILABLE;

    const auto visit = [&](auto accept) {
        visit_cities(frame->base, [&](const void* city, int owner, int slot, bool) {
            const auto center_slot = field<std::int16_t>(city, 8);
            const auto* center = garrison_object_record(view, owner, center_slot);
            if (active_object(center, owner, center_slot) && is_mapped_building(*frame, center))
                accept(center, city, owner, slot, center_slot);
        });
    };
    visit([&](auto...) { ++*count; });
    if (!cities) return RONMODBASE_SIMULATION_UNITS_OK;
    if (capacity < *count) return RONMODBASE_SIMULATION_UNITS_BUFFER_TOO_SMALL;
    std::uint32_t index{};
    visit([&](const void* center, const void* city, int owner, int slot, int center_slot) {
        cities[index++] = {{owner, center_slot, field<std::uint16_t>(center, 0x30)}, slot,
            field<std::uint16_t>(city, 4), object_coordinate(center, 0x10), object_coordinate(center, 0x14)};
    });
    return RONMODBASE_SIMULATION_UNITS_OK;
}

std::uint32_t SimulationDispatch::read_city_buildings(std::int32_t owner, std::int32_t city_slot,
    RONModBaseCityBuildingsHeaderV1* city, RONModBaseCityBuildingV1* buildings,
    std::uint32_t capacity, std::uint32_t* count) noexcept {
    if (city) *city = {};
    if (count) *count = 0;
    if (!city || !count || owner < 0 || owner >= 8 || city_slot < 0 || city_slot >= object_slots)
        return RONMODBASE_READ_CITY_BUILDINGS_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!live_world_frame(frame)) return RONMODBASE_READ_CITY_BUILDINGS_UNAVAILABLE;

    const auto base = frame->base;
    const auto* leader = reinterpret_cast<const void*>(base + 0xa3a390 + owner * 0x6eec);
    const auto city_list = unit_list(reinterpret_cast<const void*>(base + 0x809960 + owner * owner_list_stride));
    const auto* record = object_entry(city_list, city_slot);
    if (!(field<std::uint32_t>(leader, 0) & 1) || city_slot >= field<int>(leader, 0x408) ||
        !pointer_entry(record) || field<std::int8_t>(record, 0x5e) != owner ||
        field<std::int16_t>(record, 6) != city_slot || !(field<std::uint16_t>(record, 4) & 1))
        return RONMODBASE_READ_CITY_BUILDINGS_CITY_MISSING;

    const auto objects = *reinterpret_cast<const std::byte* const*>(base + 0x80618c);
    const auto first_building = *reinterpret_cast<const int*>(base + 0x8ab300);
    const auto end_building = *reinterpret_cast<const int*>(base + 0x8ab304);
    if (!pointer_entry(objects) || field<int>(objects, 0x1f4) != 1 ||
        first_building < 0 || end_building <= first_building || end_building > object_slots)
        return RONMODBASE_READ_CITY_BUILDINGS_UNAVAILABLE;

    const auto list = unit_list(objects + 4 + owner * owner_list_stride);
    const auto center_slot = field<std::int16_t>(record, 8);
    if (center_slot < 0) return RONMODBASE_READ_CITY_BUILDINGS_INVALID_CHAIN;
    unsigned required = 0;
    std::bitset<object_slots> seen;
    // Vanilla follows city_down through Build objects in this owner's object table.
    for (int slot = center_slot; slot >= 0;) {
        if (slot < first_building || slot >= end_building || seen[slot])
            return RONMODBASE_READ_CITY_BUILDINGS_INVALID_CHAIN;
        const auto* object = object_entry(list, slot);
        if (!object_identity(object, owner, slot) || field<std::uintptr_t>(object, 0) != base + 0x742174 ||
            !pointer_entry(field<const void*>(object, 0x18)) ||
            (slot != center_slot && field<std::int16_t>(object, 0x72) != city_slot))
            return RONMODBASE_READ_CITY_BUILDINGS_INVALID_CHAIN;
        seen.set(slot);
        ++required;
        slot = field<std::int16_t>(object, 0x74);
    }

    const auto needs_hits = buildings && capacity >= required;
    const auto hits = needs_hits ? trusted_building_hits(base) : nullptr;
    if (needs_hits && !hits) return RONMODBASE_READ_CITY_BUILDINGS_UNAVAILABLE;

    const auto* center = object_entry(list, center_slot);
    *city = {field<std::uint16_t>(record, 4), field<std::int8_t>(record, 0x5f),
        {owner, center_slot, field<std::uint16_t>(center, 0x30)}};
    *count = required;
    if (!buildings) return RONMODBASE_READ_CITY_BUILDINGS_OK;
    if (capacity < required) return RONMODBASE_READ_CITY_BUILDINGS_BUFFER_TOO_SMALL;

    int slot = center_slot;
    for (unsigned index = 0; index < required; ++index) {
        const auto* object = object_entry(list, slot);
        const auto* type = field<const void*>(object, 0x18);
        buildings[index] = sample_building(object, owner, slot, field<int>(type, 4), hits);
        slot = field<std::int16_t>(object, 0x74);
    }
    return RONMODBASE_READ_CITY_BUILDINGS_OK;
}

std::uint32_t SimulationDispatch::read_unit_garrison_building(const RONModBaseGarrisonObjectV1* unit,
    RONModBaseUnitGarrisonBuildingV1* building) noexcept {
    if (!building) return RONMODBASE_READ_GARRISON_INVALID_ARGUMENT;
    *building = {};
    if (!regular_garrison_id(unit)) return RONMODBASE_READ_GARRISON_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!live_world_frame(frame)) return RONMODBASE_READ_GARRISON_UNAVAILABLE;
    const auto objects = *reinterpret_cast<const std::byte* const*>(frame->base + 0x80618c);
    if (!pointer_entry(objects) || field<int>(objects, 0x1f4) != 1)
        return RONMODBASE_READ_GARRISON_UNAVAILABLE;

    const GarrisonView view{frame->base, objects, reinterpret_cast<const std::byte*>(frame->base + 0x80aeb0), nullptr};
    const auto resident = resident_unit(view, *unit);
    auto* data = resident.data;
    if (!data) return RONMODBASE_READ_GARRISON_UNIT_MISSING;
    auto owner = unit->owner;
    auto slot = unit->object_slot;
    while (true) {
        const auto previous_slot = field<std::int16_t>(data, 0x82);
        if (previous_slot < 0)
            return owner == unit->owner && slot == unit->object_slot
                ? RONMODBASE_READ_GARRISON_CONTAINER_MISSING : RONMODBASE_READ_GARRISON_NOT_BUILDING;
        const auto previous_owner = field<std::int8_t>(data, 0xb4);
        // A reciprocal chain has one successor per node. A cycle can only close at the queried unit.
        if (previous_owner < 0 || previous_owner >= object_owners ||
            (previous_owner == unit->owner && previous_slot == unit->object_slot))
            return RONMODBASE_READ_GARRISON_INVALID_CHAIN;
        const auto* previous = garrison_object_record(view, previous_owner, previous_slot);
        if (!object_identity(previous, previous_owner, previous_slot) ||
            field<std::int16_t>(previous, 0x28) != slot || field<std::int8_t>(previous, 0x3e) != owner)
            return RONMODBASE_READ_GARRISON_INVALID_CHAIN;
        const auto uid = field<std::uint16_t>(previous, 0x30);
        if (is_mapped_building(*frame, previous)) {
            const auto* type = field<const void*>(previous, 0x18);
            if (!active_object(previous, previous_owner, previous_slot) || !pointer_entry(type) || field<int>(type, 4) < 0)
                return RONMODBASE_READ_GARRISON_CONTAINER_MISSING;
            *building = {{previous_owner, previous_slot, uid}, field<int>(type, 4),
                object_coordinate(previous, 0x10), object_coordinate(previous, 0x14)};
            return RONMODBASE_READ_GARRISON_OK;
        }
        if (previous_slot >= field<int>(objects, 0x15c + previous_owner * sizeof(int)))
            return RONMODBASE_READ_GARRISON_INVALID_CHAIN;
        data = garrison_unit_record(view, previous_owner, previous_slot);
        if (!object_identity(data, previous_owner, previous_slot) || field<std::uint16_t>(data, 0x30) != uid)
            return RONMODBASE_READ_GARRISON_INVALID_CHAIN;
        owner = previous_owner;
        slot = previous_slot;
    }
}

std::uint32_t SimulationDispatch::read_aircraft_fuel(const RONModBaseGarrisonObjectV1* aircraft,
    RONModBaseAircraftFuelV1* fuel) noexcept {
    return read_aircraft_sample(aircraft, fuel, nullptr);
}

std::uint32_t SimulationDispatch::read_aircraft_flight(const RONModBaseGarrisonObjectV1* aircraft,
    RONModBaseAircraftFlightV1* flight) noexcept {
    if (!flight) return RONMODBASE_READ_AIRCRAFT_FUEL_INVALID_ARGUMENT;
    *flight = {};
    return read_aircraft_sample(aircraft, &flight->fuel, &flight->speed);
}

std::uint32_t SimulationDispatch::start_based_aircraft_patrol(const RONModBaseGarrisonObjectV1* aircraft,
    const RONModBaseGarrisonObjectV1* source, std::int32_t x, std::int32_t y) noexcept {
    return start_based_aircraft_patrol_v2(aircraft, source, x, y, RONMODBASE_AIRCRAFT_PATROL_ANCHOR_SOURCE);
}

namespace {
std::uint32_t start_based_patrol(const RONModBaseGarrisonObjectV1* aircraft, const RONModBaseGarrisonObjectV1* source,
    std::int32_t x, std::int32_t y, std::uint32_t anchor, bool require_idle) noexcept {
    if ((anchor != RONMODBASE_AIRCRAFT_PATROL_ANCHOR_SOURCE && anchor != RONMODBASE_AIRCRAFT_PATROL_ANCHOR_WORLD_POINT) ||
        !regular_garrison_id(aircraft) || !regular_garrison_id(source) || aircraft->owner != source->owner || x < 0 || y < 0)
        return RONMODBASE_AIRCRAFT_PATROL_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!live_world_frame(frame)) return RONMODBASE_AIRCRAFT_PATROL_UNAVAILABLE;
    if (!on_world_map(*frame, x, y)) return RONMODBASE_AIRCRAFT_PATROL_INVALID_ARGUMENT;

    GarrisonUnit unit{};
    const auto anchored = anchor == RONMODBASE_AIRCRAFT_PATROL_ANCHOR_SOURCE;
    const auto status = find_parked_aircraft(*frame, *aircraft, *source, unit, anchored && !require_idle);
    if (status != RONMODBASE_AIRCRAFT_PATROL_ORDERED) return status;
    if (require_idle && (field<int>(unit.data, 0xd8) || field<const void*>(unit.data, 0xdc)))
        return RONMODBASE_AIRCRAFT_PATROL_BUSY;

    const auto issuer = aircraft_orders::trusted_patrol(frame->base);
    if (!issuer) return RONMODBASE_AIRCRAFT_PATROL_UNAVAILABLE;
    // The fixed-wing branch takes one point and replaces the order list. It ignores the queue argument.
    issuer(const_cast<void*>(unit.data), x, y, anchored ? source->object_slot : -1, source->owner, 1, 0);
    return RONMODBASE_AIRCRAFT_PATROL_ORDERED;
}

}

std::uint32_t SimulationDispatch::start_based_aircraft_patrol_v2(const RONModBaseGarrisonObjectV1* aircraft,
    const RONModBaseGarrisonObjectV1* source, std::int32_t x, std::int32_t y, std::uint32_t anchor) noexcept {
    return start_based_patrol(aircraft, source, x, y, anchor, false);
}

std::uint32_t SimulationDispatch::start_idle_based_aircraft_patrol(const RONModBaseGarrisonObjectV1* aircraft,
    const RONModBaseGarrisonObjectV1* source, std::int32_t x, std::int32_t y, std::uint32_t anchor) noexcept {
    return start_based_patrol(aircraft, source, x, y, anchor, true);
}

std::uint32_t SimulationDispatch::return_idle_aircraft(const RONModBaseGarrisonObjectV1* aircraft,
    const RONModBaseGarrisonObjectV1* home) noexcept {
    const RONModBaseAirborneAircraftOrderV1 order{sizeof(order), RONMODBASE_AIRBORNE_AIRCRAFT_RETURN, 0, 0, nullptr, home};
    return replace_airborne_aircraft_order(aircraft, &order, true);
}

std::uint32_t SimulationDispatch::replace_airborne_aircraft_order(const RONModBaseGarrisonObjectV1* aircraft,
    const RONModBaseAirborneAircraftOrderV1* order, bool require_idle) noexcept {
    if (!valid_aircraft_order(aircraft, order)) return RONMODBASE_AIRBORNE_AIRCRAFT_INVALID_ARGUMENT;
    const bool patrol = order->kind == RONMODBASE_AIRBORNE_AIRCRAFT_PATROL;
    const bool attack = order->kind == RONMODBASE_AIRBORNE_AIRCRAFT_ATTACK;

    const auto* frame = active_frame;
    if (!live_world_frame(frame)) return RONMODBASE_AIRBORNE_AIRCRAFT_UNAVAILABLE;
    if (patrol && !on_world_map(*frame, order->coord_x, order->coord_y))
        return RONMODBASE_AIRBORNE_AIRCRAFT_INVALID_ARGUMENT;
    const auto objects = *reinterpret_cast<const std::byte* const*>(frame->base + 0x80618c);
    if (!pointer_entry(objects) || field<int>(objects, 0x1f4) != 1)
        return RONMODBASE_AIRBORNE_AIRCRAFT_UNAVAILABLE;
    const GarrisonView view{frame->base, objects, reinterpret_cast<const std::byte*>(frame->base + 0x80aeb0), nullptr};
    const auto unit = resident_unit(view, *aircraft);
    if (!unit.data) return RONMODBASE_AIRBORNE_AIRCRAFT_MISSING;
    if (!active_object(unit.object, aircraft->owner, aircraft->object_slot) || field<std::int16_t>(unit.data, 0x82) >= 0)
        return RONMODBASE_AIRBORNE_AIRCRAFT_NOT_AIRBORNE;
    if (!individually_orderable_aircraft(unit.data)) return RONMODBASE_AIRBORNE_AIRCRAFT_UNSUPPORTED_TYPE;
    if (require_idle && (field<int>(unit.data, 0xd8) || field<const void*>(unit.data, 0xdc)))
        return RONMODBASE_AIRBORNE_AIRCRAFT_BUSY;

    auto* const selected = const_cast<void*>(unit.data);
    if (patrol) {
        const auto issuer = aircraft_orders::trusted_patrol(frame->base);
        if (!issuer) return RONMODBASE_AIRBORNE_AIRCRAFT_UNAVAILABLE;
        issuer(selected, order->coord_x, order->coord_y, -1, aircraft->owner, 1, 0);
        return RONMODBASE_AIRBORNE_AIRCRAFT_ORDERED;
    }

    if (attack && !is_mapped_target(*frame, objects, *order->target))
        return RONMODBASE_AIRBORNE_AIRCRAFT_TARGET_MISSING;
    if (order->home) {
        const auto& id = *order->home;
        const auto* home = garrison_object_record(view, id.owner, id.object_slot);
        if (!active_object(home, id.owner, id.object_slot) || field<std::uint16_t>(home, 0x30) != id.object_uid ||
            !is_mapped_building(*frame, home) || !pointer_entry(field<const void*>(home, 0x18)))
            return RONMODBASE_AIRBORNE_AIRCRAFT_HOME_MISSING;
    }

    const auto issuer = aircraft_orders::trusted_strafe(frame->base);
    if (!issuer) return RONMODBASE_AIRBORNE_AIRCRAFT_UNAVAILABLE;
    // A targetless strafe requests landing. Attack uses the native repeat flag.
    issuer(selected, attack ? order->target->object_slot : -1, attack ? order->target->owner : -1,
        order->home ? order->home->object_slot : -1, order->home ? order->home->owner : -1, attack, 2, attack);
    return RONMODBASE_AIRBORNE_AIRCRAFT_ORDERED;
}

namespace {
struct GatherPointData {
    int x;
    int y;
    bool attack;
};

void recover_gather_aircraft(const FrameView& frame, const GarrisonView& view, const RONModBaseGarrisonObjectV1& home,
    std::span<const GatherPointData> route, std::span<const RONModBaseGarrisonObjectV1> reserved) noexcept;

std::uint32_t clear_gather_route(const RONModBaseGarrisonObjectV1* building, bool recover,
    std::span<const RONModBaseGarrisonObjectV1> reserved) noexcept {
    if (!regular_garrison_id(building)) return RONMODBASE_BUILDING_GATHER_ROUTE_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    GarrisonView view{};
    if (!live_world_frame(frame)) return RONMODBASE_BUILDING_GATHER_ROUTE_UNAVAILABLE;
    const auto status = garrison_view(building->owner, building->object_slot, building->object_uid, view);
    if (status == RONMODBASE_READ_GARRISON_UNAVAILABLE) return RONMODBASE_BUILDING_GATHER_ROUTE_UNAVAILABLE;
    if (status != RONMODBASE_READ_GARRISON_OK || !is_mapped_building(*frame, view.container))
        return RONMODBASE_BUILDING_GATHER_ROUTE_MISSING;
    auto* list = static_cast<std::byte*>(const_cast<void*>(view.container)) + 0xbc;
    const auto count = field<int>(list, 0xc);
    const auto* head = field<const void*>(list, 0x10);
    if (!count && !head) return RONMODBASE_BUILDING_GATHER_ROUTE_EMPTY;
    if (count < 1 || !pointer_entry(head)) return RONMODBASE_BUILDING_GATHER_ROUTE_UNAVAILABLE;

    const auto image = frame->base;
    constexpr std::uintptr_t remove_rva = 0x70ce0, free_import = 0x6c5500;
    constexpr std::uint8_t remove_entry[]{0x56,0x8b,0xf1,0x57,0x8b,0x7e,0x10,0x85,0xff};
    constexpr std::uint8_t clear_calls[]{0xe8,0x25,0xdb,0xe4,0xff};
    constexpr std::uint8_t free_instruction[]{0xff,0x15};
    using RemovePoint = void(__thiscall*)(void*);
    using FreePoint = void(__cdecl*)(void*);
    if (!production_entry(image, remove_rva, remove_entry) ||
        !production_entry(image, 0x2231b6, clear_calls) ||
        !production_entry(image, 0x2231c0, free_instruction) ||
        *reinterpret_cast<const std::uintptr_t*>(image + 0x2231c2) != image + free_import)
        return RONMODBASE_BUILDING_GATHER_ROUTE_UNAVAILABLE;
    const auto release = *reinterpret_cast<const FreePoint*>(image + free_import);
    if (!pointer_entry(reinterpret_cast<const void*>(release))) return RONMODBASE_BUILDING_GATHER_ROUTE_UNAVAILABLE;

    // Check the whole ring before changing the first point. Duplicate payloads would be freed twice.
    std::vector<GatherPointData> route;
    try {
        std::unordered_set<const void*> points;
        auto* node = head;
        auto* previous = field<const void*>(head, 4);
        for (int i = 0; i < count; ++i) {
            const auto* point = field<const void*>(node, 8);
            const auto* next = field<const void*>(node, 0);
            if (field<const void*>(node, 4) != previous || !pointer_entry(next) ||
                (next == head) != (i == count - 1) || !pointer_entry(point) ||
                field<std::uintptr_t>(point, 0) != image + 0x742168 || !points.insert(point).second)
                return RONMODBASE_BUILDING_GATHER_ROUTE_UNAVAILABLE;
            if (recover)
                route.push_back({field<int>(point, 4), field<int>(point, 8), field<std::uint8_t>(point, 0xc) == 3});
            previous = node;
            node = next;
        }
        if (field<const void*>(head, 4) != previous) return RONMODBASE_BUILDING_GATHER_ROUTE_UNAVAILABLE;
    } catch (const std::bad_alloc&) {
        return RONMODBASE_BUILDING_GATHER_ROUTE_UNAVAILABLE;
    }

    if (recover && (field<std::uint8_t>(view.container, 0x60) & 8))
        recover_gather_aircraft(*frame, view, *building, route, reserved);

    auto remove = reinterpret_cast<RemovePoint>(image + remove_rva);
    for (int i = 0; i < count; ++i) {
        auto* node = field<std::byte*>(list, 0x10);
        auto* point = field<void*>(node, 8);
        *reinterpret_cast<void**>(list) = point;
        *reinterpret_cast<std::uint8_t*>(list + 4) = field<std::uint8_t>(node, 0xc);
        *reinterpret_cast<void**>(list + 8) = node;
        remove(list);
        release(point);
    }
    *reinterpret_cast<void**>(list) = nullptr;
    *reinterpret_cast<std::uint8_t*>(list + 4) = 0;
    return RONMODBASE_BUILDING_GATHER_ROUTE_CLEARED;
}
}

std::uint32_t SimulationDispatch::clear_building_gather_route(const RONModBaseGarrisonObjectV1* building) noexcept {
    return clear_gather_route(building, false, {});
}

std::uint32_t SimulationDispatch::recover_building_gather_route(const RONModBaseGarrisonObjectV1* building,
    const RONModBaseGarrisonObjectV1* reserved, std::uint32_t reserved_count) noexcept {
    if ((!reserved && reserved_count) || reserved_count > object_owners * object_slots)
        return RONMODBASE_BUILDING_GATHER_ROUTE_INVALID_ARGUMENT;
    return clear_gather_route(building, true, {reserved, reserved_count});
}

namespace {
enum class FlightOrderMatch { different, exact, unavailable };

FlightOrderMatch read_flight_order_payload(std::uintptr_t base, const void* native_order, bool patrol,
    bool expected_flag, const void*& data) noexcept {
    const auto* vtable = field<const void*>(native_order, 0);
    if (reinterpret_cast<std::uintptr_t>(vtable) != base + (patrol ? 0x748c50 : 0x747b08))
        return FlightOrderMatch::different;

    constexpr std::uint8_t patrol_thunk[]{0x2b,0x49,0xfc,0xe9,0x0c,0x00,0x00,0x00};
    constexpr std::uint8_t strafe_thunk[]{0x2b,0x49,0xfc,0xe9,0xf4,0xff,0xff,0xff};
    constexpr std::uint8_t patrol_payload[]{0x8d,0x41,0xa0,0xc3};
    constexpr std::uint8_t strafe_payload[]{0x8d,0x41,0xb4,0xc3};
    const auto getter = base + (patrol ? 0x843bc : 0x7ff54);
    const auto payload = base + (patrol ? 0x843d0 : 0x7ff50);
    if (field<std::uintptr_t>(vtable, patrol ? 0x8c : 0x88) != getter ||
        std::memcmp(reinterpret_cast<const void*>(getter), patrol ? patrol_thunk : strafe_thunk, sizeof patrol_thunk) ||
        std::memcmp(reinterpret_cast<const void*>(payload), patrol ? patrol_payload : strafe_payload, sizeof patrol_payload))
        return FlightOrderMatch::unavailable;
    const auto active_flag = (field<std::uint8_t>(native_order, 4) & 4) != 0;
    if (active_flag != expected_flag) return FlightOrderMatch::different;

    using GetOrder = const void* (__thiscall *)(const void*);
    data = reinterpret_cast<GetOrder>(getter)(native_order);
    return pointer_entry(data) ? FlightOrderMatch::exact : FlightOrderMatch::unavailable;
}

FlightOrderMatch match_flight_order(std::uintptr_t base, const void* native_order, int owner,
    const RONModBaseAirborneAircraftOrderV1& expected) noexcept {
    const bool patrol = expected.kind == RONMODBASE_AIRBORNE_AIRCRAFT_PATROL;
    const bool attack = expected.kind == RONMODBASE_AIRBORNE_AIRCRAFT_ATTACK;
    const void* data{};
    const auto result = read_flight_order_payload(base, native_order, patrol, patrol || attack, data);
    if (result != FlightOrderMatch::exact) return result;
    if (patrol) {
        if (field<int>(data, 0x44) != -1 || field<int>(data, 0x48) != owner ||
            field<int>(data, 0x08) != 1 || field<int>(data, 0x24) != 1)
            return FlightOrderMatch::different;
        const auto* x = field<const int*>(data, 0x14);
        const auto* y = field<const int*>(data, 0x30);
        if (!pointer_entry(x) || !pointer_entry(y)) return FlightOrderMatch::unavailable;
        return (*x == expected.coord_x && *y == expected.coord_y) ? FlightOrderMatch::exact : FlightOrderMatch::different;
    }

    const int home_slot = expected.home ? expected.home->object_slot : -1;
    const int home_owner = expected.home ? expected.home->owner : -1;
    if (field<int>(data, 0x28) != home_slot || field<int>(data, 0x2c) != home_owner ||
        field<std::uint8_t>(data, 0x1c) != static_cast<unsigned>(attack))
        return FlightOrderMatch::different;
    if (attack)
        return field<int>(data, 0x08) == expected.target->object_slot && field<int>(data, 0x0c) == expected.target->owner &&
            field<std::uint16_t>(data, 0x10) == expected.target->object_uid ? FlightOrderMatch::exact : FlightOrderMatch::different;
    return field<int>(data, 0x08) == -1 && field<int>(data, 0x0c) == -1 && field<std::uint16_t>(data, 0x10) == 0xffff
        ? FlightOrderMatch::exact : FlightOrderMatch::different;
}

bool cancel_flight_order(std::uintptr_t base, const void* unit, const void* node, const void* tail) noexcept {
    constexpr std::uint8_t kill_entry[]{0x53,0x8b,0xdc,0x83,0xec,0x08,0x83,0xe4,0xf8,0x83,0xc4,0x04};
    const auto kill = base + 0x1e2cb0;
    if (node == tail) {
        if (std::memcmp(reinterpret_cast<const void*>(kill), kill_entry, sizeof kill_entry)) return false;
        using KillCurrentOrder = void (__thiscall *)(const void*, int);
        reinterpret_cast<KillCurrentOrder>(kill)(unit, 0);
        return true;
    }

    constexpr std::uint8_t unlink_entry[]{0x56,0x8b,0xf1,0x57,0x8b,0x7e,0x10,0x85,0xff};
    constexpr std::uint8_t recycle_entry[]{0x55,0x8b,0xec,0x64,0xa1,0,0,0,0};
    const auto unlink = base + 0x6d620;
    const auto recycle = base + 0x330bb0;
    if (std::memcmp(reinterpret_cast<const void*>(unlink), unlink_entry, sizeof unlink_entry) ||
        std::memcmp(reinterpret_cast<const void*>(recycle), recycle_entry, sizeof recycle_entry))
        return false;

    const auto* const prior_order = field<const void*>(unit, 0xcc);
    const auto prior_metric = field<std::uint8_t>(unit, 0xd0);
    const auto* const prior_cursor = field<const void*>(unit, 0xd4);
    const auto* const removed_order = field<const void*>(node, 8);
    set_garrison_field(unit, 0xcc, removed_order);
    set_garrison_field(unit, 0xd0, field<std::uint8_t>(node, 0xc));
    set_garrison_field(unit, 0xd4, node);
    using Unlink = void (__thiscall *)(void*);
    using Recycle = void (__thiscall *)(void*, const void*);
    reinterpret_cast<Unlink>(unlink)(static_cast<std::byte*>(const_cast<void*>(unit)) + 0xcc);
    reinterpret_cast<Recycle>(recycle)(reinterpret_cast<void*>(base + 0xab4390), removed_order);
    if (prior_cursor != node) {
        set_garrison_field(unit, 0xcc, prior_order);
        set_garrison_field(unit, 0xd0, prior_metric);
        set_garrison_field(unit, 0xd4, prior_cursor);
    }
    return true;
}

bool matches_gather_order(const FrameView& frame, const GarrisonView& view, const RONModBaseGarrisonObjectV1& home,
    const void* order, std::span<const GatherPointData> route, const RONModBaseGarrisonObjectV1* target) noexcept {
    const bool patrol = !target;
    const void* data{};
    if (read_flight_order_payload(frame.base, order, patrol, patrol, data) != FlightOrderMatch::exact) return false;
    if (target) {
        return field<int>(data, 0x28) == home.object_slot && field<int>(data, 0x2c) == home.owner &&
            field<std::uint8_t>(data, 0x1c) == 1 && field<int>(data, 0x3c) == 0 &&
            field<int>(data, 8) == target->object_slot && field<int>(data, 0xc) == target->owner &&
            field<std::uint16_t>(data, 0x10) == target->object_uid;
    }

    if (field<int>(data, 0x44) != home.object_slot || field<int>(data, 0x48) != home.owner ||
        field<int>(data, 0x08) != static_cast<int>(route.size()) ||
        field<int>(data, 0x24) != static_cast<int>(route.size())) return false;
    const auto* xs = field<const int*>(data, 0x14);
    const auto* ys = field<const int*>(data, 0x30);
    if (!pointer_entry(xs) || !pointer_entry(ys)) return false;
    // The native issuer offsets only the first entry. The building appends all other points verbatim.
    if (static_cast<std::int64_t>(xs[0]) + object_coordinate(view.container, 0x10) != route.front().x ||
        static_cast<std::int64_t>(ys[0]) + object_coordinate(view.container, 0x14) != route.front().y) return false;
    for (std::size_t index = 1; index < route.size(); ++index) {
        if (xs[index] != route[index].x || ys[index] != route[index].y) return false;
    }
    return true;
}

void recover_gather_aircraft(const FrameView& frame, const GarrisonView& view, const RONModBaseGarrisonObjectV1& home,
    std::span<const GatherPointData> route, std::span<const RONModBaseGarrisonObjectV1> reserved) noexcept {
    const bool attack = route.back().attack;
    if (std::ranges::any_of(route, [&](const auto& point) { return point.attack != attack; })) return;
    RONModBaseGarrisonObjectV1 target{};
    if (attack) {
        const auto& last = route.back();
        if (last.x < 0 || last.x >= object_slots || last.y < 0 || last.y >= object_owners) return;
        const auto* object = garrison_object_record(view, last.y, last.x);
        if (!active_object(object, last.y, last.x)) return;
        target = {last.y, last.x, field<std::uint16_t>(object, 0x30)};
        if (!is_mapped_target(frame, view.objects, target)) return;
    }

    constexpr std::uintptr_t remove_rva = 0x62e70;
    constexpr std::uint8_t remove_entry[]{0x55,0x8b,0xec,0x56,0x8b,0xf1,0x33,0xd2,0x8b,0x46,0x04};
    using RemoveLaunch = int(__thiscall*)(void*, int);
    const auto remove = production_entry(frame.base, remove_rva, remove_entry)
        ? reinterpret_cast<RemoveLaunch>(frame.base + remove_rva) : nullptr;
    const RONModBaseAirborneAircraftOrderV1 return_home{sizeof(return_home), RONMODBASE_AIRBORNE_AIRCRAFT_RETURN,
        0, 0, nullptr, &home};
    visit_resident_units(view, home.owner, 2, [&](const auto& row, const void*) noexcept {
        const RONModBaseGarrisonObjectV1 aircraft{row.owner, row.object_slot, row.object_uid};
        if (std::ranges::any_of(reserved, [&](const auto& held) {
                return held.owner == aircraft.owner && held.object_slot == aircraft.object_slot &&
                    held.object_uid == aircraft.object_uid;
            })) return;
        const auto unit = resident_unit(view, aircraft);
        if (!unit.data || !(field<std::uint8_t>(unit.data, 8) & 1) ||
            !individually_orderable_aircraft(unit.data) || field<int>(unit.data, 0xd8) != 1) return;
        const auto* node = field<const void*>(unit.data, 0xdc);
        if (!pointer_entry(node) || field<const void*>(node, 0) != node || field<const void*>(node, 4) != node) return;
        const auto* order = field<const void*>(node, 8);
        if (!pointer_entry(order) || !matches_gather_order(frame, view, home, order, route, attack ? &target : nullptr))
            return;

        if (field<std::int16_t>(unit.data, 0x82) < 0) {
            SimulationDispatch::replace_airborne_aircraft_order(&aircraft, &return_home);
            return;
        }
        RONModBaseUnitGarrisonBuildingV1 parked{};
        if (SimulationDispatch::read_unit_garrison_building(&aircraft, &parked) != RONMODBASE_READ_GARRISON_OK ||
            parked.identity.owner != home.owner || parked.identity.object_slot != home.object_slot ||
            parked.identity.object_uid != home.object_uid) return;
        auto* launch = field<void*>(view.container, 0x44);
        if (launch) {
            if (!pointer_entry(launch) || !remove) return;
            const auto length = field<int>(launch, 4);
            if (length < 0 || length > field<int>(launch, 8) || length > object_slots ||
                (length && !pointer_entry(field<const void*>(launch, 0x10)))) return;
        }
        if (cancel_flight_order(frame.base, unit.data, node, node) && launch) remove(launch, aircraft.object_slot);
    });
}
}

std::uint32_t SimulationDispatch::cancel_parked_aircraft_order(const RONModBaseGarrisonObjectV1* aircraft,
    const RONModBaseAirborneAircraftOrderV1* expected) noexcept {
    if (!valid_aircraft_order(aircraft, expected)) return RONMODBASE_PARKED_AIRCRAFT_ORDER_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!live_world_frame(frame)) return RONMODBASE_PARKED_AIRCRAFT_ORDER_UNAVAILABLE;
    const auto objects = *reinterpret_cast<const std::byte* const*>(frame->base + 0x80618c);
    if (!pointer_entry(objects) || field<int>(objects, 0x1f4) != 1)
        return RONMODBASE_PARKED_AIRCRAFT_ORDER_UNAVAILABLE;
    const GarrisonView view{frame->base, objects, reinterpret_cast<const std::byte*>(frame->base + 0x80aeb0), nullptr};
    const auto unit = resident_unit(view, *aircraft);
    if (!unit.data) return RONMODBASE_PARKED_AIRCRAFT_ORDER_AIRCRAFT_MISSING;
    if (field<std::int16_t>(unit.data, 0x82) < 0) return RONMODBASE_PARKED_AIRCRAFT_ORDER_NOT_PARKED;
    if (!individually_orderable_aircraft(unit.data)) return RONMODBASE_PARKED_AIRCRAFT_ORDER_NOT_MATCHED;

    const auto count = field<int>(unit.data, 0xd8);
    const auto* head = field<const void*>(unit.data, 0xdc);
    if (count == 0 && !head) return RONMODBASE_PARKED_AIRCRAFT_ORDER_NOT_MATCHED;
    if (count <= 0 || !pointer_entry(head)) return RONMODBASE_PARKED_AIRCRAFT_ORDER_UNAVAILABLE;
    const auto* tail = field<const void*>(head, 4);
    const void* match{};
    auto* node = tail;
    for (int index = 0; index < count; ++index) {
        if (!pointer_entry(node)) return RONMODBASE_PARKED_AIRCRAFT_ORDER_UNAVAILABLE;
        const auto* prev = field<const void*>(node, 4);
        const auto* order = field<const void*>(node, 8);
        if (!pointer_entry(prev) || field<const void*>(prev, 0) != node || !pointer_entry(order))
            return RONMODBASE_PARKED_AIRCRAFT_ORDER_UNAVAILABLE;
        const auto result = match_flight_order(frame->base, order, aircraft->owner, *expected);
        if (result == FlightOrderMatch::unavailable) return RONMODBASE_PARKED_AIRCRAFT_ORDER_UNAVAILABLE;
        if (result == FlightOrderMatch::exact) {
            if (match) return RONMODBASE_PARKED_AIRCRAFT_ORDER_AMBIGUOUS;
            match = node;
        }
        node = prev;
        if (node == tail && index + 1 != count) return RONMODBASE_PARKED_AIRCRAFT_ORDER_UNAVAILABLE;
    }
    if (node != tail) return RONMODBASE_PARKED_AIRCRAFT_ORDER_UNAVAILABLE;
    if (!match) return RONMODBASE_PARKED_AIRCRAFT_ORDER_NOT_MATCHED;
    return cancel_flight_order(frame->base, unit.data, match, tail)
        ? RONMODBASE_PARKED_AIRCRAFT_ORDER_REMOVED : RONMODBASE_PARKED_AIRCRAFT_ORDER_UNAVAILABLE;
}

std::uint32_t SimulationDispatch::start_based_aircraft_attack(const RONModBaseGarrisonObjectV1* aircraft,
    const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* target) noexcept {
    if (!regular_garrison_id(aircraft) || !regular_garrison_id(source) || !regular_garrison_id(target) ||
        aircraft->owner != source->owner || target->owner == source->owner)
        return RONMODBASE_AIRCRAFT_PATROL_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!live_world_frame(frame)) return RONMODBASE_AIRCRAFT_PATROL_UNAVAILABLE;
    GarrisonUnit unit{};
    const auto status = find_parked_aircraft(*frame, *aircraft, *source, unit, false);
    if (status != RONMODBASE_AIRCRAFT_PATROL_ORDERED) return status;
    const auto objects = *reinterpret_cast<const std::byte* const*>(frame->base + 0x80618c);
    if (!is_mapped_target(*frame, objects, *target)) return RONMODBASE_AIRCRAFT_PATROL_TARGET_MISSING;
    const auto issuer = aircraft_orders::trusted_strafe(frame->base);
    if (!issuer) return RONMODBASE_AIRCRAFT_PATROL_UNAVAILABLE;
    issuer(const_cast<void*>(unit.data), target->object_slot, target->owner, source->object_slot, source->owner, 1, 2, 1);
    return RONMODBASE_AIRCRAFT_PATROL_ORDERED;
}

namespace {
std::uint32_t start_based_transfer(const RONModBaseGarrisonObjectV1* aircraft, const RONModBaseGarrisonObjectV1* source,
    const RONModBaseGarrisonObjectV1* destination, bool require_idle) noexcept {
    if (!regular_garrison_id(aircraft) || !regular_garrison_id(source) || !regular_garrison_id(destination) ||
        aircraft->owner != source->owner || source->owner != destination->owner ||
        source->object_slot == destination->object_slot)
        return RONMODBASE_AIRCRAFT_TRANSFER_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!live_world_frame(frame)) return RONMODBASE_AIRCRAFT_TRANSFER_UNAVAILABLE;

    GarrisonUnit unit{};
    const auto status = find_parked_aircraft(*frame, *aircraft, *source, unit, !require_idle);
    if (status != RONMODBASE_AIRCRAFT_PATROL_ORDERED) return status;
    if (require_idle && (field<int>(unit.data, 0xd8) || field<const void*>(unit.data, 0xdc)))
        return RONMODBASE_AIRCRAFT_TRANSFER_BUSY;

    GarrisonView target{};
    const auto target_status = garrison_view(destination->owner, destination->object_slot, destination->object_uid, target);
    if (target_status == RONMODBASE_READ_GARRISON_CONTAINER_MISSING) return RONMODBASE_AIRCRAFT_TRANSFER_DESTINATION_MISSING;
    if (target_status != RONMODBASE_READ_GARRISON_OK) return RONMODBASE_AIRCRAFT_TRANSFER_UNAVAILABLE;
    if (!is_mapped_building(*frame, target.container)) return RONMODBASE_AIRCRAFT_TRANSFER_DESTINATION_MISSING;

    // The eligibility routine uses the static Objects/Units tables and the object record's type.
    if (reinterpret_cast<std::uintptr_t>(target.objects) != target.image + 0x80ab70 ||
        field<const void*>(unit.object, 0x18) != field<const void*>(unit.data, 0x18) ||
        !pointer_entry(field<const void*>(target.container, 0x18)))
        return RONMODBASE_AIRCRAFT_TRANSFER_UNAVAILABLE;

    constexpr std::uint8_t carry_entry[]{0x55,0x8b,0xec,0x8b,0x55,0x08,0x57,0x8b,0xf9};
    const auto can_carry = target.image + 0x2483c0;
    const auto strafe = aircraft_orders::trusted_strafe(target.image);
    if (std::memcmp(reinterpret_cast<const void*>(can_carry), carry_entry, sizeof carry_entry) || !strafe)
        return RONMODBASE_AIRCRAFT_TRANSFER_UNAVAILABLE;

    using NativeCanCarry = int (__thiscall *)(const void*, int, int);
    if (!reinterpret_cast<NativeCanCarry>(can_carry)(target.container, aircraft->object_slot, aircraft->owner))
        return RONMODBASE_AIRCRAFT_TRANSFER_DESTINATION_REFUSED;

    // MOVE_TO's fresh order has no attack target and uses the destination as its home base.
    strafe(const_cast<void*>(unit.data), -1, -1, destination->object_slot, destination->owner, 1, 2, 1);
    return RONMODBASE_AIRCRAFT_TRANSFER_ORDERED;
}
}

std::uint32_t SimulationDispatch::start_based_aircraft_transfer(const RONModBaseGarrisonObjectV1* aircraft,
    const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* destination) noexcept {
    return start_based_transfer(aircraft, source, destination, false);
}

std::uint32_t SimulationDispatch::start_idle_based_aircraft_transfer(const RONModBaseGarrisonObjectV1* aircraft,
    const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* destination) noexcept {
    return start_based_transfer(aircraft, source, destination, true);
}

namespace {
RONModBaseMoveGroundGarrisonResult find_ground_garrison_squad(const GarrisonView& from,
    const RONModBaseGarrisonObjectV1& captain, const RONModBaseGarrisonObjectV1& source,
    std::vector<GarrisonUnit>& squad) noexcept {
    auto slot = captain.object_slot;
    const auto owner = static_cast<std::int8_t>(captain.owner);
    int previous_slot = -1;
    const auto high_water = field<int>(from.objects, 0x15c + owner * sizeof(int));
    try {
        while (slot >= 0) {
            if (slot >= high_water || slot >= object_slots) return RONMODBASE_MOVE_GARRISON_SQUAD_MISSING;
            const auto* object = garrison_object_record(from, owner, slot);
            const auto* data = garrison_unit_record(from, owner, slot);
            if (!object_identity(object, owner, slot) || !object_identity(data, owner, slot))
                return RONMODBASE_MOVE_GARRISON_SQUAD_MISSING;
            const auto uid = field<std::uint16_t>(object, 0x30);
            if (field<std::uint16_t>(data, 0x30) != uid || (squad.empty() && uid != captain.object_uid) ||
                field<std::int16_t>(data, 0x8e) != previous_slot)
                return RONMODBASE_MOVE_GARRISON_SQUAD_MISSING;
            const auto* type = field<const void*>(data, 0x18);
            if (!pointer_entry(type) || field<int>(type, 0x218) != 0 ||
                field<std::int16_t>(object, 0x2a) >= 0 || field<std::int16_t>(object, 0x2c) >= 0 ||
                blocks_garrison_entry(data))
                return RONMODBASE_MOVE_GARRISON_UNIT_STATE;
            squad.push_back({object, data});
            previous_slot = slot;
            slot = field<std::int16_t>(data, 0x90);
        }
    } catch (const std::bad_alloc&) {
        return RONMODBASE_MOVE_GARRISON_UNAVAILABLE;
    }

    std::size_t found{};
    if (!walk_garrison(from, owner, source.object_slot, [&](const auto& member) {
            if (member.owner == owner && std::ranges::any_of(squad, [&](const GarrisonUnit& unit) {
                    return field<std::int16_t>(unit.object, 0xa) == member.object_slot;
                })) ++found;
        }) || found != squad.size())
        return RONMODBASE_MOVE_GARRISON_SQUAD_MISSING;

    return RONMODBASE_MOVE_GARRISON_MOVED;
}
}

std::uint32_t SimulationDispatch::read_ground_garrison_squad(const RONModBaseGarrisonObjectV1* captain,
    const RONModBaseGarrisonObjectV1* source, RONModBaseGarrisonObjectV1* members,
    std::uint32_t capacity, std::uint32_t* count) noexcept {
    if (!count) return RONMODBASE_READ_GARRISON_INVALID_ARGUMENT;
    *count = 0;
    if (!regular_garrison_id(captain) || !regular_garrison_id(source) || captain->owner != source->owner)
        return RONMODBASE_READ_GARRISON_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!live_world_frame(frame)) return RONMODBASE_READ_GARRISON_UNAVAILABLE;

    GarrisonView from{};
    const auto status = garrison_view(source->owner, source->object_slot, source->object_uid, from);
    if (status != RONMODBASE_READ_GARRISON_OK) return status;
    if (!is_mapped_building(*frame, from.container)) return RONMODBASE_READ_GARRISON_NOT_BUILDING;

    std::vector<GarrisonUnit> squad;
    const auto found = find_ground_garrison_squad(from, *captain, *source, squad);
    if (found == RONMODBASE_MOVE_GARRISON_UNAVAILABLE) return RONMODBASE_READ_GARRISON_UNAVAILABLE;
    if (found != RONMODBASE_MOVE_GARRISON_MOVED) return RONMODBASE_READ_GARRISON_SQUAD_UNAVAILABLE;

    *count = static_cast<std::uint32_t>(squad.size());
    if (!members) return RONMODBASE_READ_GARRISON_OK;
    if (capacity < *count) return RONMODBASE_READ_GARRISON_BUFFER_TOO_SMALL;
    for (const auto& unit : squad) {
        *members++ = {captain->owner, field<std::int16_t>(unit.object, 0xa), field<std::uint16_t>(unit.object, 0x30)};
    }
    return RONMODBASE_READ_GARRISON_OK;
}

std::uint32_t SimulationDispatch::move_ground_garrison_squad(const RONModBaseGarrisonObjectV1* captain,
    const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* destination,
    std::uint32_t* moved_count) noexcept {
    if (!moved_count) return RONMODBASE_MOVE_GARRISON_INVALID_ARGUMENT;
    *moved_count = 0;
    if (!regular_garrison_id(captain) || !regular_garrison_id(source) || !regular_garrison_id(destination) ||
        captain->owner != source->owner || source->owner != destination->owner ||
        source->object_slot == destination->object_slot)
        return RONMODBASE_MOVE_GARRISON_INVALID_ARGUMENT;
    const auto* frame = active_frame;
    if (!live_world_frame(frame)) return RONMODBASE_MOVE_GARRISON_UNAVAILABLE;

    GarrisonView from{}, to{};
    if (garrison_view(source->owner, source->object_slot, source->object_uid, from) != RONMODBASE_READ_GARRISON_OK ||
        garrison_view(destination->owner, destination->object_slot, destination->object_uid, to) != RONMODBASE_READ_GARRISON_OK ||
        !is_mapped_building(*frame, from.container) || !is_mapped_building(*frame, to.container))
        return RONMODBASE_MOVE_GARRISON_BUILDING_MISSING;
    const auto building_type = field<const void*>(from.container, 0x18);
    // A same-type building transfer leaves the national inside-building counters unchanged.
    if (!pointer_entry(building_type) || building_type != field<const void*>(to.container, 0x18))
        return RONMODBASE_MOVE_GARRISON_DESTINATION_REFUSED;

    std::vector<GarrisonUnit> squad;
    const auto found = find_ground_garrison_squad(from, *captain, *source, squad);
    if (found != RONMODBASE_MOVE_GARRISON_MOVED) return found;
    const auto owner = static_cast<std::int8_t>(captain->owner);

    std::uint32_t cost{};
    const auto admission = check_garrison_admission(captain, destination, &cost, true);
    if (admission == RONMODBASE_CHECK_GARRISON_NO_ROOM) return RONMODBASE_MOVE_GARRISON_NO_ROOM;
    if (admission != RONMODBASE_CHECK_GARRISON_OK) return RONMODBASE_MOVE_GARRISON_DESTINATION_REFUSED;
    const auto* unit_vtable = field<const void*>(squad.front().data, 0);
    if (!pointer_entry(unit_vtable)) return RONMODBASE_MOVE_GARRISON_UNAVAILABLE;
    const auto is_government_hero = field<NativeObjectPredicate>(unit_vtable, 0xc8);
    if (!is_government_hero) return RONMODBASE_MOVE_GARRISON_UNAVAILABLE;
    // The destination counter always charges a government hero one place.
    if (!cost && is_government_hero(squad.front().data)) {
        RONModBaseBuildingGarrisonRoomV1 room{};
        if (read_building_garrison_room(owner, destination->object_slot, destination->object_uid, &room) !=
            RONMODBASE_READ_GARRISON_OK) return RONMODBASE_MOVE_GARRISON_UNAVAILABLE;
        if (!room.remaining) return RONMODBASE_MOVE_GARRISON_NO_ROOM;
    }

    const void* tail = to.container;
    if (!walk_garrison(to, owner, destination->object_slot, [&](const auto& member) {
            tail = garrison_object_record(to, member.owner, member.object_slot);
        })) return RONMODBASE_MOVE_GARRISON_DESTINATION_REFUSED;

    // Both chains, identities and destination room are validated. Commit during
    // this frame callback without exposing any squad member to the terrain lists.
    for (const auto& unit : squad) {
        const auto before_slot = field<std::int16_t>(unit.data, 0x82);
        const auto before_owner = field<std::int8_t>(unit.data, 0xb4);
        const auto after_slot = field<std::int16_t>(unit.object, 0x28);
        const auto after_owner = field<std::int8_t>(unit.object, 0x3e);
        set_garrison_next(garrison_object_record(from, before_owner, before_slot), after_slot, after_owner);
        if (after_slot >= 0)
            set_garrison_previous(garrison_unit_record(from, after_owner, after_slot), before_slot, before_owner);

        set_garrison_next(tail, field<std::int16_t>(unit.object, 0xa), owner);
        set_garrison_previous(unit.data, field<std::int16_t>(tail, 0xa), field<std::int8_t>(tail, 9));
        set_garrison_next(unit.object, -1, -1);
        tail = unit.object;
    }
    *moved_count = static_cast<std::uint32_t>(squad.size());
    return RONMODBASE_MOVE_GARRISON_MOVED;
}

std::uint32_t SimulationDispatch::read_territory(RONModBaseTerritoryCellV1* cells, std::uint32_t cell_capacity,
    std::uint32_t* cell_count, RONModBaseTerritoryCityV1* cities, std::uint32_t city_capacity,
    std::uint32_t* city_count) noexcept {
    if (!active_frame || !active_frame->cells || !cell_count || !city_count)
        return RONMODBASE_TERRITORY_SNAPSHOT_UNAVAILABLE;
    *cell_count = active_frame->count;
    std::uint32_t count{};
    visit_cities(active_frame->base, [&](const void*, int, int, bool) { ++count; });
    *city_count = count;
    if ((cells && cell_capacity < *cell_count) || (cities && city_capacity < count))
        return RONMODBASE_TERRITORY_SNAPSHOT_BUFFER_TOO_SMALL;
    if (cells) {
        const auto native = active_frame->cells;
        for (std::uint32_t i = 0; i < *cell_count; ++i) {
            const auto cell = native + static_cast<std::size_t>(i) * 0x1c;
            cells[i] = {field<std::int16_t>(cell, 4), field<std::int8_t>(cell, 0xf), field<std::int8_t>(cell, 2)};
        }
    }
    if (cities) {
        std::uint32_t index{};
        visit_cities(active_frame->base, [&](const void* city, int owner, int slot, bool capital) {
            cities[index++] = {owner, slot, field<std::int32_t>(city, 0xc), field<std::int32_t>(city, 0x10), capital};
        });
    }
    return RONMODBASE_TERRITORY_SNAPSHOT_OK;
}
}
