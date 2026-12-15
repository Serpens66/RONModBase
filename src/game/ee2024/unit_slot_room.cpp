#include "game/ee2024/unit_slot_room.hpp"
#include "hooks/preserve_thread_state.hpp"
#include "game/ee2024/command_outbox.hpp"
#include "game/ee2024/local_game_message.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace rf::unit_slot_room {
namespace {
constexpr unsigned room_site = 0x25e119;
constexpr unsigned failure_exit = 0x25e68d;
constexpr unsigned objects_global = 0x80618c;
constexpr unsigned units_global = 0x80aeb0;
constexpr unsigned range_push = 0x25e12d;
constexpr unsigned unit_boundary = 0x8ab300;
constexpr unsigned owner_stride = 0x1c;
constexpr unsigned unit_classifier = 0x1e0e0;
constexpr unsigned other_classifier = 0x1bff0;
constexpr std::array<std::uintptr_t, 17> direct_callers{0x1ab67f,0x1abf62,0x211988,0x211c91,0x217ef2,0x22fa03,0x23029b,
    0x24be25,0x25c406,0x25e040,0x270f39,0x2746f6,0x302852,0x340b8d,0x341864,0x5e2417,0x5e25a8};
std::uintptr_t image{};
std::uintptr_t notification_image{};
constexpr std::uintptr_t allocation_return = 0x25e13c;
constexpr std::uintptr_t capacity_compare = 0x25adf9;
constexpr std::uintptr_t exhausted_result = 0x25afcf;
constexpr std::uint8_t capacity_check[]{0x8b,0x07,0x3b,0x45,0x10,0x0f,0x8d,0xc9,0x01,0,0};
constexpr std::uint8_t negative_result[]{0x83,0xc8,0xff};
constexpr unsigned unit_init = 0x25e0c0;
constexpr unsigned forwarder_entry = 0x61310;
constexpr unsigned forwarder_return = 0x61331;
constexpr unsigned setup_place_unit = 0x1abca0;
constexpr unsigned setup_forwarder_return = 0x1abf05;
constexpr unsigned carrier_queue_consume = 0x2112d3;
constexpr unsigned carrier_queue_retry = 0x2112c8;
constexpr unsigned building_train = 0x228660;
constexpr unsigned building_wait = 0x2285b2;
constexpr unsigned queue_finish_call = 0x21ec17;
constexpr unsigned library_finish_call = 0x21ed89;
constexpr unsigned unit_types_global = 0x8061fc;
constexpr std::uint8_t building_wait_bytes[]{0x5f,0x5e,0x33,0xc0,0x5b,0x5d,0xc2,0x04,0};
constexpr std::uint8_t queue_finish_bytes[]{0xff,0x90,0xb0,0x01,0,0,0x89,0x45,0xd4,0x85,0xc0,0x7e,0x5a};
constexpr std::uint8_t library_finish_bytes[]{0xff,0x90,0xb0,0x01,0,0,0x85,0xc0,0x74,0x3d};
constexpr std::uint8_t carrier_wait_bytes[]{0x8b,0x45,0xf0,0x29,0x43,0x64,0xe9,0xf3,0x01,0,0};

struct NativeCaller {
    unsigned return_rva;
    std::string_view continuation;
};
using namespace std::string_view_literals;
constexpr std::array cheat_callers{
    NativeCaller{0x192dc7, "\x8b\x4c\x24\x14\x57"sv},
    NativeCaller{0x192e46, "\x81\xc6\xec\x6e\x00\x00\x47"sv},
};
constexpr std::array forwarded_callers{
    NativeCaller{0x211407, "\x8b\xf8\x85\xff\x0f\x88\xb5\x00\x00\x00"sv},
    NativeCaller{0x5e26f3, "\x85\xc0\x78\x13"sv},
};
constexpr std::array setup_callers{
    NativeCaller{0x1ab11b, "\x8b\x4d\x0c\x6a\x09"sv},
    NativeCaller{0x1ab15b, "\xa1"sv}, // MOV replaces EAX with a relocated global before the next test.
    NativeCaller{0x1ab1a4, "\x8b\x4d\x0c\x6a\x16"sv},
    NativeCaller{0x1ab1cd, "\x51\xff\x75\xf8\x8b\x4d\x0c"sv},
    NativeCaller{0x1ab1e8, "\x8b\x4d\x0c\x6a\x05"sv},
    NativeCaller{0x1ab2fc, "\x85\xc0\x78\x1b"sv},
    NativeCaller{0x1ab3c7, "\xe9\xf3\x02\x00\x00"sv},
    NativeCaller{0x1ab734, "\xeb\x89"sv},
    NativeCaller{0x3970f7, "\x8b\xf0\x85\xf6\x78\x24"sv},
};

struct LocalNotice {
    command_outbox::LocalSession session;
    std::uint32_t shown_tick{};
    int frame{};
};
thread_local LocalNotice last_notice;

template<class T>
T read(std::uintptr_t p, std::size_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(p + offset), sizeof value);
    return value;
}

template<std::size_t N>
bool intact(std::uintptr_t address, const std::uint8_t (&bytes)[N]) noexcept {
    return std::memcmp(reinterpret_cast<const void*>(address), bytes, N) == 0;
}

bool matches_caller(std::uintptr_t return_rva, unsigned target, std::span<const NativeCaller> callers) noexcept {
    const auto caller = std::ranges::find(callers, return_rva, &NativeCaller::return_rva);
    if (caller == callers.end()) return false;
    const auto address = image + return_rva;
    return read<std::uint8_t>(address - 5) == 0xe8 &&
        return_rva + read<std::int32_t>(address - 4) == target &&
        std::memcmp(reinterpret_cast<const void*>(address), caller->continuation.data(), caller->continuation.size()) == 0;
}

bool forwarder_intact() noexcept {
    constexpr std::uint8_t forwarder_frame[]{0x55,0x8b,0xec,0x51,0x8b,0x0d};
    constexpr std::uint8_t forwarder_body[]{0x6a,0xff,0x6a,0xff,0x6a,0xff,0xff,0x75,0x14,0xff,0x75,0x10,
        0xff,0x75,0x0c,0xff,0x75,0x08,0xe8,0x8f,0xcd,0x1f,0,0x8b,0xe5,0x5d,0xc2,0x1c,0};
    return intact(image + forwarder_entry, forwarder_frame) &&
        read<std::uintptr_t>(image + forwarder_entry + 6) == image + objects_global &&
        intact(image + forwarder_entry + 10, forwarder_body);
}

bool admits_failure(std::uintptr_t frame) noexcept {
    const auto caller = read<std::uintptr_t>(frame, 4) - image;
    if (std::binary_search(direct_callers.begin(), direct_callers.end(), caller) || matches_caller(caller, unit_init, cheat_callers))
        return true;
    if (caller != forwarder_return) return false;

    const auto forwarder = read<std::uintptr_t>(frame);
    if (forwarder != frame + 0x28 || !forwarder_intact()) return false;

    const auto parent = read<std::uintptr_t>(forwarder, 4) - image;
    if (matches_caller(parent, forwarder_entry, forwarded_callers)) return true;

    constexpr std::array setup_forwarder{NativeCaller{setup_forwarder_return, "\x5f\x5e\x5b\x8b\xe5\x5d\xc2\x18\x00"sv}};
    const auto setup = read<std::uintptr_t>(forwarder);
    return setup == forwarder + 0x54 && matches_caller(parent, forwarder_entry, setup_forwarder) &&
        matches_caller(read<std::uintptr_t>(setup, 4) - image, setup_place_unit, setup_callers);
}

void notify(std::uintptr_t base, unsigned owner, int limit) noexcept {
    if (base != notification_image || owner >= 8 || !limit) return;
    const auto local = command_outbox::local_session(base);
    if (local.owner != static_cast<int>(owner) || read<std::uintptr_t>(base + 0x8061e8) != local.game ||
        !read<std::uintptr_t>(base + 0x806208)) return;
    const auto leader = base + 0xa3a390 + owner * 0x6eec;
    if ((read<std::uint32_t>(leader) & 5) != 5 || read<unsigned>(leader, 8) != owner) return;

    const auto tick = read<std::uint32_t>(local.game, 0x844);
    const auto frame = read<int>(local.game, 0x550);
    if (frame < 0 || (last_notice.session == local && frame >= last_notice.frame &&
                      tick - last_notice.shown_tick < 900u)) return;

    char message[game_message_capacity]{};
    const auto length = std::snprintf(message, sizeof(message),
        "Unit limit reached: %d unit slots. Each soldier uses one. Free slots to train units or create troop transports.",
        limit);
    if (length <= 0 || static_cast<std::size_t>(length) >= sizeof(message)) return;
    last_notice = {local, tick, frame};
    show_local_game_message(base, message);
}

void observe_failure(safetyhook::Context& context) noexcept {
    if (!notification_image || static_cast<std::int32_t>(context.eax) != -1 ||
        read<std::int32_t>(context.ebp, 0x18) >= 0) return;
    const auto owner = read<unsigned>(context.ebp, 8);
    if (owner >= 8 || context.edi != owner) return;
    const PreserveThreadState preserve;
    const auto base = notification_image;
    const auto limit = slot_end(base);
    if (!limit || !intact(base + capacity_compare, capacity_check) || !intact(base + exhausted_result, negative_result))
        return;
    const auto objects = read<std::uintptr_t>(base + objects_global);
    if (objects >= 0x10000 && read<int>(objects, 0x15c + owner * sizeof(int)) == limit)
        notify(base, owner, limit);
}

bool certainly_short(std::uintptr_t objects, unsigned owner, int required, int end) noexcept {
    const auto object_list = objects + 4 + owner * owner_stride;
    const auto unit_list = image + units_global + owner * owner_stride;
    const auto mark = read<int>(objects, 0x15c + owner * sizeof(int));
    const auto listed = read<int>(object_list, 4);
    const auto reserved = read<int>(object_list, 8);
    if (!end || mark < 0 || mark > end || listed < end || reserved < listed) return false;

    auto available = end - mark;
    if (available >= required) return false;
    const auto units_listed = read<int>(unit_list, 4);
    if (units_listed < mark || units_listed > read<int>(unit_list, 8)) return false;
    const auto objects_table = read<std::uintptr_t>(object_list, 0x10);
    const auto units_table = read<std::uintptr_t>(unit_list, 0x10);
    if (objects_table < 0x10000 || units_table < 0x10000) return false;

    constexpr std::uint8_t returns_one[]{0xb8,1,0,0,0,0xc3};
    constexpr std::uint8_t returns_zero[]{0x33,0xc0,0xc3};
    for (int slot = 0; slot < mark; ++slot) {
        const auto object = read<std::uintptr_t>(objects_table, slot * sizeof(void*));
        if (object < 0x10000) return false;
        if ((read<std::uint8_t>(object, 8) & 1) || read<std::uint16_t>(object, 0x32)) continue;
        const auto table = read<std::uintptr_t>(object);
        if (table < image + 0x710000 || table >= image + 0x780000) return false;
        const auto classifier = read<std::uintptr_t>(table, 0x18);
        if (classifier == image + unit_classifier && intact(classifier, returns_one)) {
            const auto unit = read<std::uintptr_t>(units_table, slot * sizeof(void*));
            if (unit < 0x10000) return false;
            if (read<std::int16_t>(unit, 0x8e) >= 0) continue;
        } else if (classifier != image + other_classifier || !intact(classifier, returns_zero)) {
            return false;
        }
        if (++available >= required) return false;
    }
    return true;
}

int unit_members(int type) noexcept {
    const auto types = read<std::uintptr_t>(image + unit_types_global);
    if (types < 0x10000 || type < 0 || type >= read<int>(types, 4)) return 0;
    const auto entries = read<std::uintptr_t>(types, 0x10);
    if (entries < 0x10000) return 0;
    const auto definition = read<std::uintptr_t>(entries, static_cast<unsigned>(type) * sizeof(void*));
    return definition < 0x10000 ? 0 : read<int>(definition, 0x308);
}

void keep_carrier_order(safetyhook::Context& context) noexcept {
    const auto carrier = context.ebx;
    if (carrier < 0x10000 || !read<std::int16_t>(carrier, 0xa0)) return;
    const auto owner = read<std::uint8_t>(carrier, 9);
    if (owner >= 8 || !matches_caller(0x211407, forwarder_entry, forwarded_callers) || !forwarder_intact() ||
        !intact(image + carrier_queue_retry, carrier_wait_bytes)) return;

    const auto required = unit_members(static_cast<std::int32_t>(context.edi));
    const auto objects = read<std::uintptr_t>(image + objects_global);
    if (required <= 0 || objects < 0x10000) return;

    const PreserveThreadState preserve;
    const auto limit = slot_end(image);
    if (!certainly_short(objects, owner, required, limit)) return;

    // Use the existing retry just after the population checks, before any queue changes.
    context.eip = image + carrier_queue_retry;
    notify(image, owner, limit);
}

void keep_building_order(safetyhook::Context& context) noexcept {
    const auto building = context.ebx;
    if (building < 0x10000 || context.ebp < 0x10000) return;
    const auto caller = read<std::uintptr_t>(context.ebp, 4) - image;
    const bool can_wait =
        (caller == queue_finish_call + 6 && intact(image + queue_finish_call, queue_finish_bytes)) ||
        (caller == library_finish_call + 6 && intact(image + library_finish_call, library_finish_bytes));
    if (!can_wait || !intact(image + building_wait, building_wait_bytes)) return;

    const auto owner = read<std::uint8_t>(building, 9);
    const auto required = unit_members(read<int>(context.ebp, 8));
    const auto objects = read<std::uintptr_t>(image + objects_global);
    if (owner >= 8 || required <= 0 || objects < 0x10000) return;

    const PreserveThreadState preserve;
    const auto limit = slot_end(image);
    if (!certainly_short(objects, owner, required, limit)) return;

    // The existing population-limit return leaves the paid order in the queue.
    context.eip = image + building_wait;
    notify(image, owner, limit);
}

void preflight(safetyhook::Context& context) noexcept {
    const auto required = static_cast<std::int32_t>(context.ecx);
    if (required <= 1 || static_cast<std::int32_t>(context.eax) >= 0) return;
    const auto owner = read<unsigned>(context.ebp, 8);
    if (owner >= 8) return;
    // Only decline when the native caller can handle or ignore a negative index.
    if (!admits_failure(context.ebp)) return;
    const PreserveThreadState preserve;
    const auto objects = read<std::uintptr_t>(image + objects_global);
    if (objects < 0x10000 || context.edx != objects) return;
    const auto limit = slot_end(image);
    if (!certainly_short(objects, owner, required, limit)) return;

    context.ebx = static_cast<std::uint32_t>(-1);
    context.eip = image + failure_exit;
    notify(image, owner, limit);
}
}

int slot_end(std::uintptr_t base) noexcept {
    constexpr std::uint8_t enter_range[]{0xeb,0x03,0x8b,0x7d,0x08,0x50,0x51,0x68};
    constexpr std::uint8_t allocate[]{0x6a,0x00,0x57,0x8b,0xca,0xe8,0x24,0xcc,0xff,0xff};
    constexpr std::uint8_t next_member[]{0x3b,0x74,0x24,0x2c,0x0f,0x8c,0x60,0xfd,0xff,0xff};
    constexpr std::uint8_t reuse[]{0xf6,0x41,0x08,0x01,0x75,0x2c,0x66,0x83,0x79,0x32,0x00,0x75,0x25,
        0x8b,0x01,0xff,0x50,0x18,0x85,0xc0,0x0f,0x84,0xa6,0x00,0x00,0x00};
    constexpr std::uint8_t subordinate[]{0x8b,0x04,0xb0,0x66,0x83,0xb8,0x8e,0x00,0x00,0x00,0x00,
        0x0f,0x8c,0x8e,0x00,0x00,0x00};
    const auto end = read<int>(base + unit_boundary);
    // Captain and followers must both reach the same live exclusive bound.
    if (end <= 0 || end > 32768 || !intact(base + 0x25e126, enter_range) ||
        !intact(base + 0x25e132, allocate) || !intact(base + 0x25e3be, next_member) ||
        !intact(base + 0x25adbc, reuse) || !intact(base + 0x25addd, subordinate) ||
        read<int>(base + range_push, 1) != end) return 0;
    return end;
}

std::array<HookRequest, 2> carrier_queue_plans() {
    constexpr auto feature = "unit_slot_carrier_queue";
    return {{
        {"carrier slot check before queue consumption", carrier_queue_consume, {0x66,0xff,0x8b,0xa0,0,0,0},
         HookKind::mid_hook, reinterpret_cast<void*>(keep_carrier_order), nullptr, feature, "ronmodbase"},
        {"carrier training retry", carrier_queue_retry, {std::begin(carrier_wait_bytes), std::end(carrier_wait_bytes)},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
    }};
}

std::array<HookRequest, 4> building_queue_plans() {
    constexpr auto feature = "unit_slot_building_queue";
    return {{
        {"building slot check before training", building_train, {0xff,0x75,0x08,0x8b,0xcb},
         HookKind::mid_hook, reinterpret_cast<void*>(keep_building_order), nullptr, feature, "ronmodbase"},
        {"building training wait", building_wait, {std::begin(building_wait_bytes), std::end(building_wait_bytes)},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"building queue completion test", queue_finish_call, {std::begin(queue_finish_bytes), std::end(queue_finish_bytes)},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"library queue completion test", library_finish_call, {std::begin(library_finish_bytes), std::end(library_finish_bytes)},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
    }};
}

std::array<HookRequest, 3> notification_plans() {
    constexpr auto feature = "unit_slot_notifications";
    return {{
        {"unit_slot_allocator_return", allocation_return, {0x8b,0xd8,0x89,0x5c,0x24,0x14}, HookKind::mid_hook,
            reinterpret_cast<void*>(observe_failure), nullptr, feature, "ronmodbase"},
        {"unit_slot_capacity_check", capacity_compare, {std::begin(capacity_check), std::end(capacity_check)},
            HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"unit_slot_capacity_exhausted", exhausted_result, {std::begin(negative_result), std::end(negative_result)},
            HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
    }};
}

void attach_notifications(std::uintptr_t base) noexcept {
    notification_image = base;
    last_notice = {};
}

std::array<HookRequest, 2> plans(std::uintptr_t base) {
    image = base;
    return {{
        {"unit_slot_room", room_site, {0x8b,0x7d,0x08,0x8d,0x4f,0x57}, HookKind::mid_hook,
            reinterpret_cast<void*>(preflight), nullptr, "unit_slot_room", "ronmodbase"},
        {"unit_slot_room_failure", failure_exit, {0x8b,0xc3,0x5f,0x5e,0x5b,0x8b,0xe5,0x5d,0xc2,0x1c,0},
            HookKind::guard, nullptr, nullptr, "unit_slot_room", "ronmodbase", {}, true},
    }};
}
}
