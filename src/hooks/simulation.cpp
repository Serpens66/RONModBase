#include "hooks/simulation.hpp"
#include "game/ee2024/gather_edge_refresh.hpp"
#include "core/platform.hpp"
#include "game/ee2024/local_game_message.hpp"
#include "game/ee2024/selection_call.hpp"
#include "game/ee2024/simulation_work.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstring>
#include <stdexcept>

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

struct FrameView {
    std::uintptr_t base;
    const std::byte* cells;
    std::uint32_t count;
    int width;
    int height;
    int message_player{-1};
    std::size_t message_count{};
    std::array<std::array<char, game_message_capacity>, 8> messages{};
};
thread_local FrameView* active_frame{};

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
            if (!city) continue;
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

bool active_unit(const void* entry, int owner, int slot) noexcept {
    return pointer_entry(entry) && (field<std::uint8_t>(entry, 8) & 1) &&
        field<std::uint8_t>(entry, 9) == owner && field<std::int16_t>(entry, 0xa) == slot;
}

template<class Visit>
void visit_units(const FrameView& view, const std::byte* objects, bool off_map_only, Visit visit) noexcept {
    constexpr std::size_t stride = 0x1c;
    constexpr int slot_limit = 32768;
    constexpr std::uint32_t coord_mask = 0x63637;
    const auto max_x = static_cast<std::int64_t>(view.width) * 768;
    const auto max_y = static_cast<std::int64_t>(view.height) * 768;
    const auto units = reinterpret_cast<const std::byte*>(view.base + 0x80aeb0);
    for (int owner = 0; owner < 8; ++owner) {
        const auto mark = field<int>(objects, 0x15c + owner * sizeof(int));
        if (mark <= 0) continue;
        const auto object_list = unit_list(objects + 4 + owner * stride);
        const auto units_list = unit_list(units + owner * stride);
        const auto limit = std::min({mark, object_list.length, units_list.length, slot_limit});
        for (int slot = 0; slot < limit; ++slot) {
            const auto object = object_list.table[slot];
            if (!active_unit(object, owner, slot)) continue;
            const auto unit = units_list.table[slot];
            const auto uid = field<std::uint16_t>(object, 0x30);
            // Recycled slots may hold free-list links. A separate unit entry must match the object identity.
            if (unit != object && (!active_unit(unit, owner, slot) || field<std::uint16_t>(unit, 0x30) != uid))
                continue;
            const auto x = std::bit_cast<std::int32_t>(field<std::uint32_t>(object, 0x10) ^ coord_mask);
            const auto y = std::bit_cast<std::int32_t>(field<std::uint32_t>(object, 0x14) ^ coord_mask);
            const bool outside = x < 0 || y < 0 || x >= max_x || y >= max_y;
            if (!off_map_only || outside) visit(unit, owner, slot, uid, x, y, outside);
        }
    }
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

void SimulationDispatch::frame(std::uintptr_t base, const void* game) const noexcept {
    if (!game || active_frame || *reinterpret_cast<const void* const*>(base + 0x8061ec) != game) return;
    const simulation_work::Scope observers_excluded;
    const auto world = *reinterpret_cast<const void* const*>(base + 0x806188);
    const auto width = world ? field<int>(world, 0) : 0;
    const auto height = world ? field<int>(world, 4) : 0;
    const auto count = world ? field<int>(world, 8) : 0;
    const auto cells = world ? field<const std::byte*>(world, 0x134) : nullptr;
    const bool ready = cells && width > 0 && height > 0 && count > 0 && static_cast<std::int64_t>(width) * height == count;
    const auto game_frame = field<std::int32_t>(game, 0x550);
    if (gather_edge_interval_ && ready && !simulation_work::editing(static_cast<const std::byte*>(game)))
        gather_edge_refresh::on_frame(base, world, width, height, game_frame, gather_edge_interval_);
    FrameView view{base, ready ? cells : nullptr, ready ? static_cast<std::uint32_t>(count) : 0,
                   ready ? width : 0, ready ? height : 0};
    const RONModBaseSimulationFrameV1 event{sizeof(event), game_frame,
        ready ? width : 0, ready ? height : 0};
    active_frame = &view;
    for (const auto callback : callbacks_) {
        try { callback(&event); }
        catch (...) { runtime_event("simulation_frame: plugin callback failed"); }
    }
    active_frame = nullptr;
    if (view.message_count && local_player(base) == view.message_player &&
        *reinterpret_cast<const void* const*>(base + 0x8061ec) == game) {
        for (std::size_t i = 0; i < view.message_count; ++i)
            show_local_game_message(base, view.messages[i].data());
    }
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
