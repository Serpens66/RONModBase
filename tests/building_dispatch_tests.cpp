#include "hooks/buildings.hpp"
#include "hooks/economy.hpp"
#include "hooks/simulation.hpp"
#include "hooks/simulation_state.hpp"

#include <array>
#include <bit>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace {
void check(bool passed, const char* message) {
    if (!passed) throw std::runtime_error(message);
}

template<class T>
void write(void* address, std::size_t offset, T value) {
    std::memcpy(static_cast<std::byte*>(address) + offset, &value, sizeof(value));
}

using ObjectBytes = std::array<std::byte, 0x338>;
std::array<std::byte, 8> final_type{};
const void** slot_entry{};
bool replace_slot{};
int original_activations{};
std::vector<RONModBaseBuildingCompletedV1> events;

void __fastcall activate_native(void* object, void*, int, int, int) {
    ++original_activations;
    write(object, 8, std::uint8_t{5});
    write(object, 0x18, final_type.data());
    if (replace_slot) *slot_entry = nullptr;
}

void __stdcall completed(const RONModBaseBuildingCompletedV1* event) { events.push_back(*event); }

void verify_completion() {
    rf::BuildingDispatch dispatch;
    dispatch.subscribe_completed(completed);
    auto plans = dispatch.completion_plans(0x400000);
    for (auto& plan : plans) *plan.original_out = reinterpret_cast<void*>(activate_native);

    ObjectBytes objects{};
    std::array<std::byte, 0x34> building{};
    const void* const manager = objects.data();
    const auto offset = 0x1c * 2;
    std::array<const void*, 2> slots{nullptr, building.data()};
    slot_entry = &slots[1];
    write(objects.data(), 0x1f4, 1);
    write(objects.data(), 0x08 + offset, 2);
    write(objects.data(), 0x0c + offset, 2);
    write(objects.data(), 0x14 + offset, slots.data());
    write(building.data(), 9, std::uint8_t{2});
    write(building.data(), 0xa, std::int16_t{1});
    write(building.data(), 0x10, std::bit_cast<std::uint32_t>(-21) ^ 0x63637u);
    write(building.data(), 0x14, std::uint32_t{2816} ^ 0x63637u);
    write(building.data(), 0x30, std::uint16_t{60000});
    write(final_type.data(), 4, 415);

    struct Origin { std::uintptr_t caller; std::uint32_t source; };
    const std::array origins{Origin{0x243669, RONMODBASE_BUILDING_COMPLETED_BY_WORK},
        Origin{0x5f4ea5, RONMODBASE_BUILDING_COMPLETED_BY_SCENARIO},
        Origin{0x3c38c3, RONMODBASE_BUILDING_COMPLETED_BY_HURRY}};
    for (const auto& origin : origins) {
        const auto count = events.size();
        write(building.data(), 8, std::uint8_t{1});
        dispatch.activate(origin.caller == 0x243669, building.data(), &manager, origin.caller, 0, 1, 1);
        check(events.size() == count + 1, "Completion did not publish exactly once");
        const auto& e = events.back();
        check(e.size == sizeof(e) && e.source == origin.source && e.owner == 2 && e.object_slot == 1 &&
              e.object_uid == 60000 && e.type_index == 415 && e.coord_x == -21 && e.coord_y == 2816,
              "Incorrect completed building snapshot");
        dispatch.activate(false, building.data(), &manager, origin.caller, 0, 1, 1);
    }
    write(building.data(), 8, std::uint8_t{1});
    dispatch.activate(true, building.data(), &manager, 0x223f6a, 0, 1, 0);
    write(building.data(), 8, std::uint8_t{1});
    replace_slot = true;
    dispatch.activate(false, building.data(), &manager, 0x5f4ea5, 0, 1, 1);
    check(events.size() == 3 && original_activations == 8,
          "Duplicate, inapplicable or replaced-slot activation published an event");
}

std::vector<int> checked_slots;
int blocked_reason = 9;
int retry_result{};
bool saw_first{};
RONModBaseConstructionOutcomeV1 final_reason{};

int __fastcall native_check(void*, void*, int x, int y, int owner, int slot, int*) {
    check(x == 31 && y == -28 && owner == 1, "Site check arguments were altered");
    checked_slots.push_back(slot);
    return slot == -1 ? retry_result : blocked_reason;
}

std::uint32_t __stdcall first_policy(const RONModBaseConstructionCheckV1* event) {
    check(event && event->size == sizeof(*event) && event->type_index == 419 && event->object_slot == 2011 &&
        event->native_reason == blocked_reason && !event->retry_owner, "Incorrect site check event");
    return RONMODBASE_CONSTRUCTION_RETRY_GATHER;
}

std::uint32_t __stdcall second_policy(const RONModBaseConstructionCheckV1* event) {
    saw_first = event->retry_owner && std::string_view(event->retry_owner) == "first";
    return RONMODBASE_CONSTRUCTION_RETRY_GATHER;
}

void __stdcall checked(const RONModBaseConstructionOutcomeV1* result) { final_reason = *result; }

void verify_construction_check() {
    rf::BuildingDispatch dispatch;
    std::array<std::byte, 8> type{};
    write(type.data(), 4, 419);
    const RONModBaseConstructionSubscriberV1 first{sizeof(first), first_policy, nullptr};
    const RONModBaseConstructionSubscriberV1 second{sizeof(second), second_policy, checked};
    dispatch.subscribe_check("first", first);
    dispatch.subscribe_check("second", second);
    const auto run = [&] {
        return dispatch.check_site(reinterpret_cast<std::uintptr_t>(native_check), type.data(), 31, -28, 1, 2011, nullptr);
    };
    check(run() == 0 && saw_first && checked_slots == std::vector<int>{2011, -1} &&
          final_reason.check.native_reason == 9 && final_reason.retry_reason == 0 && final_reason.effective_reason == 0,
          "Successful retry did not publish an accurate outcome");
    checked_slots.clear();
    retry_result = 13;
    check(run() == 9 && checked_slots == std::vector<int>{2011, -1} &&
          final_reason.retry_reason == 13 && final_reason.effective_reason == 9,
          "Failed retry replaced the original rejection");
    checked_slots.clear();
    blocked_reason = 0x2a;
    check(run() == 0x2a && checked_slots == std::vector<int>{2011} &&
          final_reason.retry_reason == -1 && final_reason.effective_reason == 0x2a,
          "Wonder handling was intercepted or failed to reach the observer");
}

bool saw_work_owner{};
int work_observations{};
RONModBaseConstructionWorkV1 observed_work{};

int __stdcall same_work(const RONModBaseConstructionWorkV1* event) { return event->native_amount; }
int __stdcall reduce_work(const RONModBaseConstructionWorkV1* event) { return event->native_amount / 2; }
int __stdcall increase_work(const RONModBaseConstructionWorkV1* event) {
    saw_work_owner = event->accepted_owner && std::string_view(event->accepted_owner) == "reduce" &&
        event->effective_amount == 32;
    return 125;
}
void __stdcall observe_work(const RONModBaseConstructionWorkV1* event) {
    ++work_observations;
    observed_work = *event;
}

void verify_construction_work() {
    rf::BuildingDispatch dispatch;
    dispatch.subscribe_work("unchanged", {sizeof(RONModBaseConstructionWorkSubscriberV1), same_work, nullptr});
    dispatch.subscribe_work("reduce", {sizeof(RONModBaseConstructionWorkSubscriberV1), reduce_work, nullptr});
    dispatch.subscribe_work("increase", {sizeof(RONModBaseConstructionWorkSubscriberV1), increase_work, observe_work});
    const auto plan = dispatch.work_plan();
    check(plan.rva == 0x1eef75 && plan.kind == rf::HookKind::mid_hook, "Incorrect construction work site");

    ObjectBytes objects{};
    std::array<std::byte, 0x74> site{}, worker{};
    const auto offset = 0x1c * 2;
    std::array<const void*, 2> slots{site.data(), worker.data()};
    write(objects.data(), 0x1f4, 1);
    write(objects.data(), 0x08 + offset, 2);
    write(objects.data(), 0x0c + offset, 2);
    write(objects.data(), 0x14 + offset, slots.data());
    for (auto object : {site.data(), worker.data()}) {
        write(object, 8, std::uint8_t{1});
        write(object, 9, std::uint8_t{2});
    }
    write(site.data(), 0x10, std::uint32_t{2918} ^ 0x63637u);
    write(site.data(), 0x14, std::bit_cast<std::uint32_t>(-96) ^ 0x63637u);
    write(site.data(), 0x18, final_type.data());
    write(site.data(), 0x30, std::uint16_t{48280});
    write(worker.data(), 0xa, std::int16_t{1});
    write(worker.data(), 0x30, std::uint16_t{62700});

    constexpr std::uintptr_t base = 0x400000;
    write(site.data(), 0, base + 0x742174);
    write(site.data(), 0x72, std::int16_t{3});
    check(rf::building_city(base, objects.data(), 2, 0, 48280) == 3 &&
          rf::building_city(base, objects.data(), 2, 0, 48281) == -1,
          "Building city query did not validate the current object identity");
    write(site.data(), 0, base + 0x742cf8);
    check(rf::building_city(base, objects.data(), 2, 0, 48280) == -1,
          "A standalone wall must not publish the City field from the Build layout");

    check(dispatch.construction_work(site.data(), worker.data(), objects.data(), 64) == 32 && saw_work_owner,
          "Construction work priority did not keep the first change");
    check(work_observations == 1 && observed_work.size == sizeof(observed_work) &&
          observed_work.owner == 2 && observed_work.object_slot == 0 && observed_work.object_uid == 48280 &&
          observed_work.worker_owner == 2 && observed_work.worker_slot == 1 && observed_work.worker_uid == 62700 &&
          observed_work.type_index == 415 && observed_work.coord_x == 2918 && observed_work.coord_y == -96 &&
          observed_work.native_amount == 64 && observed_work.effective_amount == 32,
          "Construction work did not publish the correct site and worker");
    slots[1] = nullptr;
    check(dispatch.construction_work(site.data(), worker.data(), objects.data(), 64) == 64 && work_observations == 1,
          "Construction work for an unverified worker was dispatched");
}

bool queue_owner_seen{}, income_owner_seen{};
std::uint32_t __stdcall scale_income(const RONModBaseIncomeV1*, std::int32_t* replacement) {
    replacement[RONMODBASE_RESOURCE_OIL] = 9;
    return 1;
}
std::uint32_t __stdcall second_income(const RONModBaseIncomeV1* data, std::int32_t* replacement) {
    income_owner_seen = data->accepted_owner && std::string_view(data->accepted_owner) == "scale" &&
                        data->effective_income[RONMODBASE_RESOURCE_OIL] == 9;
    replacement[RONMODBASE_RESOURCE_OIL] = 123;
    return 1;
}
int __stdcall invalid_queue(const RONModBaseQueueWorkV1*) { return INT32_MAX; }
int __stdcall scale_queue(const RONModBaseQueueWorkV1* data) { return data->native_amount / 2; }
int __stdcall second_queue(const RONModBaseQueueWorkV1* data) {
    queue_owner_seen = data->accepted_owner && std::string_view(data->accepted_owner) == "scale" &&
                       data->effective_amount == 24;
    return 47;
}

void verify_economy() {
    rf::EconomyDispatch dispatch;
    constexpr auto size = sizeof(RONModBaseEconomySubscriberV1);
    dispatch.subscribe("overflow", {size, nullptr, nullptr, invalid_queue, nullptr});
    dispatch.subscribe("scale", {size, scale_income, nullptr, scale_queue, nullptr});
    dispatch.subscribe("later", {size, second_income, nullptr, second_queue, nullptr});

    RONModBaseIncomeV1 income{sizeof(income), RONMODBASE_INCOME_OIL_WELL, 2, 3, 10, 30011,
        {-12, 0, 2, 3, 4, 25}, {}, nullptr};
    dispatch.income(income);
    check(income_owner_seen && income.native_income[5] == 25 && income.effective_income[5] == 9 &&
          income.effective_income[0] == -12 && income.effective_income[4] == 4,
          "Income dispatch did not preserve the original vector and the first owner's replacement");

    RONModBaseQueueWorkV1 work{sizeof(work), 2, 3, 10, 30011, 432, 0, 488, 150, 48, 48, nullptr};
    dispatch.queue_work(work);
    check(queue_owner_seen && work.native_amount == 48 && work.effective_amount == 24,
          "Queue accepted overflow or did not use the first safe replacement");
}

bool saw_territory{};
void __stdcall snapshot_frame(const RONModBaseSimulationFrameV1* event) {
    std::array<RONModBaseTerritoryCellV1, 2> cells{{{10, 4, 9}, {10, 4, 9}}};
    std::array<RONModBaseTerritoryCityV1, 1> cities{};
    std::uint32_t cell_count{}, city_count{};
    using Simulation = rf::SimulationDispatch;
    const auto too_small = Simulation::read_territory(cells.data(), 1, &cell_count, cities.data(), 1, &city_count);
    const auto first_region = cells[0].region;
    const auto empty_city = cities[0].is_capital;
    const auto full = Simulation::read_territory(cells.data(), 2, &cell_count, cities.data(), 1, &city_count);
    saw_territory = event && event->width == 2 && event->height == 1 && event->frame == 150 &&
        too_small == RONMODBASE_TERRITORY_SNAPSHOT_BUFFER_TOO_SMALL && first_region == 10 && empty_city == 0 &&
        full == RONMODBASE_TERRITORY_SNAPSHOT_OK && cell_count == 2 && city_count == 1 &&
        cells[0].region == -12 && cells[0].owner == -1 && cells[0].land == 1 &&
        cities[0].owner == 1 && cities[0].city_slot == 1 && cities[0].is_capital && cities[0].coord_y == 1536;
}

void verify_territory_snapshot() {
    rf::SimulationDispatch dispatch;
    dispatch.subscribe(snapshot_frame);

    std::vector<std::byte> globals(0xa3a390 + 0x6eec * 8);
    std::array<std::byte, 0x554> game{};
    std::array<std::byte, 0x138> world{};
    std::array<std::byte, 0x1c * 2> tiles{};
    std::array<std::byte, 0x5f> city{};
    std::array<const void*, 2> city_slots{nullptr, city.data()};
    write(globals.data(), 0x806188, world.data());
    write(globals.data(), 0x8061ec, game.data());
    write(game.data(), 0x550, 150);
    write(world.data(), 0, 2);
    write(world.data(), 4, 1);
    write(world.data(), 8, 2);
    write(world.data(), 0x134, tiles.data());
    write(tiles.data(), 2, std::int8_t{1});
    write(tiles.data(), 4, std::int16_t{-12});
    write(tiles.data(), 0xf, std::int8_t{-1});
    write(globals.data(), 0xa3a390 + 0x6eec, 1u);
    write(globals.data(), 0xa3a390 + 0x6eec + 0x408, 2);
    write(globals.data(), 0x809960 + 0x1c + 4, 2);
    write(globals.data(), 0x809960 + 0x1c + 8, 2);
    write(globals.data(), 0x809960 + 0x1c + 0x10, city_slots.data());
    write(city.data(), 4, std::uint16_t{0x11});
    write(city.data(), 6, std::int16_t{1});
    write(city.data(), 0x10, 1536);
    write(city.data(), 0x5e, std::int8_t{1});
    dispatch.frame(reinterpret_cast<std::uintptr_t>(globals.data()), game.data());
    check(saw_territory, "Simulation snapshot did not preserve validated tile and capital data");
    std::uint32_t cells{}, cities{};
    check(rf::SimulationDispatch::read_territory(nullptr, 0, &cells, nullptr, 0, &cities) ==
          RONMODBASE_TERRITORY_SNAPSHOT_UNAVAILABLE, "Territory snapshot outlived its native callback");
}

std::uint8_t first_state{19}, second_state{27};
std::uint32_t __stdcall write_first(std::uint8_t* data, std::uint32_t length) {
    if (length != 1) return 0;
    *data = first_state;
    return 1;
}
std::uint32_t __stdcall write_second(std::uint8_t* data, std::uint32_t length) {
    if (length != 1) return 0;
    *data = second_state;
    return 1;
}
std::uint32_t __stdcall validate_state(const std::uint8_t* data, std::uint32_t length) {
    return length == 1 && data && *data < 100;
}
void __stdcall restore_first(const std::uint8_t* data, std::uint32_t length) { first_state = length == 1 ? *data : 0; }
void __stdcall restore_second(const std::uint8_t* data, std::uint32_t length) { second_state = length == 1 ? *data : 0; }

void verify_simulation_state() {
    const RONModBaseSimulationStateV1 first{sizeof(first), 1, 1, write_first, validate_state, restore_first};
    const RONModBaseSimulationStateV1 second{sizeof(second), 2, 1, write_second, validate_state, restore_second};
    rf::SimulationStateDispatch forward, reversed;
    forward.subscribe("a", first);
    forward.subscribe("b", second);
    reversed.subscribe("b", second);
    reversed.subscribe("a", first);
    const auto encoded = forward.encode();
    const auto sum = forward.checksum();
    check(sum && reversed.checksum() == sum && reversed.encode() == encoded,
          "Save state depended on registration order");
    first_state = 10;
    second_state = 11;
    auto invalid = encoded;
    invalid.back() = 200;
    check(!forward.decode(invalid) && first_state == 10 && second_state == 11 && forward.checksum() != sum,
          "Validation must finish before changing any participant's state");
    check(!forward.decode(std::span(encoded).first(encoded.size() - 1)), "Truncated participant was accepted");
    check(reversed.decode(encoded) && first_state == 19 && second_state == 27 && reversed.checksum() == sum,
          "Restored state differs from the original sample");
    check(forward.decode({}) && first_state == 0 && second_state == 0, "Legacy save inherited the previous state");
}
}

int main() try {
    verify_completion();
    verify_construction_check();
    verify_construction_work();
    verify_economy();
    verify_territory_snapshot();
    verify_simulation_state();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
