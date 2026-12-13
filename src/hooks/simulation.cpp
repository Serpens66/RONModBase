#include "hooks/simulation.hpp"
#include "core/platform.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <stdexcept>

namespace rf {
namespace {
std::atomic<SimulationDispatch*> dispatcher{};

template<class T>
T field(const void* ptr, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(ptr) + offset, sizeof(value));
    return value;
}

struct TerritoryView {
    std::uintptr_t base;
    const std::byte* cells;
    std::uint32_t count;
};
thread_local const TerritoryView* active_territory{};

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

void SimulationDispatch::frame(std::uintptr_t base, const void* game) const noexcept {
    if (!game || active_territory || *reinterpret_cast<const void* const*>(base + 0x8061ec) != game) return;
    const auto world = *reinterpret_cast<const void* const*>(base + 0x806188);
    const auto width = world ? field<int>(world, 0) : 0;
    const auto height = world ? field<int>(world, 4) : 0;
    const auto count = world ? field<int>(world, 8) : 0;
    const auto cells = world ? field<const std::byte*>(world, 0x134) : nullptr;
    const bool ready = cells && width > 0 && height > 0 && count > 0 && static_cast<std::int64_t>(width) * height == count;
    const TerritoryView view{base, ready ? cells : nullptr, ready ? static_cast<std::uint32_t>(count) : 0};
    const RONModBaseSimulationFrameV1 event{sizeof(event), field<std::int32_t>(game, 0x550),
        ready ? width : 0, ready ? height : 0};
    active_territory = &view;
    for (const auto callback : callbacks_) {
        try { callback(&event); }
        catch (...) { runtime_event("simulation_frame: plugin callback failed"); }
    }
    active_territory = nullptr;
}

std::uint32_t SimulationDispatch::read_territory(RONModBaseTerritoryCellV1* cells, std::uint32_t cell_capacity,
    std::uint32_t* cell_count, RONModBaseTerritoryCityV1* cities, std::uint32_t city_capacity,
    std::uint32_t* city_count) noexcept {
    if (!active_territory || !active_territory->cells || !cell_count || !city_count)
        return RONMODBASE_TERRITORY_SNAPSHOT_UNAVAILABLE;
    *cell_count = active_territory->count;
    std::uint32_t count{};
    visit_cities(active_territory->base, [&](const void*, int, int, bool) { ++count; });
    *city_count = count;
    if ((cells && cell_capacity < *cell_count) || (cities && city_capacity < count))
        return RONMODBASE_TERRITORY_SNAPSHOT_BUFFER_TOO_SMALL;
    if (cells) {
        const auto native = active_territory->cells;
        for (std::uint32_t i = 0; i < *cell_count; ++i) {
            const auto cell = native + static_cast<std::size_t>(i) * 0x1c;
            cells[i] = {field<std::int16_t>(cell, 4), field<std::int8_t>(cell, 0xf), field<std::int8_t>(cell, 2)};
        }
    }
    if (cities) {
        std::uint32_t index{};
        visit_cities(active_territory->base, [&](const void* city, int owner, int slot, bool capital) {
            cities[index++] = {owner, slot, field<std::int32_t>(city, 0xc), field<std::int32_t>(city, 0x10), capital};
        });
    }
    return RONMODBASE_TERRITORY_SNAPSHOT_OK;
}
}
