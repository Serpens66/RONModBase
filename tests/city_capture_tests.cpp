#include "hooks/city_capture.hpp"

#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace {
using Bytes = std::array<std::byte, 0x1c * 8>;
using City = std::array<std::byte, 0xc0>;

void check(bool passed, const char* message) {
    if (!passed) throw std::runtime_error(message);
}

template<class T>
void write(void* address, std::size_t offset, T value) {
    std::memcpy(static_cast<std::byte*>(address) + offset, &value, sizeof(value));
}

City city_for(std::int16_t id, std::int16_t center, std::int8_t owner) {
    City data{};
    write(data.data(), 4, std::uint16_t{1});
    write(data.data(), 6, id);
    write(data.data(), 8, center);
    write(data.data(), 0xc, 4137);
    write(data.data(), 0x10, 9821);
    write(data.data(), 0x5e, owner);
    return data;
}

void register_cities(Bytes& cities, std::int32_t player, std::span<void*> slots) {
    auto* list = cities.data() + player * 0x1c;
    write(list, 4, static_cast<std::int32_t>(slots.size()));
    write(list, 8, static_cast<std::int32_t>(slots.size()));
    write(list, 0x10, slots.data());
}

std::vector<int> calls;
RONModBaseCityCaptureRequestV1 previous_request{};
RONModBaseCityCaptureEventV1 last_event{};
City* old_city{};
bool deny{};
bool fail_native{};
RONModBaseCityCaptureRequestV1 last_refused{};
std::string refusal_owner;
bool refusal_local{};

std::uint32_t __stdcall pre_check(const RONModBaseCityCaptureRequestV1* request) {
    calls.push_back(1);
    previous_request = *request;
    return deny ? RONMODBASE_CITY_CAPTURE_DENY : RONMODBASE_CITY_CAPTURE_ALLOW;
}

std::uint32_t __stdcall lower_check(const RONModBaseCityCaptureRequestV1*) {
    calls.push_back(2);
    return RONMODBASE_CITY_CAPTURE_ALLOW;
}

int __fastcall native_transfer(void*, void*, int receiver, int index, int owner) {
    calls.push_back(3);
    check(receiver == 1 && index == 0 && owner == 0, "Incorrect original transfer argument order");
    if (fail_native) return -1;
    write(old_city->data(), 4, std::uint16_t{0});
    return 1;
}

void __stdcall record_capture(const RONModBaseCityCaptureEventV1* event) {
    calls.push_back(4);
    last_event = *event;
}

void __stdcall record_refusal(const RONModBaseCityCaptureRefusalV1* event, char*, std::uint32_t) {
    calls.push_back(5);
    last_refused = event->request;
    refusal_owner = event->owner;
    refusal_local = event->local_receiver != 0;
}

void __stdcall next_refusal(const RONModBaseCityCaptureRefusalV1*, char*, std::uint32_t) { calls.push_back(6); }

std::uint32_t __stdcall restrict_to_small_city(const RONModBaseAssimilationUpgradeV1* event) {
    calls.push_back(1);
    check(event->size == sizeof(*event) && event->target_type == 0x19f, "Wrong assimilation event");
    return event->original_type == 0x19e ? RONMODBASE_CITY_CAPTURE_ALLOW : RONMODBASE_CITY_CAPTURE_DENY;
}

std::uint32_t __stdcall observe_upgrade(const RONModBaseAssimilationUpgradeV1*) {
    calls.push_back(2);
    return RONMODBASE_CITY_CAPTURE_ALLOW;
}

void verify_assimilation_upgrade() {
    rf::AssimilationUpgradeDispatch upgrade;
    check(upgrade.allows(0x1a0, 0x19f), "Missing subscribers changed Vanilla behavior");
    upgrade.subscribe(restrict_to_small_city);
    upgrade.subscribe(observe_upgrade);
    calls.clear();
    check(upgrade.allows(0x19e, 0x19f) && calls == std::vector<int>{1, 2},
          "Allow must reach every policy in registration order");
    calls.clear();
    check(!upgrade.allows(0x1a0, 0x19f) && calls == std::vector<int>{1},
          "Deny must prevent the upgrade and stop policy dispatch");
}

void verify_building_room() {
    std::vector<std::byte> image(0x80619c);
    auto* bytes = image.data();
    const auto base = reinterpret_cast<std::uintptr_t>(bytes);
    std::array<std::byte, 0x338> objects{};
    std::array<std::byte, 0x40> active{}, inactive{};
    std::vector<const void*> slots(3000, active.data());
    std::array starts{0, 2000}, ends{2000, 3000};
    write(bytes, 0x25d1a3, std::array<std::uint8_t, 10>{0x68, 0xb8, 0x0b, 0, 0, 0x68, 0xd0, 0x07, 0, 0});
    write(bytes, 0x25d1ad, std::array<std::uint8_t, 6>{0x57,0xe8,0xad,0xdb,0xff,0xff});
    write(bytes, 0x25af26, std::array<std::uint8_t, 13>{0x81,0xfa,0xd0,7,0,0,0x75,0x3e,0x68,0xe0,0,0,0});
    write(bytes, 0x25ad60, std::array<std::uint8_t, 6>{0x55, 0x8b, 0xec, 0x6a, 0xff, 0x68});
    write(bytes, 0x25adbc, std::array<std::uint8_t, 26>{
        0xf6, 0x41, 0x08, 0x01, 0x75, 0x2c, 0x66, 0x83, 0x79, 0x32, 0x00, 0x75, 0x25,
        0x8b, 0x01, 0xff, 0x50, 0x18, 0x85, 0xc0, 0x0f, 0x84, 0xa6, 0, 0, 0});
    write(bytes, 0x25adf9, std::array<std::uint8_t, 11>{0x8b, 0x07, 0x3b, 0x45, 0x10, 0x0f, 0x8d, 0xc9, 0x01, 0, 0});
    write(bytes, 0x1bff0, std::array<std::uint8_t, 3>{0x33, 0xc0, 0xc3});
    write(bytes, 0x80618c, objects.data());
    write(bytes, 0x806198, starts.data());
    write(bytes, 0x806190, ends.data());
    write(bytes, 0x742174 + 0x18, base + 0x1bff0);
    write(active.data(), 8, std::uint8_t{1});
    write(inactive.data(), 0, base + 0x742174);
    write(objects.data(), 0x1f4, 1);
    write(objects.data(), 0x08, 3000);
    write(objects.data(), 0x0c, 3000);
    write(objects.data(), 0x14, slots.data());
    write(objects.data(), 0x184, 3000);
    const auto room = [&] { return rf::building_room(base, 0); };
    check(room() == RONMODBASE_BUILDING_ROOM_FULL, "Full building range escaped the guard");
    slots.back() = inactive.data();
    write(inactive.data(), 0x32, std::uint16_t{1});
    check(room() == RONMODBASE_BUILDING_ROOM_FULL, "Temporarily held slot was reusable");
    write(inactive.data(), 0x32, std::uint16_t{0});
    check(room() == RONMODBASE_BUILDING_ROOM_AVAILABLE, "Idle stock building slot was missed");
    write(inactive.data(), 0, std::uintptr_t{0});
    check(room() == RONMODBASE_BUILDING_ROOM_UNKNOWN, "Unknown object kind was classified as full");
    write(objects.data(), 0x184, 2999);
    check(room() == RONMODBASE_BUILDING_ROOM_AVAILABLE, "Available stock range could not grow");
    starts[1] = ends[0] = 15000;
    ends[1] = 18000;
    write(bytes, 0x25d1a9, starts[1]);
    write(bytes, 0x25d1a4, ends[1]);
    check(room() == RONMODBASE_BUILDING_ROOM_UNKNOWN, "A stock class selector cannot serve expanded boundaries");
    write(bytes, 0x25af28, starts[1]);
    slots.resize(18000, active.data());
    write(objects.data(), 0x08, 18000);
    write(objects.data(), 0x0c, 18000);
    write(objects.data(), 0x14, slots.data());
    write(objects.data(), 0x184, 18000);
    check(room() == RONMODBASE_BUILDING_ROOM_FULL, "Scan the complete widened building range");
    slots.back() = inactive.data();
    write(inactive.data(), 0, base + 0x742174);
    check(room() == RONMODBASE_BUILDING_ROOM_AVAILABLE, "Use a free building beyond the original ID range");
    ends[1] = 18001;
    check(room() == RONMODBASE_BUILDING_ROOM_UNKNOWN, "Refuse a mismatch between native tables and call-site bounds");
    ends[1] = 18000;
    bytes[0x25d1a3] = std::byte{0x90};
    check(room() == RONMODBASE_BUILDING_ROOM_UNKNOWN, "Reject a changed opcode at the limit push");
}
}

int main() try {
    Bytes cities{};
    auto old = city_for(0, 2044, 0);
    auto replacement = city_for(1, 2100, 1);
    old_city = &old;
    std::array<void*, 1> source{old.data()};
    std::array<void*, 2> destination{nullptr, replacement.data()};
    register_cities(cities, 0, source);
    register_cities(cities, 1, destination);
    rf::CityCaptureDispatch dispatch;
    const RONModBaseCityCaptureSubscriberV1 first{sizeof(first), pre_check, record_capture};
    const RONModBaseCityCaptureSubscriberV1 second{sizeof(second), lower_check, nullptr};
    check(dispatch.subscribe("first", first) && dispatch.subscribe("second", second) &&
          !dispatch.subscribe("first", second), "Unexpected subscription result");
    dispatch.subscribe_refusal(record_refusal);
    dispatch.subscribe_refusal(next_refusal);
    *dispatch.plan().original_out = reinterpret_cast<void*>(native_transfer);
    RONModBaseCityCaptureRequestV1 request{sizeof(request), RONMODBASE_CITY_CAPTURE_COMBAT, {0, 0, -1, 0, 0}, 1};
    deny = true;
    check(dispatch.transfer(cities.data(), request) == -1 && calls == std::vector<int>{1, 5, 6},
          "The selected veto must notify all observers and bypass the original and later checks");
    check(refusal_owner == "first" && last_refused.previous.center_slot == 2044 &&
          last_refused.source == RONMODBASE_CITY_CAPTURE_COMBAT && !refusal_local,
          "The refusal must identify the winning policy and copy the old city");
    for (const std::uint32_t source_kind : {RONMODBASE_CITY_CAPTURE_BRIBE, RONMODBASE_CITY_CAPTURE_ASSIMILATE}) {
        auto preflight = last_refused;
        preflight.source = source_kind;
        calls.clear();
        check(!dispatch.allowed(preflight) && calls == std::vector<int>{1, 5, 6} &&
              last_refused.source == source_kind, "Spell preflight must publish exactly one selected refusal");
    }
    check(previous_request.previous.center_slot == 2044 && previous_request.previous.coord_x == 4137 &&
          previous_request.previous.coord_y == 9821, "Missing source city snapshot");
    deny = false;
    fail_native = true;
    calls.clear();
    check(dispatch.transfer(cities.data(), request) == -1 && calls == std::vector<int>{1, 2, 3},
          "Native failure produced an event");
    fail_native = false;
    calls.clear();
    check(dispatch.transfer(cities.data(), request) == 1 && calls == std::vector<int>{1, 2, 3, 4},
          "Accepted combat transfer did not publish once");
    check(last_event.previous.center_slot == 2044 && last_event.current.center_slot == 2100 &&
          last_event.current.city_index == 1 && last_event.current.player == 1,
          "Success event reused the invalidated city or misinterpreted the new index");
    for (auto source_kind : {RONMODBASE_CITY_CAPTURE_UNKNOWN, RONMODBASE_CITY_CAPTURE_BRIBE,
                            RONMODBASE_CITY_CAPTURE_ASSIMILATE}) {
        old = city_for(0, 2044, 0);
        calls.clear();
        request.source = source_kind;
        check(dispatch.transfer(cities.data(), request) == 1 && calls == std::vector<int>{3, 4},
              "Unknown or already checked transfer received a second veto");
    }
    verify_building_room();
    verify_assimilation_upgrade();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
