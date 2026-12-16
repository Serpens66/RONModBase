#include <windows.h>

#include "game/ee2024/host_commands.hpp"
#include "game/ee2024/command_framing.hpp"
#include "game/ee2024/command_outbox.hpp"
#include "game/ee2024/group_append.hpp"
#include "game/ee2024/object_lifetimes.hpp"
#include "game/ee2024/selection_orders.hpp"
#include "game/ee2024/selection_orders_service.hpp"
#include "game/ee2024/selection_spell_command.hpp"
#include "game/ee2024/selection_spell_receive.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

extern "C" std::uint32_t __stdcall RoNModBaseReadSelectionOverflowDiagnosticsV1(
    RONModBaseSelectionOverflowDiagnosticsV1* snapshot, std::uint32_t size) noexcept;

using namespace rf::selection_orders;

namespace {
std::uintptr_t base;
int group_calls, command_calls;
int last_captain_count;
int represented;
bool reject_group, reject_command, reject_issue;
bool replace_outbox_on_command;
int stale_index = -1;
constexpr int recipient_count = 129;
constexpr std::uintptr_t game_rva = 0x8061ec;
constexpr std::uintptr_t package_rva = 0xa8ff88;
constexpr std::array<std::uint8_t, 1> halt{0x0c};
std::span<const std::uint8_t> expected_command = halt;

template <class T>
T read(std::uintptr_t address) {
    T value;
    std::memcpy(&value, reinterpret_cast<void*>(address), sizeof(T));
    return value;
}

template <class T>
void write(std::uintptr_t address, const T& value) {
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(T));
}

void require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL %s\n", message);
        std::exit(1);
    }
}

template <class Function>
void install(std::uintptr_t rva, Function callback) {
    std::array<std::uint8_t, 7> code{0xb8, 0, 0, 0, 0, 0xff, 0xe0};
    const auto pointer = reinterpret_cast<std::uintptr_t>(callback);
    std::memcpy(code.data() + 1, &pointer, sizeof(pointer));
    const auto page = (base + rva) & ~static_cast<std::uintptr_t>(0xfff);
    DWORD previous{};
    require(VirtualProtect(reinterpret_cast<void*>(page), 4096, PAGE_READWRITE, &previous) != 0,
            "stub code is writable");
    write(base + rva, code);
    require(VirtualProtect(reinterpret_cast<void*>(page), 4096, PAGE_EXECUTE_READ, &previous) != 0,
            "stub code protection");
    require(FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(base + rva), code.size()) != 0,
            "stub instruction cache");
}

int __fastcall accept(std::uintptr_t manager, void*) {
    require(manager == base + 0xa8ff60, "native acceptance ABI");
    return !reject_issue;
}

int __fastcall add_group(std::uintptr_t package, void*, std::uintptr_t group) {
    require(package == base + package_rva, "native group ABI");
    ++group_calls;
    const auto count = read<int>(group + 0x0c);
    require(count >= 1 && count <= 128 && read<std::uint8_t>(group + 0x4a) == 0, "native group capacity/owner");
    represented += count;
    last_captain_count = count;
    write(base + 0x8ae5fb, static_cast<std::uint8_t>(count));
    write(base + 0x806354, 0);
    write(base + 0x8bfeb0, read<std::int16_t>(group + 0x8cc));
    write(base + 0x8bffb0, std::uint16_t{85});
    write(package + 0x10, static_cast<std::int16_t>(3 + 2 * count));
    write(package + 0x12, std::uint8_t{0xff});
    write(package + 0x214, std::uint32_t{123});
    return !reject_group;
}

int __fastcall add_command(std::uintptr_t package, void*, const std::uint8_t* payload, std::int16_t length) {
    ++command_calls;
    require(package == base + package_rva && length > 0 &&
            static_cast<std::size_t>(length) == expected_command.size() &&
            std::memcmp(payload, expected_command.data(), expected_command.size()) == 0, "native command ABI");
    const auto size = read<std::int16_t>(package + 0x10);
    require((size == 0 || size >= 5) && size + length + 92 <= 512, "metadata room");
    std::memcpy(reinterpret_cast<void*>(package + 0x12 + size), payload, length);
    write(package + 0x10, static_cast<std::int16_t>(size + length));
    if (!size) write(package + 0x214, std::uint32_t{124});
    if (replace_outbox_on_command) {
        write(base + rf::command_outbox::stamp_rva, std::uint32_t{11});
        write(package, std::uint32_t{11});
        write(package + 0x10, std::int16_t{0});
        write(package + 0x214, std::uint32_t{567});
    }
    return !reject_command;
}

struct SentCacheProbe {
    rf::group_append::SentCache next{};
    int calls{};
    int result{};
    bool change{};
    bool close{};
} sent_cache_probe;

int __fastcall model_group_cache(void* package, void*, const void* group) {
    ++sent_cache_probe.calls;
    if (!group) return 0;
    if (sent_cache_probe.change) rf::group_append::write_sent_cache(base, sent_cache_probe.next);
    if (sent_cache_probe.close) {
        write(base + rf::command_outbox::stamp_rva, std::uint32_t{42});
        write(reinterpret_cast<std::uintptr_t>(package), std::uint32_t{42});
    }
    return sent_cache_probe.result;
}

int __fastcall unit_predicate(std::uintptr_t, void*) { return 1; }
int __fastcall captain_predicate(std::uintptr_t unit, void*) { return read<std::int16_t>(unit + 0x8e) < 0; }
bool is_live(const Recipient& member) noexcept { return member.index != stale_index; }

std::optional<Recipient> lookup_target(int owner, int index) noexcept {
    if ((owner != 3 || (index != 200 && index != 202)) && (owner != 0 || index != 203))
        return std::nullopt;
    return Recipient{index, owner, 18, base + index, 7, 1};
}

void array(std::uintptr_t descriptor, int count, std::uintptr_t data) {
    write(descriptor + 4, count);
    write(descriptor + 8, count);
    write(descriptor + 0x10, data);
}

struct Fixture {
    std::array<std::uint8_t, 0x900> game{};
    std::array<std::uint8_t, 0x300> console{};
    std::array<std::uint8_t, 0x200> objects{};
    std::array<std::uint8_t, 0x9f0> group{};
    std::array<std::uintptr_t, recipient_count + 1> object_table{}, unit_table{};
    std::array<std::array<std::uint8_t, 0x32>, recipient_count + 1> object_data{};
    std::array<std::uintptr_t, 60> vtable{};
    std::array<std::uint8_t, 0x20> military_type{}, civilian_type{};
    std::array<std::uint8_t, 0x92> military_unit{}, civilian_unit{};
    std::vector<Recipient> recipients;
    std::uintptr_t package{};
    std::uint32_t frame{};
    Queue queue;

    Fixture() {
        base = reinterpret_cast<std::uintptr_t>(VirtualAlloc(nullptr, 0xb00000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        require(base != 0, "fixture mapped image");
        install(0x540a70, accept);
        install(0x54bb60, add_group);
        install(0x54bae0, add_command);

        package = base + package_rva;
        write(base + game_rva, address(game));
        write(base + 0x806188, address(game));
        write(base + 0x806180, address(game));
        write(base + 0x806210, address(console));
        write(base + 0x80618c, address(objects));
        write(address(game) + 0x558, 1);
        write(address(game) + 0x44 + 0x30, std::uint16_t{1});
        write(address(objects) + 0x15c, recipient_count + 1);
        array(address(objects) + 4, recipient_count + 1, address(object_table));
        array(base + 0x80aeb0, recipient_count + 1, address(unit_table));
        array(base + 0xa8d434, 1, address(group));
        write(address(group) + 0x0c, 1);
        write(address(group) + 0x8cc, std::int16_t{0});
        vtable[0x18 / 4] = reinterpret_cast<std::uintptr_t>(&unit_predicate);
        vtable[0xe8 / 4] = reinterpret_cast<std::uintptr_t>(&captain_predicate);
        write(address(military_unit), address(vtable));
        write(address(civilian_unit), address(vtable));
        write(address(military_unit) + 0x18, address(military_type));
        write(address(civilian_unit) + 0x18, address(civilian_type));
        for (const auto unit : {address(military_unit), address(civilian_unit)}) {
            write(unit + 0x8e, std::int16_t{-1});
            write(unit + 0x90, std::int16_t{-1});
        }
        write(address(civilian_type) + 0x14, 5);
        for (int i = 0; i <= recipient_count; ++i) {
            object_table[i] = address(object_data[i]);
            unit_table[i] = address(military_unit);
            write(object_table[i], address(vtable));
            write(object_table[i] + 8, std::uint8_t{1});
            write(object_table[i] + 0x0a, static_cast<std::int16_t>(i));
            write(object_table[i] + 0x30, static_cast<std::uint16_t>(i));
            if (i != 0)
                recipients.push_back({i, 0, static_cast<std::uint16_t>(i), object_table[i], 0, 1});
        }
    }

    ~Fixture() { VirtualFree(reinterpret_cast<void*>(base), 0, MEM_RELEASE); }

    template <class Array>
    static std::uintptr_t address(Array& data) { return reinterpret_cast<std::uintptr_t>(data.data()); }

    void next_frame() {
        write(address(game) + 0x550, ++frame);
        write(package + 0x10, std::int16_t{0});
    }

    std::optional<Queue::Pending> prepare(std::span<const Recipient> recipients_in,
                                       std::span<const std::uint8_t> payload = halt, TargetLookup lookup = lookup_target) {
        write(package + 0x10, std::int16_t{3});
        return queue.prepare_append(base, package, address(group), payload, recipients_in, 1, lookup);
    }

    void commit(Queue::Pending&& pending, std::span<const std::uint8_t> payload) {
        std::memcpy(reinterpret_cast<void*>(package + 0x15), payload.data(), payload.size());
        write(package + 0x10, static_cast<std::int16_t>(3 + payload.size()));
        queue.commit_append(std::move(pending), true, 1);
    }

    void enqueue(std::span<const Recipient> recipients_in, bool accepted = true, std::uint8_t appended = 0x0c) {
        auto pending = prepare(recipients_in);
        require(pending.has_value(), "valid typed prepare");
        write(package + 0x15, appended);
        write(package + 0x10, std::int16_t{4});
        queue.commit_append(std::move(*pending), accepted, 1);
    }

    DrainResult drain(std::uint64_t generation = 1) { return queue.drain(base, generation, is_live); }
};


void test_append_and_batches(Fixture& f) {
    constexpr std::array<std::uint8_t, 1> hotkey{0x22};
    require(!f.prepare(f.recipients, hotkey), "untyped payload");
    f.enqueue(f.recipients, false);
    f.next_frame();
    require(f.drain() == DrainResult::idle, "rejected original append");
    f.enqueue(f.recipients, true, 0x07);
    f.next_frame();
    require(f.drain() == DrainResult::idle, "mismatched payload");
    f.enqueue(f.recipients);
    require(f.drain() == DrainResult::waiting, "nonempty package priority");
    f.next_frame();
    reject_issue = true;
    require(f.drain() == DrainResult::waiting, "native acceptance gate");
    reject_issue = false;
    require(f.drain() == DrainResult::appended && group_calls == 1 && represented == 128, "first batch");
    write(f.package + 0x10, std::int16_t{0});
    require(f.drain() == DrainResult::waiting, "deduplicated frame");
    f.next_frame();
    require(f.drain() == DrainResult::appended && command_calls == 2 && represented == 129, "second batch");
}

void test_world_and_object_identity(Fixture& f) {
    const auto one = std::span{f.recipients}.first(1);
    f.enqueue(one);
    f.next_frame();
    require(f.drain(2) == DrainResult::discarded && group_calls == 2, "generation switch blocks job");
    f.enqueue(one);
    f.next_frame();
    write(f.object_table[1] + 0x30, std::uint16_t{100});
    require(f.drain() == DrainResult::discarded && group_calls == 2, "UID replacement");
    write(f.object_table[1] + 0x30, std::uint16_t{1});
    f.enqueue(one);
    f.next_frame();
    stale_index = 1;
    require(f.drain() == DrainResult::discarded && group_calls == 2, "generation callback");
    stale_index = -1;
    f.enqueue(one);
    f.next_frame();
    write(Fixture::address(f.game) + 0x821, std::uint8_t{8});
    require(f.drain() == DrainResult::discarded && group_calls == 2, "immediate mode");
    write(Fixture::address(f.game) + 0x821, std::uint8_t{0});
}

void test_rollback(Fixture& f) {
    for (const bool fail_group : {false, true}) {
        const auto one = std::span{f.recipients}.first(1);
        f.enqueue(one);
        f.next_frame();
        auto before_package = read<std::array<std::uint8_t, 536>>(f.package);
        auto before_slots = read<std::array<std::uint8_t, 256>>(base + 0x8bfeb0);
        auto before_uids = read<std::array<std::uint8_t, 256>>(base + 0x8bffb0);
        auto before_owner = read<int>(base + 0x806354);
        auto before_count = read<std::uint8_t>(base + 0x8ae5fb);
        reject_group = fail_group;
        reject_command = !fail_group;
        require(f.drain() == DrainResult::discarded, "failed transaction discarded");
        require(read<decltype(before_package)>(f.package) == before_package &&
            read<decltype(before_slots)>(base + 0x8bfeb0) == before_slots &&
            read<decltype(before_uids)>(base + 0x8bffb0) == before_uids &&
            read<int>(base + 0x806354) == before_owner &&
            read<std::uint8_t>(base + 0x8ae5fb) == before_count, "package and sender cache rollback");
    }
    reject_group = reject_command = false;
    require(command_calls == 3 && group_calls == 4, "failed group skips command");
}

void test_typed_capture_and_capacity(Fixture& f) {
    constexpr std::array<std::uint8_t, 22> move{0x07};
    constexpr std::array<std::uint8_t, 10> patrol{0x0a};
    constexpr std::array<std::uint8_t, 5> stance{0x02};
    constexpr std::array<std::uint8_t, 13> form{0x03, 0xfe, 0xff, 0xff, 0xff};
    constexpr std::array<std::uint8_t, 9> unit_mask{0x20, 0, 0, 0x20, 0, 1};
    const auto one = std::span{f.recipients}.subspan(1, 1);
    require(f.prepare(one, move).has_value() && f.prepare(one, patrol).has_value() &&
        f.prepare(one, stance).has_value() && f.prepare(one, form).has_value() &&
        f.prepare(one, unit_mask).has_value(), "audited opcode lengths and original relative payloads");
    require(!f.prepare(one, std::span{stance}.first(4)), "incorrect typed length");
    auto pending = f.prepare(one);
    require(pending.has_value(), "typed pending before reset");
    f.queue.reset();
    write(f.package + 0x15, halt[0]);
    write(f.package + 0x10, std::int16_t{4});
    f.queue.commit_append(std::move(*pending), true, 1);
    require(f.drain() == DrainResult::idle, "reset invalidates capture");
    pending = f.prepare(one);
    require(pending.has_value(), "typed pending before package stamp change");
    write(f.package + 0x15, halt[0]);
    write(f.package + 0x10, std::int16_t{4});
    write(f.package, std::uint32_t{2});
    f.queue.commit_append(std::move(*pending), true, 1);
    require(f.drain() == DrainResult::idle, "package stamp change invalidates capture");
    for (int order = 0; order < 16; ++order)
        f.enqueue(one);
    require(!f.prepare(one), "bounded queue");
    f.queue.reset();
    require(f.prepare(one).has_value(), "cleared queue can capture again");
}

void test_command_targets(Fixture& f) {
    constexpr std::array<std::uint8_t, 25> launch_patrol{0x0b};
    const auto put_target = [](auto& payload, unsigned offset, int index, int owner) {
        const auto address = reinterpret_cast<std::uintptr_t>(payload.data() + offset);
        write(address, index);
        write(address + 4, owner);
    };
    const auto one = std::span{f.recipients}.first(1);
    require(f.prepare(one, launch_patrol).has_value(), "full 25-byte launch patrol payload");
    std::array<std::uint8_t, 17> attack{0x04};
    put_target(attack, 1, 200, 3);
    require(!f.prepare(one, attack, nullptr), "target lookup is required for an object command");
    put_target(attack, 1, 200, 2);
    require(!f.prepare(one, attack), "matching index with a different owner failed lookup");
    put_target(attack, 1, 200, 3);
    auto swarm = attack;
    swarm[0] = 0x06;
    require(f.prepare(one, swarm).has_value(), "swarm target layout");

    std::array<std::uint8_t, 21> trade{0x11};
    put_target(trade, 1, 200, 3);
    put_target(trade, 9, -1, 3);
    require(f.prepare(one, trade).has_value(), "native trade absent second endpoint");
    put_target(trade, 9, 201, 3);
    require(!f.prepare(one, trade), "second target identity missing");
    put_target(trade, 9, 202, 3);

    const auto enqueue_payload = [&](auto& payload) {
        auto pending = f.prepare(f.recipients, payload);
        require(pending.has_value(), "targeted order capture");
        f.commit(std::move(*pending), payload);
    };

    const auto before = group_calls;
    enqueue_payload(attack);
    f.next_frame();
    stale_index = 200;
    require(f.drain() == DrainResult::discarded && group_calls == before,
            "reused attack target changed no native package state");
    stale_index = -1;
    enqueue_payload(trade);
    expected_command = trade;
    f.next_frame();
    require(f.drain() == DrainResult::appended && group_calls == before + 1,
            "trade with two live endpoints forwarded the first batch");
    f.next_frame();
    stale_index = 202;
    require(f.drain() == DrainResult::discarded && group_calls == before + 1,
            "second target rechecked before the next batch");
    stale_index = -1;
    expected_command = halt;
}

void test_repeat_and_target_policies(Fixture& f) {
    constexpr std::array<std::uint8_t, 5> disband_single{0x15};
    constexpr std::array<std::uint8_t, 5> disband_all{0x15, 1};
    const auto one = std::span{f.recipients}.first(1);
    require(!f.prepare(f.recipients, disband_single), "single disband must stay in the native command");
    auto multi = f.prepare(f.recipients, disband_all);
    require(multi.has_value(), "disband all includes overflow selection");
    f.commit(std::move(*multi), disband_all);
    expected_command = disband_all;
    const auto before = group_calls;
    f.next_frame();
    require(f.drain() == DrainResult::appended && group_calls == before + 1, "disband all first batch");
    f.next_frame();
    require(f.drain() == DrainResult::appended && group_calls == before + 2, "disband all second batch");
    expected_command = halt;

    std::array<std::uint8_t, 17> eject{};
    eject.front() = 0x1a;
    const auto eject_data = reinterpret_cast<std::uintptr_t>(eject.data());
    for (const int offset : {5, 9, 13}) write(eject_data + offset, -1);
    require(f.prepare(one, eject).has_value(), "untargeted eject iterates extra transports");
    write(eject_data + 9, 200);
    require(!f.prepare(one, eject), "targeted eject must stay in the native command");

    std::array<std::uint8_t, 9> gather{0x13};
    const auto gather_data = reinterpret_cast<std::uintptr_t>(gather.data());
    write(gather_data + 1, 200);
    write(gather_data + 5, 3);
    require(!f.prepare(one, gather), "gather treats the next dword as QueuePos, not the owner");
    write(gather_data + 1, 203);
    auto pending = f.prepare(one, gather);
    require(pending.has_value(), "gather uses its primary group's object table");
    f.commit(std::move(*pending), gather);
    f.next_frame();
    stale_index = 203;
    require(f.drain() == DrainResult::discarded && group_calls == before + 2, "recycled gather target");
    stale_index = -1;

    const auto check_targeted = [&](auto payload) {
        const auto address = reinterpret_cast<std::uintptr_t>(payload.data());
        write(address + 1, 200);
        write(address + 5, 3);
        require(f.prepare(one, payload).has_value(), "explicit object target accepted");
        write(address + 5, -1);
        require(!f.prepare(one, payload), "missing required target owner");
    };
    check_targeted(std::array<std::uint8_t, 13>{0x14});
    check_targeted(std::array<std::uint8_t, 25>{0x1c});
    check_targeted(std::array<std::uint8_t, 13>{0x1e});
    check_targeted(std::array<std::uint8_t, 13>{0x1f});
    for (const auto opcode : std::array<std::uint8_t, 3>{0x1b, 0x23, 0x24})
        require(f.prepare(one, std::array<std::uint8_t, 1>{opcode}).has_value(), "validated aircraft/worker opcode");
}

std::optional<Recipient> lookup_build_target(int owner, int index) noexcept {
    if (owner != 0 || (index != 0 && index != 202)) return std::nullopt;
    return Recipient{index, owner, 18, base + 0x10000 + index, 7, 1};
}

void test_build_once(Fixture& f) {
    constexpr int first = 3;
    constexpr int second = 33;
    constexpr auto data = 0x12u;
    std::array<std::uint8_t, 25> build{0x19};
    const auto payload_address = reinterpret_cast<std::uintptr_t>(build.data());
    write(payload_address + 1, 420);
    write(payload_address + 5, 720);
    write(payload_address + 9, 421);
    write(payload_address + 13, 721);
    write(payload_address + 17, 0x1ac);
    write(payload_address + 21, 2);
    const auto recipient = std::span{f.recipients}.first(1);
    const auto enqueue = [&](int offset, bool accepted) {
        write(f.package + 0x10, static_cast<std::int16_t>(offset));
        auto pending = f.queue.prepare_append(base, f.package, Fixture::address(f.group), build, recipient, 1);
        require(pending.has_value(), "original build admission");
        std::memcpy(reinterpret_cast<void*>(f.package + data + offset), build.data(), build.size());
        write(f.package + 0x10, static_cast<std::int16_t>(offset + build.size() + 2));
        f.queue.commit_append(std::move(*pending), accepted, 1);
    };
    constexpr auto stamp_rva = 0xa8ff84u;
    const auto seal = [&](std::uint32_t stamp) {
        write(base + stamp_rva, stamp);
        write(f.package, stamp);
        f.queue.seal_builds(base, f.package, 1);
    };

    enqueue(first, false);
    f.next_frame();
    require(f.drain() == DrainResult::idle, "refused native Build append never creates a future job");

    enqueue(first, true);
    enqueue(second, true);
    seal(1);
    auto echo = read<std::array<std::uint8_t, 536>>(f.package);
    const auto received = Fixture::address(echo);
    auto* const first_payload = echo.data() + data + first;
    auto* const second_payload = echo.data() + data + second;
    const auto begin = [&](const std::uint8_t* payload, std::uint64_t generation = 1) {
        return f.queue.begin_build(base, received, payload, generation);
    };

    f.next_frame();
    require(f.drain() == DrainResult::waiting, "sealed build cannot repeat placement while waiting");
    write(received + 4, 1);
    require(!begin(first_payload), "remote seat cannot acknowledge a local build");
    write(received + 4, 0);
    write(received, std::uint32_t{2});
    require(!begin(first_payload), "unsealed stamp");
    write(received, std::uint32_t{1});
    require(!begin(first_payload, 2) && !begin(build.data()), "old world or foreign memory");
    first_payload[1] ^= 1;
    require(!begin(first_payload), "recognition requires the exact payload");
    first_payload[1] ^= 1;

    const auto failure = begin(first_payload);
    require(failure && !begin(first_payload), "a build scope consumes its own stamped offset once");
    f.queue.end_build(failure);
    const auto success = begin(second_payload);
    require(success && success != failure, "identical command at a different offset can succeed independently");
    f.queue.placed_build(success, 0, 0, 2, 1, lookup_build_target);
    require(f.drain() == DrainResult::waiting, "placement snapshot cannot send before original receive returns");
    f.queue.end_build(success);
    f.queue.finish_build_package(base, received, 1);

    std::array<std::uint8_t, 17> assignment{0x06};
    const auto assignment_address = reinterpret_cast<std::uintptr_t>(assignment.data());
    write(assignment_address + 9, 2);
    write(assignment_address + 13, 6);
    expected_command = assignment;
    const auto group_before = group_calls;
    require(f.drain() == DrainResult::appended && group_calls == group_before + 1, "slot zero gets a BUILD_AT follow-up");
    f.next_frame();
    expected_command = halt;
    require(f.drain() == DrainResult::idle && !begin(second_payload), "completed echo cannot be reused");

    enqueue(first, true);
    seal(2);
    echo = read<decltype(echo)>(f.package);
    f.queue.finish_build_package(base, received, 1);
    f.next_frame();
    require(f.drain() == DrainResult::idle && !begin(first_payload), "finished package expires an unobserved build");

    enqueue(first, true);
    seal(3);
    echo = read<decltype(echo)>(f.package);
    const auto stale_target = begin(first_payload);
    require(stale_target != 0, "valid next build stamp");
    f.queue.placed_build(stale_target, 202, 0, 2, 1, lookup_build_target);
    f.queue.end_build(stale_target);
    stale_index = 202;
    f.next_frame();
    require(f.drain() == DrainResult::discarded && group_calls == group_before + 1,
            "a recycled construction slot does not get the follow-up");
    stale_index = -1;

    enqueue(first, true);
    seal(4);
    echo = read<decltype(echo)>(f.package);
    const auto mismatch = begin(first_payload);
    require(mismatch != 0, "native build result scope was opened");
    f.queue.placed_build(mismatch, 202, 0, 1, 1, lookup_build_target);
    f.queue.end_build(mismatch);
    f.next_frame();
    require(f.drain() == DrainResult::idle, "an unrelated allocation with a different QueuePos is ignored");

    enqueue(first, true);
    seal(5);
    echo = read<decltype(echo)>(f.package);
    const auto abandoned = begin(first_payload);
    require(abandoned != 0, "matched receiver can be interrupted");
    f.queue.placed_build(abandoned, 0, 0, 2, 1, lookup_build_target);
    f.queue.finish_build_package(base, received, 1);
    f.queue.end_build(abandoned);
    f.next_frame();
    require(f.drain() == DrainResult::idle, "finishing a package expires an unfinished receiver scope");

    enqueue(first, true);
    f.next_frame();
    require(f.drain() == DrainResult::discarded && group_calls == group_before + 1,
            "cleared outbox without a native seal expires unsealed work");
}

void test_independent_spell(Fixture& f) {
    constexpr int pack = 0x28b;
    constexpr int arms = 0x294;
    constexpr int ranged = 0x297;
    constexpr int melee = 0x298;
    constexpr int count = 0x2ac;
    constexpr std::uintptr_t spelltypes_rva = 0x8061a8;
    constexpr std::uintptr_t types_list_rva = 0xa85dcc;
    std::array<std::uint8_t, 0x1c> spell_list{};
    std::array<std::uintptr_t, count> spells{}, types{};
    std::array<std::uint8_t, 0x200> pack_type{}, other_type{}, ranged_type{};
    for (const int index : {pack, arms, ranged, melee}) {
        auto& record = index == pack ? pack_type : index == ranged ? ranged_type : other_type;
        write(Fixture::address(record) + 4, index);
        spells[index] = types[index] = Fixture::address(record);
    }
    write(Fixture::address(ranged_type) + 0x1c8, 0x40u);
    array(Fixture::address(spell_list), count, Fixture::address(spells));
    array(base + types_list_rva, count, Fixture::address(types));
    write(base + spelltypes_rva, Fixture::address(spell_list));

    std::array<std::uint8_t, 21> spell{0x17};
    const auto payload = Fixture::address(spell);
    const auto one = std::span{f.recipients}.first(1);
    write(payload + 1, -1);
    write(payload + 5, -1);
    write(payload + 9, ranged);
    require(f.prepare(one, spell).has_value(), "native order interruption flag can coexist with independent casts");
    write(payload + 9, pack);
    require(f.prepare(one, spell).has_value(), "untargeted pack can repeat");

    write(payload + 1, 200);
    require(!f.prepare(one, spell), "mixed negative target fields are never forwarded");
    write(payload + 5, 3);
    require(!f.prepare(one, spell), "unproved explicit target not accepted for an untargeted ability");
    write(payload + 1, -1);
    write(payload + 5, -1);
    write(payload + 13, 420);
    require(!f.prepare(one, spell), "area payload is outside the verified contract");
    write(payload + 13, 0);
    for (const int type : {0x275, 0x284, 0x28a, 0x29a, -1, count}) {
        write(payload + 9, type);
        require(!f.prepare(one, spell), "single-caster and special types retain only the native path");
    }

    write(payload + 9, pack);
    write(Fixture::address(pack_type) + 0x1c8, 0x1000u);
    require(!f.prepare(one, spell), "changed spell with group-cast preference blocked");
    write(Fixture::address(pack_type) + 0x1c8, 2u);
    require(!f.prepare(one, spell), "changed spell requiring an object blocked");
    write(Fixture::address(pack_type) + 0x1c8, 0u);
    write(Fixture::address(spell_list) + 4, pack);
    require(!f.prepare(one, spell), "short spell descriptor");
    write(Fixture::address(spell_list) + 4, count);
    types[pack] = spells[melee];
    require(!f.prepare(one, spell), "same type ID must resolve to the same live record in both tables");
    types[pack] = spells[pack];

    auto pending = f.prepare(f.recipients, spell);
    require(pending.has_value(), "stock independent ability enters the overflow queue");
    f.commit(std::move(*pending), spell);
    expected_command = spell;
    const auto before = group_calls;
    f.next_frame();
    require(f.drain() == DrainResult::appended && group_calls == before + 1, "native per-unit ability forwarded");
    write(Fixture::address(pack_type) + 0x1c8, 8u);
    f.next_frame();
    require(f.drain() == DrainResult::discarded && group_calls == before + 1,
            "a newly targeted definition drops the remaining batches");
    expected_command = halt;
    write(base + spelltypes_rva, std::uintptr_t{0});
}

void test_named_spell_payload() {
    namespace spell = rf::selection_spell_command;
    namespace wire = rf::host_commands;
    spell::NamedCast cast{{32767, 7, 0xffff, 0x104030201ULL}, spell::ObjectIdentity{0, 9, 0x8000, 42},
                         0x275, 123456, -1234};
    std::array<std::uint8_t, 64> packet{};
    const auto length = spell::encode(cast, packet);
    require(length == 41 && packet[0] == wire::opcode && packet[1] == length && packet[2] == 0 &&
            packet[3] == spell::version && packet[4] == spell::kind, "exact named-caster wire header");
    const auto body = std::span{packet}.subspan(wire::header_size, length - wire::header_size);
    require(body[0] == 0xff && body[1] == 0x7f && body[2] == 7 && body[3] == 0xff &&
            body[4] == 0xff && body[9] == 1, "unsigned native UID and wide caster generation, little endian");
    require(spell::decode(body) == cast, "distinct caster and target identity with coordinates");
    require(!spell::decode(body.first(body.size() - 1)), "short caster record");
    require(!spell::decode(std::span{packet}.subspan(wire::header_size, body.size() + 1)), "trailing caster bytes");
    body[2] = 8;
    require(!spell::decode(body), "neutral owner may be a target, never a caster");
    body[2] = 7;

    cast.target.reset();
    require(spell::encode(cast, packet) == length && spell::decode(body) == cast,
            "object-targetless cast round-trips with a canonical absent target");
    body[13] = 1;
    require(!spell::decode(body), "partially filled target with no generation");
    cast.caster.generation = 0;
    require(!spell::encode(cast, packet), "wire generation cannot be unspecified");
    cast.caster.generation = 1;
    require(!spell::encode(cast, std::span{packet}.first(40)), "short named-caster output");
}

void test_receiver_capacity(Fixture& f) {
    auto root = f.military_unit, first = f.military_unit, second = f.military_unit;
    const auto root_addr = Fixture::address(root);
    const auto first_addr = Fixture::address(first);
    const auto second_addr = Fixture::address(second);
    // The last captain costs three receiver slots. Leave its entire chain for the next package.
    write(root_addr + 0x90, std::int16_t{128});
    write(first_addr + 0x8e, std::int16_t{127});
    write(first_addr + 0x90, std::int16_t{129});
    write(second_addr + 0x8e, std::int16_t{128});
    const auto original_units = f.unit_table;
    f.unit_table[127] = root_addr;
    f.unit_table[128] = first_addr;
    f.unit_table[129] = second_addr;

    const auto recipients = std::span{f.recipients}.first(127);
    f.enqueue(recipients);
    const auto before = group_calls;
    f.next_frame();
    require(f.drain() == DrainResult::appended && group_calls == before + 1 && last_captain_count == 126,
            "a follower chain must fit as a whole in the remaining receiver slots");
    f.next_frame();
    require(f.drain() == DrainResult::appended && group_calls == before + 2 && last_captain_count == 1 &&
            read<std::int16_t>(base + 0x8bfeb0) == 127,
            "the first captain that did not fit starts the next package");

    const auto captain = recipients.last(1);
    write(second_addr + 0x90, std::int16_t{128});
    f.enqueue(captain);
    f.next_frame();
    require(f.drain() == DrainResult::discarded && group_calls == before + 2, "cyclic chain discarded");
    write(first_addr + 0x8e, std::int16_t{42});
    f.enqueue(captain);
    f.next_frame();
    require(f.drain() == DrainResult::discarded && group_calls == before + 2, "unrelated follower discarded");
    std::array<std::array<std::uint8_t, 0x92>, recipient_count> oversized{};
    for (int index = 1; index <= recipient_count; ++index) {
        auto& unit = oversized[index - 1];
        unit = f.military_unit;
        f.unit_table[index] = Fixture::address(unit);
        write(f.unit_table[index] + 0x8e, static_cast<std::int16_t>(index == 1 ? -1 : index - 1));
        write(f.unit_table[index] + 0x90, static_cast<std::int16_t>(index == recipient_count ? -1 : index + 1));
    }
    f.enqueue(recipients.first(1));
    f.next_frame();
    require(f.drain() == DrainResult::discarded && group_calls == before + 2, "oversized single chain not truncated");
    f.unit_table = original_units;
}

void test_planned_group_submission(Fixture& f) {
    auto lifetimes = std::make_unique<rf::object_lifetimes::State>();
    lifetimes->begin_new_world();
    std::array<GroupOrderIdentity, 127> identities{};
    for (std::size_t n = 0; n < identities.size(); ++n) {
        const auto slot = static_cast<std::uint16_t>(n + 1);
        require(lifetimes->record(0, slot, slot), "record planned object generation");
        identities[n] = {slot, 0, slot, lifetimes->generation(0, slot, slot)};
    }
    const auto revision = lifetimes->revision();
    const auto session = rf::command_outbox::local_session(base);
    const auto submit = [&](auto members, auto payload, std::optional<GroupOrderIdentity> target = {}) {
        return append_planned_batch(base, session, *lifetimes, revision, members, payload, target);
    };
    constexpr std::array<std::uint8_t, 26> move_near{0x08};
    constexpr std::array<std::uint8_t, 9> board_ship{0x0f, 1};
    const auto all = std::span(identities);
    expected_command = move_near;

    auto captain = f.military_unit, first = f.military_unit, second = f.military_unit;
    const auto previous_units = f.unit_table;
    f.unit_table[127] = Fixture::address(captain);
    f.unit_table[128] = Fixture::address(first);
    f.unit_table[129] = Fixture::address(second);
    write(f.unit_table[127] + 0x90, std::int16_t{128});
    write(f.unit_table[128] + 0x8e, std::int16_t{127});
    write(f.unit_table[128] + 0x90, std::int16_t{129});
    write(f.unit_table[129] + 0x8e, std::int16_t{128});

    f.next_frame();
    reject_command = true;
    const auto previous_bytes = read<std::array<std::uint8_t, 536>>(f.package);
    const auto previous_slots = read<std::array<std::int16_t, 128>>(base + 0x8bfeb0);
    const auto retry = submit(all, std::span(move_near));
    require(retry.result == GroupOrderResult::waiting && !retry.consumed &&
            read<std::array<std::uint8_t, 536>>(f.package) == previous_bytes &&
            read<std::array<std::int16_t, 128>>(base + 0x8bfeb0) == previous_slots,
        "an unaccepted planned packet and cache must roll back without consuming any members");
    reject_command = false;
    const auto first_part = submit(all, std::span(move_near));
    require(first_part.result == GroupOrderResult::appended && first_part.consumed == 126 &&
        last_captain_count == 126, "the three-slot captain must remain outside the first planned packet");
    const auto busy = submit(all.last(1), std::span(move_near));
    require(busy.result == GroupOrderResult::waiting && !busy.consumed, "a queued packet has priority");

    f.next_frame();
    const auto last_part = submit(all.last(1), std::span(move_near));
    require(last_part.result == GroupOrderResult::appended && last_part.consumed == 1 &&
        last_captain_count == 1 && read<std::int16_t>(base + 0x8bfeb0) == 127,
        "a fresh packet must issue the full remaining captain");
    f.unit_table = previous_units;

    f.next_frame();
    require(lifetimes->record(0, 1, 1), "record slot reuse with identical native UID");
    const auto before = group_calls;
    const auto stale_target = submit(all.last(1), std::span(board_ship), identities.front());
    require(stale_target.result == GroupOrderResult::refused && !stale_target.consumed &&
        group_calls == before, "same UID in a new generation must not pass target validation");
    const auto stale_recipient = submit(all.first(1), std::span(move_near));
    require(stale_recipient.result == GroupOrderResult::skipped && stale_recipient.consumed == 1 &&
        group_calls == before, "a recycled recipient is consumed without native side effects");

    const GroupOrderIdentity new_target{1, 0, 1, lifetimes->generation(0, 1, 1)};
    expected_command = board_ship;
    const auto sent_boat = submit(all.last(1), std::span(board_ship), new_target);
    require(sent_boat.result == GroupOrderResult::appended && sent_boat.consumed == 1,
        "BoardShip must use the current target in the issuing owner's table");

    f.next_frame();
    lifetimes->begin_new_world();
    require(submit(all, std::span(move_near)).result == GroupOrderResult::closed,
        "a new world must invalidate planned group submission");
    expected_command = halt;
}

void test_military_preference(Fixture& f) {
    const auto first_two = std::span{f.recipients}.first(2);
    f.unit_table[1] = Fixture::address(f.civilian_unit);
    f.enqueue(first_two);
    f.next_frame();
    require(f.drain() == DrainResult::appended && read<std::uint8_t>(base + 0x8ae5fb) == 1 &&
        read<std::int16_t>(base + 0x8bfeb0) == 2, "W48 excludes civilian");
    f.unit_table[0] = Fixture::address(f.civilian_unit);
    f.enqueue(first_two);
    f.next_frame();
    require(f.drain() == DrainResult::appended && read<std::uint8_t>(base + 0x8ae5fb) == 2 &&
        read<std::int16_t>(base + 0x8bfeb0) == 1, "civilian-only stock permits both");
}

namespace spell = rf::selection_spell_command;
constexpr int cast_seat = 5;
constexpr unsigned ignore_flag = 0x8c02f8;
constexpr unsigned ignore_list = 0xad6570;
constexpr unsigned kill_entry = 0x314110;
std::array<std::uintptr_t, 5> group_vtable{};
std::uintptr_t received_caster;
int cast_actions;

std::uintptr_t __fastcall construct_group(std::uintptr_t group, void*, int virtual_base) {
    require(virtual_base == 1 && read<int>(group + 0x0c) == 0, "native temporary group constructor ABI");
    write(group, Fixture::address(group_vtable));
    write(group + 4, -1);
    return group;
}

void __fastcall kill_in_group(std::uintptr_t group, void*, int index, int owner, int followers, int force) {
    require(index == 1 && owner == 0 && followers == 0 && force == 0, "native scenario filter ABI");
    // The audited native Kill visit from captain 1 reaches the sole member, follower 2.
    write(group + 0x0c, 0);
}

void __fastcall cast_from_group(std::uintptr_t group, void*, int type, int target, int owner, int x, int y) {
    require(read<int>(group + 4) == -1 && read<int>(group + 0x0c) == 1 &&
        read<std::uint8_t>(group + 0x49) == 0 && read<std::uint8_t>(group + 0x4a) == 0 &&
        read<std::int16_t>(group + 0x8cc) == 2, "native spell sees exactly the named follower");
    require(type == 0x275 && target == 1 && owner == 0 && x == -23 && y == 200, "native spell target and coordinates ABI");
    require(read<std::uint8_t>(received_caster + 0xb6) == cast_seat && read<std::int16_t>(received_caster + 0x80) == 47,
        "authorized seat is stamped without replacing the follower's group link");
    ++cast_actions;
}

void test_named_spell_receive(Fixture& f) {
    namespace receive = rf::selection_spell_receive;
    const auto previous_objects = f.object_table;
    const auto previous_units = f.unit_table;
    install(0x3140c0, construct_group);
    install(kill_entry, kill_in_group);
    install(0x2fe1a0, cast_from_group);
    group_vtable[4] = base + kill_entry;
    const auto seat_flags = Fixture::address(f.game) + 0x44 + 0x8c * cast_seat + 0x30;
    write(seat_flags, std::uint16_t{1});

    std::array<std::uint8_t, 0xbc> caster{}, captain{};
    received_caster = Fixture::address(caster);
    const auto captain_address = Fixture::address(captain);
    const auto set_unit = [&](std::uintptr_t unit, std::int16_t slot, std::uint16_t uid) {
        write(unit, Fixture::address(f.vtable));
        write(unit + 8, std::uint8_t{1});
        write(unit + 0x0a, slot);
        write(unit + 0x30, uid);
        write(unit + 0xb6, std::uint8_t{7});
        f.object_table[slot] = unit;
        f.unit_table[slot] = unit;
    };
    set_unit(received_caster, 2, 0xffff);
    set_unit(captain_address, 1, 0x8000);
    write(received_caster + 0x80, std::int16_t{47});
    write(received_caster + 0x8e, std::int16_t{1});
    write(captain_address + 0x90, std::int16_t{2});

    const auto admit = +[](std::uintptr_t, const spell::NamedCast& cast) noexcept {
        return cast.spell == 0x275 && cast.target.has_value();
    };
    const auto lifetimes = std::make_unique<rf::object_lifetimes::State>();
    lifetimes->begin_new_world();
    require(lifetimes->record(0, 2, 0xffff) && lifetimes->record(0, 1, 0x8000), "named cast initial lifetime tracking");
    spell::NamedCast cast{{2, 0, 0xffff, 1}, spell::ObjectIdentity{1, 0, 0x8000, 1}, 0x275, -23, 200};
    const auto send = [&](const spell::NamedCast& requested, int seat = cast_seat) {
        std::array<std::uint8_t, 64> wire{};
        const auto size = spell::encode(requested, wire);
        require(size > rf::host_commands::header_size, "named cast encoding");
        return receive::receive(base, {33, seat}, std::span{wire}.first(size).subspan(rf::host_commands::header_size),
                                admit, *lifetimes);
    };
    auto other_lifetime = cast;
    ++other_lifetime.caster.generation;
    require(send(other_lifetime) && read<std::uint8_t>(received_caster + 0xb6) == 7, "wrapped caster UID does not reuse lifetime");
    other_lifetime = cast;
    ++other_lifetime.target->generation;
    require(send(other_lifetime) && send(cast, 6), "retired target and inactive seat are consumed");
    write(seat_flags + 3, std::uint8_t{1});
    require(send(cast), "seat belonging to another owner cannot cast");
    write(seat_flags + 3, std::uint8_t{0});
    std::array ignored{1};
    array(base + ignore_list, 1, Fixture::address(ignored));
    write(base + ignore_flag, 1);
    require(send(cast) && cast_actions == 0 && read<std::uint8_t>(received_caster + 0xb6) == 7,
        "ignored captain prevents the follower cast before stamping a seat");
    write(base + ignore_flag, 0);
    require(send(cast) && cast_actions == 1 && read<std::uint8_t>(captain_address + 0xb6) == 7,
        "only the named follower acts when the scenario permits it");
    require(!receive::receive(base, {33, cast_seat}, {}, admit, *lifetimes), "malformed named cast is rejected by the handler");
    f.object_table = previous_objects;
    f.unit_table = previous_units;
}

void test_object_checkpoint() {
    const auto peer_a = std::make_unique<rf::object_lifetimes::State>();
    const auto peer_b = std::make_unique<rf::object_lifetimes::State>();
    require(!peer_a->record(0, 1, 0xfffe) && peer_a->snapshot_size() == 0,
            "no lifetime record before world admission");
    peer_a->begin_new_world();
    require(!peer_a->record(10, 0, 0) && !peer_a->record(0, 32768, 0) &&
            peer_a->record(0, 0, 0xffff) && peer_a->record(9, 32767, 0), "checkpoint key boundaries");
    for (unsigned uid = 0; uid <= 0xffff; ++uid)
        require(peer_a->record(0, 0, static_cast<std::uint16_t>(uid)), "observe complete native UID cycle");
    require(peer_a->generation(0, 0, 0xffff) == 65537 && peer_a->generation(0, 0, 0xfffe) == 0,
            "exact native owner/slot/UID repetition retains a distinct lifetime");

    std::vector<std::uint8_t> snapshot(peer_a->snapshot_size());
    require(peer_a->write_snapshot(snapshot) == snapshot.size() && peer_b->restore_snapshot(snapshot) &&
            peer_b->generation(0, 0, 0xffff) == 65537 && peer_b->generation(9, 32767, 0) == 1,
            "a peer restored from the same checkpoint can resolve both live generation tokens");
    require(peer_a->record(0, 0, 0) && peer_b->record(0, 0, 0) &&
            peer_a->generation(0, 0, 0) == 65538 && peer_b->generation(0, 0, 0) == 65538,
            "subsequent slot reuse agrees after loading");

    auto invalid = snapshot;
    constexpr std::size_t key_size = sizeof(std::uint32_t);
    constexpr std::size_t section_header = 8;
    constexpr std::size_t first_entry_size = 14;
    std::memcpy(invalid.data() + section_header + first_entry_size, invalid.data() + section_header, key_size);
    require(!peer_b->restore_snapshot(invalid) &&
            !peer_b->restore_snapshot(std::span{snapshot}.first(snapshot.size() - 1)) &&
            peer_b->generation(0, 0, 0) == 65538, "duplicate or truncated data leaves the loaded world unchanged");
    peer_b->invalidate();
    require(peer_b->generation(0, 0, 0) == 0 && !peer_b->record(0, 0, 0), "detached checkpoints issue no tokens");
    peer_b->begin_new_world();
    require(peer_b->generation(9, 32767, 0) == 0 && peer_b->record(0, 0, 0) && peer_b->generation(0, 0, 0) == 1,
            "fresh admitted worlds start with an empty ledger");
}

void test_replay_command_framing() {
    namespace framing = rf::command_framing;
    namespace host = rf::host_commands;
    const auto never_execute = +[](const host::Context&, std::span<const std::uint8_t>) noexcept -> bool {
        std::abort();
    };
    const auto check_shape = +[](std::span<const std::uint8_t> body) noexcept {
        return spell::decode(body).has_value();
    };
    const std::array installed{host::Registration{spell::kind, spell::version, never_execute, check_shape}};
    const std::array allowed{host::Schema{spell::kind, spell::version}};
    const spell::NamedCast cast{{5, 0, 0xffff, 1}, std::nullopt, 0x28b, 0, 0};
    std::array<std::uint8_t, 64> encoded{};
    const auto size = spell::encode(cast, encoded);
    require(size > host::header_size, "named caster fixture encoded");
    const auto command = std::span{encoded}.first(size);
    using Encoding = framing::Encoding;
    using Padding = framing::Padding;
    const framing::PacketFormat plain{Encoding::plaintext, Padding::none, 0};

    const std::array<std::uint8_t, 5> group{0, 1, 0, 3, 0};
    const std::array<std::uint8_t, 14> spline{0x33, 0, 0, 0, 1, 0};
    std::array<std::uint8_t, 21> chat{0x44};
    chat[13] = 1;
    chat[17] = 'a';
    std::array<std::uint8_t, 53> rename{0x4b};
    rename[9] = 'a';
    std::array<std::uint8_t, 512> oversized{0x4e};
    require(framing::stock_record_size(group) == group.size() &&
            framing::stock_record_size(spline) == spline.size() &&
            framing::stock_record_size(chat) == chat.size() &&
            framing::stock_record_size(rename) == rename.size() && !framing::stock_record_size(oversized),
            "variable native lengths and oversized native console record");
    auto invalid_group = group;
    invalid_group[1] = 129;
    chat[19] = 'b';
    require(!framing::stock_record_size(invalid_group) && !framing::stock_record_size(std::span{spline}.first(13)) &&
            !framing::stock_record_size(chat), "invalid count, truncated spline or unterminated chat frame");
    chat[13] = 0xff;
    chat[14] = 0xff;
    chat[15] = 0xff;
    chat[16] = 0xff;
    require(!framing::stock_record_size(chat), "oversized native chat count cannot wrap record length");

    require(framing::validate_packet(command, plain, installed, allowed) &&
            !framing::validate_packet(command, plain, installed, {}) &&
            !framing::validate_packet(command, plain, {}, allowed), "replay declaration and installed decoder both required");
    const std::array without_validator{host::Registration{spell::kind, spell::version, never_execute}};
    require(!framing::validate_packet(command, plain, without_validator, allowed), "opaque replay body cannot be approved by executing it");
    auto invalid_command = encoded;
    invalid_command[host::header_size + 2] = 99;
    require(!framing::validate_packet(std::span{invalid_command}.first(size), plain, installed, allowed),
            "valid host envelope with a malformed caster body");

    std::vector<std::uint8_t> vanilla_packet{0x0c, host::opcode};
    vanilla_packet.insert(vanilla_packet.end(), command.begin(), command.end());
    vanilla_packet.insert(vanilla_packet.end(), {0x0c, host::opcode});
    require(framing::validate_packet(vanilla_packet, {Encoding::plaintext, Padding::vanilla, 0}, installed, allowed) &&
            !framing::validate_packet(vanilla_packet, {Encoding::plaintext, Padding::mixed_multiply_high, 0}, installed, allowed),
            "stock seed zero requires its original first and third padding byte");
    vanilla_packet.erase(vanilla_packet.begin() + 1);
    require(framing::validate_packet(vanilla_packet, {Encoding::plaintext, Padding::mixed_multiply_high, 0}, installed, allowed),
            "mixed RNG mapping consumes a different proven padding sequence");
    vanilla_packet.pop_back();
    require(!framing::validate_packet(vanilla_packet, {Encoding::plaintext, Padding::mixed_multiply_high, 0}, installed, allowed),
            "missing native padding after final replay command");

    constexpr std::uint32_t network_seed = 0x00010200;
    std::vector<std::uint8_t> network(command.begin(), command.end());
    network.insert(network.end(), {host::opcode, 0x0c});
    for (std::size_t i = 0; i + 1 < network.size(); i += 2) {
        network[i] ^= 0x02;
        network[i + 1] ^= 0x01;
    }
    require(network.size() % 2 == 1 && network.back() == 0x0c &&
            framing::validate_packet(network, {Encoding::network_words, Padding::mixed_multiply_high, network_seed}, installed, allowed) &&
            !framing::validate_packet(network, {Encoding::plaintext, Padding::mixed_multiply_high, network_seed}, installed, allowed),
            "network replay framing uses protected complete words and preserves the odd byte");
    const std::array<std::uint8_t, 4> drop{0x50, 1, 2, 0xff};
    require(framing::validate_packet(drop, {Encoding::network_recording, Padding::mixed_multiply_high, network_seed}, {}, {}) &&
            !framing::validate_packet(drop, {Encoding::network_words, Padding::mixed_multiply_high, network_seed}, {}, {}),
            "recorded drop uses the native unencoded short record exception");
}

void test_explicit_host_command_outbox(Fixture& fixture) {
    using namespace rf::command_outbox;
    constexpr std::array<std::uint8_t, 4> body{1, 2, 3, 4};
    std::array<std::uint8_t, rf::host_commands::header_size + body.size()> payload{};
    require(rf::host_commands::encode(1, 1, body, payload) == payload.size(), "write an explicit host record");

    fixture.next_frame();
    const auto groups = group_calls;
    const auto commands = command_calls;
    expected_command = payload;
    const auto open = [] { return true; };
    require(append_host_record(base, halt, open) == AppendResult::rejected &&
            append_host_record(base, std::span(payload).first(payload.size() - 1), open) == AppendResult::rejected,
            "refuse a stock opcode or truncated host record");

    std::array<std::uint8_t, 419> large{};
    const auto body_size = large.size() - rf::host_commands::header_size;
    const std::vector<std::uint8_t> large_body(body_size);
    require(rf::host_commands::encode(1, 1, large_body, large) == large.size() &&
            append_host_record(base, large, open) == AppendResult::rejected,
            "reserve 92 bytes for turn metadata and two for the command padding");

    write(fixture.package + 0x10, std::int16_t{1});
    require(append_host_record(base, payload, open) == AppendResult::waiting && command_calls == commands,
            "an occupied outbox retains priority");
    fixture.next_frame();
    require(append_host_record(base, payload, [] { return false; }) == AppendResult::waiting &&
            command_calls == commands, "a closed session reaches neither native append");

    const auto before = read<std::array<std::uint8_t, 536>>(fixture.package);
    const auto previous_group = read<std::uint8_t>(base + 0x8ae5fb);
    const auto previous_uid = read<std::uint16_t>(base + 0x8bffb0);
    reject_command = true;
    require(append_host_record(base, payload, open) == AppendResult::rejected && command_calls == commands + 1 &&
            read<std::array<std::uint8_t, 536>>(fixture.package) == before,
            "a rejected partial append restores the entire current packet including padding state");

    reject_command = false;
    require(append_host_record(base, payload, open) == AppendResult::appended && group_calls == groups &&
            command_calls == commands + 2 && read<decltype(payload)>(fixture.package + 0x12) == payload &&
            read<std::uint8_t>(base + 0x8ae5fb) == previous_group &&
            read<std::uint16_t>(base + 0x8bffb0) == previous_uid,
            "append the record without invoking AddGroup or rewriting the group cache");

    fixture.next_frame();
    write(base + stamp_rva, std::uint32_t{10});
    write(fixture.package, std::uint32_t{10});
    replace_outbox_on_command = true;
    reject_command = true;
    require(append_host_record(base, payload, open) == AppendResult::closed &&
            read<std::uint32_t>(fixture.package) == 11 && read<std::uint32_t>(fixture.package + 0x214) == 567,
            "never roll back a replacement outbox after the native call");
    replace_outbox_on_command = false;
    reject_command = false;
    expected_command = halt;
}

std::uint32_t __stdcall validate_queued_command(void*, const std::uint8_t* bytes, std::uint32_t length) {
    return length == 1 && bytes[0] >= 42 && bytes[0] <= 44;
}

std::uint32_t __stdcall execute_queued_command(void*, std::uint32_t, std::int32_t, std::int32_t,
    const std::uint8_t*, std::uint32_t) {
    require(false, "The outbox cannot execute a simulation command locally");
    return 0;
}

int __fastcall finish_native_turn(std::uintptr_t incoming_ecx, void*) {
    require(incoming_ecx == 0x1234, "The turn hook preserves native ECX");
    return 17;
}

void test_registered_command_sender(Fixture& fixture) {
    namespace host = rf::host_commands;
    constexpr std::uint8_t kind = 0x73;
    constexpr std::uint8_t version = 1;
    constexpr std::uintptr_t token = (kind << 8) | version;
    const RONModBaseSimulationCommandV1 registered{sizeof(registered), kind, version,
        validate_queued_command, execute_queued_command, nullptr};
    const std::array registrations{host::Registration{kind, version, nullptr, nullptr, {}, false, registered, true}};
    host::plans(base, registrations);
    const auto queue = [&](std::uint8_t byte) { return host::queue_from_plugin(token, &byte, 1); };
    install(0x53ef10, finish_native_turn);
    const auto turn_plans = rf::selection_orders_service::turn_plans(base);
    const auto turn = [&] {
        using TurnHook = int (__fastcall *)(std::uintptr_t, void*);
        for (const auto& plan : turn_plans) {
            require(plan.replacement.size() == 5 && plan.replacement.front() == 0xe8,
                    "The native turn call is replaced by a relative call");
            std::int32_t displacement{};
            std::memcpy(&displacement, plan.replacement.data() + 1, sizeof(displacement));
            const auto hook = reinterpret_cast<TurnHook>(base + plan.rva + 5 + displacement);
            require(hook(0x1234, nullptr) == 17, "The hook returns the native turn result");
        }
    };
    auto& objects = rf::object_lifetimes::live_state();
    objects.begin_new_world();
    host::enable_live_plugin_commands(true);
    fixture.next_frame();
    const auto commands = command_calls;
    const auto groups = group_calls;
    require(queue(42) == RONMODBASE_SIMULATION_SEND_UNAVAILABLE, "Only the established game thread can queue commands");
    turn();
    require(queue(41) == RONMODBASE_SIMULATION_SEND_INVALID && queue(42) == RONMODBASE_SIMULATION_SEND_QUEUED &&
            command_calls == commands, "The claimant's validator runs before a copy and submission is deferred");

    constexpr std::array<std::uint8_t, 1> body{42};
    std::array<std::uint8_t, 6> record{};
    require(host::encode(kind, version, body, record) == record.size(), "Encode the expected registered record");
    expected_command = record;
    write(fixture.package + 0x10, std::int16_t{1});
    turn();
    require(command_calls == commands, "A previously occupied native package waits without discarding the command");
    fixture.next_frame();
    reject_issue = true;
    turn();
    require(command_calls == commands, "A native issue refusal waits");
    reject_issue = false;
    turn();
    require(command_calls == commands + 1 && group_calls == groups &&
            read<std::int16_t>(fixture.package + 0x10) == static_cast<std::int16_t>(record.size()),
            "Use the normal native append at the next eligible boundary without changing the group");

    for (unsigned i = 0; i < 16; ++i)
        require(queue(42) == RONMODBASE_SIMULATION_SEND_QUEUED, "The bounded FIFO accepts up to sixteen requests");
    require(queue(42) == RONMODBASE_SIMULATION_SEND_FULL, "Capacity failure does not overwrite the queue");
    write(fixture.package + 0x10, std::int16_t{0});
    turn();
    require(command_calls == commands + 1, "The same simulation frame cannot send a second record");
    objects.begin_new_world(); // Same mapped addresses, new audited world revision.
    fixture.next_frame();
    turn();
    require(command_calls == commands + 1 && queue(42) == RONMODBASE_SIMULATION_SEND_QUEUED,
            "An old-world FIFO is discarded and fresh commands are accepted");

    write(Fixture::address(fixture.game) + 0x821, std::uint8_t{8});
    turn();
    require(command_calls == commands + 1 && queue(42) == RONMODBASE_SIMULATION_SEND_UNAVAILABLE,
            "Do not enter the native immediate or editor path");
    write(Fixture::address(fixture.game) + 0x821, std::uint8_t{0});
    require(queue(42) == RONMODBASE_SIMULATION_SEND_QUEUED, "Resume after the editor check");
    write(Fixture::address(fixture.game) + 0x820, std::uint8_t{4});
    turn();
    require(command_calls == commands + 1 && queue(42) == RONMODBASE_SIMULATION_SEND_UNAVAILABLE,
            "An unconfirmed multiplayer session cannot enqueue or drain");
    write(Fixture::address(fixture.game) + 0x820, std::uint8_t{0});
    host::enable_live_plugin_commands(false);
    host::enable_live_plugin_commands(true);
    fixture.next_frame();
    turn();

    constexpr unsigned batch_length = 140;
    std::array<std::uint8_t, batch_length> fragments{};
    std::array<host::CommandBody, batch_length> bodies{};
    for (unsigned index = 0; index < batch_length; ++index) {
        fragments[index] = static_cast<std::uint8_t>(42 + index % 2);
        bodies[index] = std::span(&fragments[index], 1);
    }
    const auto normal_byte = fragments.back();
    const auto before_batch = command_calls;
    fragments.back() = 41;
    require(host::queue_batch_from_plugin(token, bodies) == RONMODBASE_SIMULATION_SEND_INVALID,
            "An invalid final body rejects the whole submission");
    fixture.next_frame();
    turn();
    require(command_calls == before_batch, "Failed validation must not publish the prefix of a batch");
    fragments.back() = normal_byte;

    require(host::queue_batch_from_plugin(token, bodies) == RONMODBASE_SIMULATION_SEND_QUEUED &&
            queue(44) == RONMODBASE_SIMULATION_SEND_QUEUED,
            "A full logical command takes one FIFO entry ahead of the following command");
    fragments.fill(41); // A queued batch owns its encoded bytes.
    std::array<std::uint8_t, 1> next_body{};
    for (unsigned index = 0; index <= batch_length; ++index) {
        next_body[0] = static_cast<std::uint8_t>(index == batch_length ? 44 : 42 + index % 2);
        require(host::encode(kind, version, next_body, record) == record.size(), "Encode the next native record");
        expected_command = record;
        fixture.next_frame();
        turn();
        require(command_calls == before_batch + static_cast<int>(index + 1),
                "Each eligible frame sends exactly one record, in submission order");
    }

    fragments[0] = 42;
    fragments[1] = 43;
    fragments[2] = 42;
    const auto before_rejection = command_calls;
    require(host::queue_batch_from_plugin(token, std::span(bodies).first(3)) == RONMODBASE_SIMULATION_SEND_QUEUED &&
            queue(44) == RONMODBASE_SIMULATION_SEND_QUEUED, "Stage a batch ahead of an independent request");
    for (const auto byte : {42, 43, 44}) {
        next_body[0] = static_cast<std::uint8_t>(byte);
        require(host::encode(kind, version, next_body, record) == record.size(), "Encode the rejection case");
        expected_command = record;
        fixture.next_frame();
        reject_command = byte == 43;
        turn();
    }
    reject_command = false;
    require(command_calls == before_rejection + 3, "A rejected append discards the batch tail and keeps later requests");

    host::enable_live_plugin_commands(false);
    objects.invalidate();
    expected_command = halt;
}

struct NativeGroupTurnProbe {
    RONModBaseNativeOrderIdentityV1 id{};
    RONModBaseNativeGroupOrderTurnV1 last{};
    const NativeGroupTurnProbe* earlier{};
    unsigned calls{};
    std::uint32_t result{}, consumed{};
};

constexpr std::array<std::uint8_t, 10> attack_ground{0x09};
std::uintptr_t approved_native_group_game{};

std::uint32_t __stdcall approved_native_group(std::uintptr_t game, char* output, std::uint32_t size) noexcept {
    if (game != approved_native_group_game || size != rf::multiplayer_fingerprint::simulation_digest_size) return 0;
    std::memset(output, 'a', size);
    return 1;
}

void __stdcall receive_native_group_turn(void* context, const RONModBaseNativeGroupOrderTurnV1* turn) {
    auto& p = *static_cast<NativeGroupTurnProbe*>(context);
    ++p.calls;
    p.last = *turn;
    require(turn->size == sizeof(*turn) && turn->owner == p.id.owner && turn->world_revision != 0,
        "Expected local actor and lifetime in native order event");
    if (p.earlier) {
        std::uint32_t stale_consumed = 99;
        require(turn->submit(p.earlier->last.token, &p.id, 1, attack_ground.data(), attack_ground.size(),
                    nullptr, &stale_consumed) == RONMODBASE_NATIVE_GROUP_ORDER_CLOSED && !stale_consumed,
            "An earlier listener's token cannot submit in another listener");
    }
    p.result = turn->submit(turn->token, &p.id, 1, attack_ground.data(), attack_ground.size(), nullptr, &p.consumed);
}

void test_native_group_order_turn(Fixture& fixture) {
    namespace host = rf::host_commands;
    namespace service = rf::selection_orders_service;
    auto& lifetimes = rf::object_lifetimes::live_state();
    lifetimes.begin_new_world();
    require(lifetimes.record(0, 1, 1), "Establish a native group recipient");
    NativeGroupTurnProbe first{{0, 1, 1, 0, lifetimes.generation(0, 1, 1)}};
    NativeGroupTurnProbe second{first.id, {}, &first};
    service::Dispatch dispatch;
    dispatch.add({sizeof(RONModBaseNativeGroupOrderListenerV1), receive_native_group_turn, &first});
    dispatch.add({sizeof(RONModBaseNativeGroupOrderListenerV1), receive_native_group_turn, &second});
    dispatch.attach();
    const auto turn_plans = service::turn_plans(base);
    const auto turn = [&](std::size_t n) {
        const auto& plan = turn_plans[n];
        std::int32_t displacement{};
        std::memcpy(&displacement, plan.replacement.data() + 1, sizeof(displacement));
        using TurnHook = int (__fastcall *)(std::uintptr_t, void*);
        const auto invoke = reinterpret_cast<TurnHook>(base + plan.rva + 5 + displacement);
        require(invoke(0x1234, nullptr) == 17, "The native group dispatch must preserve the turn result");
    };

    expected_command = attack_ground;
    const auto before = command_calls;
    fixture.next_frame();
    write(fixture.package + 0x10, std::int16_t{3});
    turn(0);
    require(first.calls == 1 && second.calls == 1 && first.result == RONMODBASE_NATIVE_GROUP_ORDER_WAITING &&
        second.result == RONMODBASE_NATIVE_GROUP_ORDER_WAITING && command_calls == before,
        "An occupied package must be observed without disrupting existing orders");
    write(fixture.package + 0x10, std::int16_t{0});
    turn(1);
    require(first.calls == 1 && command_calls == before, "Both turn sites share the same frame gate");
    fixture.next_frame();
    turn(1);
    require(first.calls == 2 && second.calls == 2 && first.result == RONMODBASE_NATIVE_GROUP_ORDER_APPENDED &&
        first.consumed == 1 && second.result == RONMODBASE_NATIVE_GROUP_ORDER_WAITING && command_calls == before + 1,
        "Only one native group may append between the existing outboxes and native turn");
    std::uint32_t consumed = 99;
    require(first.last.submit(first.last.token, &first.id, 1, attack_ground.data(), attack_ground.size(),
                nullptr, &consumed) == RONMODBASE_NATIVE_GROUP_ORDER_CLOSED && !consumed,
        "A retained sender cannot append outside its callback");

    const auto game = Fixture::address(fixture.game);
    fixture.next_frame();
    host::begin_replay({});
    turn(0);
    host::end_replay();
    write(game + 0x820, std::uint8_t{0x10});
    turn(0);
    write(game + 0x820, std::uint8_t{4});
    host::bind_network_simulation(nullptr);
    turn(0);
    require(first.calls == 2 && command_calls == before + 1, "Playback and unapproved multiplayer have no native sender");

    approved_native_group_game = game;
    host::bind_network_simulation(approved_native_group);
    turn(0);
    require(first.calls == 3 && first.result == RONMODBASE_NATIVE_GROUP_ORDER_APPENDED &&
        command_calls == before + 2, "The established multiplayer fingerprint admits the group sender");
    host::bind_network_simulation(nullptr);
    write(game + 0x820, std::uint8_t{0});
    lifetimes.invalidate();
    expected_command = halt;
}

struct CaptureProbe {
    bool armed{}, consume{};
    unsigned offers{};
    std::uint32_t count{};
    RONModBaseNativeOrderIdentityV1 recipient{};
    std::optional<RONModBaseNativeOrderIdentityV1> target;
};

std::uint32_t __stdcall capture_armed(void* context) {
    return static_cast<CaptureProbe*>(context)->armed;
}

std::uint32_t __stdcall observe_capture(void* context, const RONModBaseNativeGroupOrderCaptureV1* event) {
    auto& p = *static_cast<CaptureProbe*>(context);
    ++p.offers;
    require(event->size == sizeof(*event) && event->owner == 0 && event->world_revision && event->count,
        "Expected local capture and tracked recipients");
    p.count = event->count;
    p.recipient = event->recipients[0];
    p.target = event->target ? std::optional(*event->target) : std::nullopt;
    return p.consume ? RONMODBASE_NATIVE_GROUP_CAPTURE_CONSUME : RONMODBASE_NATIVE_GROUP_CAPTURE_PASS;
}

__declspec(naked) int __cdecl invoke_move_capture(std::uintptr_t, std::uintptr_t, std::uintptr_t, const std::uint8_t*, int) {
    __asm {
        push ebp
        mov ebp, esp
        mov ecx, [ebp + 0x10]
        push dword ptr [ebp + 0x18]
        push dword ptr [ebp + 0x14]
        call dword ptr [ebp + 0x0c]
        mov esp, ebp
        pop ebp
        ret
    }
}

void test_native_group_order_capture(Fixture& fixture) {
    namespace service = rf::selection_orders_service;
    auto& lifetimes = rf::object_lifetimes::live_state();
    lifetimes.begin_new_world();
    require(lifetimes.record(0, 0, 0) && lifetimes.record(0, 1, 1) && lifetimes.record(0, 2, 2),
        "Establish exact local roster and an object target");
    CaptureProbe first{true, false}, second{true, true}, third{true, true};
    service::Dispatch capture;
    for (auto* probe : {&first, &second, &third})
        capture.add_capture({sizeof(RONModBaseNativeGroupCaptureListenerV1), capture_armed, observe_capture, probe});
    capture.attach();

    const auto plans = service::capture_plans(base);
    require(plans.front().rva == 0x54178a, "Choose the audited MoveTo issuer");
    std::int32_t displacement{};
    std::memcpy(&displacement, plans.front().replacement.data() + 1, sizeof(displacement));
    const auto thunk = base + plans.front().rva + 5 + displacement;
    constexpr std::array<std::uint8_t, 22> move{0x07};
    constexpr std::array<std::uint8_t, 17> attack{0x04, 2};
    expected_command = move;
    const auto group = Fixture::address(fixture.group);
    const auto before = command_calls;
    fixture.next_frame();
    constexpr std::array<std::uint8_t, 5> group_record{0, 1, 0, 0, 0};
    write(fixture.package + 0x10, static_cast<std::int16_t>(group_record.size()));
    write(fixture.package + 0x12, group_record);
    require(invoke_move_capture(group, thunk, fixture.package, move.data(), move.size()) == 1 &&
        command_calls == before && read<std::int16_t>(fixture.package + 0x10) == static_cast<std::int16_t>(group_record.size()) &&
        read<std::array<std::uint8_t, 5>>(fixture.package + 0x12) == group_record &&
        first.offers == 1 && second.offers == 1 && !third.offers && second.count == 1 &&
        second.recipient.slot == 0 && second.recipient.generation == lifetimes.generation(0, 0, 0),
        "The first consumer must preserve only the existing group record");

    second.armed = third.armed = false;
    require(invoke_move_capture(group, thunk, fixture.package, move.data(), move.size()) == 1 &&
        command_calls == before + 1 && first.offers == 2 && second.offers == 1,
        "Passing the command must still invoke its original writer");
    second.armed = true;
    write(fixture.package + 0x10, std::int16_t{3});
    const auto extra = std::span<const Recipient>(fixture.recipients).first(1);
    require(capture.capture(base, fixture.package, group, attack, extra) && second.count == 2 &&
        second.target && second.target->slot == 2 &&
        second.target->generation == lifetimes.generation(0, 2, 2),
        "Capture exposes the exact local command, overflow recipient and object target");

    write(fixture.object_table[2] + 8, std::uint8_t{0});
    require(!capture.capture(base, fixture.package, group, attack, extra),
        "A missing target must stay with the native caller");
    write(fixture.object_table[2] + 8, std::uint8_t{1});
    require(!capture.capture(base, fixture.package, group + 4, move, extra),
        "A temporary group must stay with the native caller");
    write(Fixture::address(fixture.game) + 0x820, std::uint8_t{0x10});
    require(!capture.capture(base, fixture.package, group, move, extra),
        "Do not capture orders during native playback");
    write(Fixture::address(fixture.game) + 0x820, std::uint8_t{0});
    lifetimes.invalidate();
    expected_command = halt;
}

struct SoloTurnProbe {
    int calls{};
    std::int16_t incoming_size{};
    std::uintptr_t replacement_world{};
} solo_turn_probe;

int __fastcall consume_solo_turn(std::uintptr_t incoming_ecx, void*) {
    require(incoming_ecx == 0x1234, "The solo turn must preserve native ECX");
    ++solo_turn_probe.calls;
    solo_turn_probe.incoming_size = read<std::int16_t>(base + package_rva + 0x10);
    write(base + package_rva + 0x10, std::int16_t{0});
    if (solo_turn_probe.replacement_world) {
        write(base + 0x806188, solo_turn_probe.replacement_world);
        write(base + 0x8061d0, solo_turn_probe.replacement_world);
    }
    return 17;
}

void __stdcall read_overflow_in_turn(void* context, const RONModBaseNativeGroupOrderTurnV1*) {
    auto& snapshot = *static_cast<RONModBaseSelectionOverflowDiagnosticsV1*>(context);
    require(RoNModBaseReadSelectionOverflowDiagnosticsV1(&snapshot, sizeof(snapshot)) == RONMODBASE_HOOK_GROUP_OK,
        "An admitted native group turn may read the bounded local overflow snapshot");
}

void test_solo_turn_after_native_package(Fixture& fixture) {
    namespace service = rf::selection_orders_service;
    constexpr std::array<std::uint8_t, 22> move{0x07, 0x20, 0x4c};
    auto& lifetimes = rf::object_lifetimes::live_state();
    lifetimes.begin_new_world();
    RONModBaseSelectionOverflowDiagnosticsV1 observed{};
    observed.prepare.reason = 123;
    require(RoNModBaseReadSelectionOverflowDiagnosticsV1(&observed, sizeof(observed) - 1) == RONMODBASE_HOOK_GROUP_REFUSED &&
            RoNModBaseReadSelectionOverflowDiagnosticsV1(&observed, sizeof(observed)) == RONMODBASE_HOOK_GROUP_UNAVAILABLE &&
            observed.prepare.reason == 123, "Refused and out-of-scope diagnostics reads preserve the caller buffer");
    service::Dispatch diagnostics_reader;
    diagnostics_reader.add({sizeof(RONModBaseNativeGroupOrderListenerV1), read_overflow_in_turn, &observed});
    diagnostics_reader.attach();
    const auto plans = service::plans(base, 4);
    const auto find_plan = [&](std::uint32_t rva) -> const rf::HookRequest& {
        const auto plan = std::ranges::find(plans, rva, &rf::HookRequest::rva);
        require(plan != plans.end(), "Expected an audited overflow or turn site");
        return *plan;
    };
    const auto target_of_call = [&](std::uint32_t rva) {
        const auto& plan = find_plan(rva);
        std::int32_t displacement{};
        std::memcpy(&displacement, plan.replacement.data() + 1, sizeof(displacement));
        return base + plan.rva + 5 + displacement;
    };
    install(0x53ef10, consume_solo_turn);
    const auto group = Fixture::address(fixture.group);
    const auto saved_group = fixture.group;
    const auto world = read<std::uintptr_t>(base + 0x806188);
    const auto selection_world = read<std::uintptr_t>(base + 0x8061d0);
    write(base + 0x8061d0, world);
    array(base + 0x80ab74, static_cast<int>(fixture.object_table.size()), Fixture::address(fixture.object_table));
    const auto stage = [&] {
        fixture.next_frame();
        write(group + 0x0c, 128);
        for (std::int16_t slot = 0; slot < 128; ++slot)
            write(group + 0x8cc + slot * 2, slot);
        std::array<std::uint32_t, 4> arguments{0, 128, 0, 0};
        safetyhook::Context context{};
        context.ecx = group;
        context.esp = Fixture::address(arguments);
        reinterpret_cast<safetyhook::MidHookFn>(find_plan(0x316c10).destination)(context);

        constexpr std::array<std::uint8_t, 5> native_group{0, 1, 0, 0, 0};
        write(fixture.package + 0x10, static_cast<std::int16_t>(native_group.size()));
        write(fixture.package + 0x12, native_group);
        expected_command = move;
        require(invoke_move_capture(group, target_of_call(0x54178a), fixture.package, move.data(), move.size()) == 1,
                "The typed MoveTo issuer appends the native action and queues its overflow");
    };
    const auto turn = [&](std::uint32_t rva) {
        using TurnHook = int (__fastcall *)(std::uintptr_t, void*);
        require(reinterpret_cast<TurnHook>(target_of_call(rva))(0x1234, nullptr) == 17,
                "The hooked turn must preserve the native result");
    };

    stage();
    constexpr std::array<std::uint8_t, 10> camera{0x48, 5};
    write(fixture.package + 0x10, static_cast<std::int16_t>(camera.size()));
    write(fixture.package + 0x12, camera);
    const auto first_calls = command_calls;
    turn(0x5557ae);
    require(solo_turn_probe.calls == 1 &&
            solo_turn_probe.incoming_size == static_cast<std::int16_t>(camera.size()) &&
            command_calls == first_calls + 1 && read<std::int16_t>(base + 0x8bfeb0) == 128 &&
            read<std::array<std::uint8_t, move.size()>>(fixture.package + 0x12 + 5) == move,
            "The Solo turn must consume its camera first and queue the exact overflow MoveTo for the next packet");
    const auto& trace = diagnostics();
    require(observed.prepare.reason == RONMODBASE_OVERFLOW_DIAG_PREPARED && observed.prepare.offered == 1 &&
            observed.prepare.selected == 1 && observed.commit.reason == RONMODBASE_OVERFLOW_DIAG_QUEUED &&
            observed.prepare.order == observed.commit.order &&
            observed.before_turn.reason == RONMODBASE_OVERFLOW_DIAG_PACKAGE_BUSY &&
            observed.before_turn.package_size == 10 && trace.after_calls == observed.after_calls + 1 &&
            trace.solo_window.reason == RONMODBASE_OVERFLOW_DIAG_SOLO_OPEN && trace.solo_window.package_size == 0 &&
            trace.after_turn.reason == RONMODBASE_OVERFLOW_DIAG_APPENDED &&
            trace.after_turn.order == observed.prepare.order && trace.drain_terminal.selected == 1,
            "The real capture and turn path must expose its correlated prepare, commit and drain results");
    turn(0x5557ae);
    require(solo_turn_probe.calls == 2 && command_calls == first_calls + 1,
            "Consuming the staged overflow must not append the same MoveTo twice");

    stage();
    const auto unchanged = command_calls;
    turn(0x555636);
    require(command_calls == unchanged && read<std::int16_t>(fixture.package + 0x10) == 0,
            "The multiplayer call site retains only its existing pre-turn output window");
    fixture.next_frame();
    write(fixture.package + 0x10, static_cast<std::int16_t>(camera.size()));
    write(fixture.package + 0x12, camera);
    solo_turn_probe.replacement_world = Fixture::address(fixture.objects);
    turn(0x5557ae);
    require(command_calls == unchanged && read<std::int16_t>(fixture.package + 0x10) == 0 &&
            diagnostics().solo_window.reason == RONMODBASE_OVERFLOW_DIAG_SESSION,
            "A successor world must not inherit a queued move in the post-turn window");

    solo_turn_probe = {};
    write(base + 0x806188, world);
    write(base + 0x8061d0, selection_world);
    fixture.group = saved_group;
    install(0x53ef10, finish_native_turn);
    service::plans(base, 4);
    lifetimes.invalidate();
    expected_command = halt;
}

void test_shared_group_append(Fixture& fixture) {
    namespace append = rf::group_append;
    namespace outbox = rf::command_outbox;
    using NativeEntry = int(__thiscall*)(void*, const void*);
    const auto forwarded = reinterpret_cast<NativeEntry>(base + append::entry_rva);
    const auto* group = fixture.group.data();
    auto* package = reinterpret_cast<void*>(fixture.package);
    const auto initial_cache = append::read_sent_cache(base);
    const auto offered_packet = read<std::array<std::uint8_t, 536>>(fixture.package);
    const auto original_stamp = read<std::uint32_t>(base + outbox::stamp_rva);

    append::SentCache previous{};
    previous.owner = 3;
    previous.count = 2;
    previous.slots.front() = 50;
    previous.uids.back() = 91;
    sent_cache_probe.next = previous;
    sent_cache_probe.next.owner = 4;
    sent_cache_probe.next.count = 1;
    sent_cache_probe.next.slots.back() = 15;
    sent_cache_probe.next.uids.front() = 112;

    // The audited five-byte entry is displaced into a real trampoline. The continuation
    // discards that prologue's frame and passes the original arguments to the model.
    std::array<std::uint8_t, 15> native_code{0x55,0x8b,0xec,0x6a,0xff,0x8b,0xe5,0x5d,
                                            0xb8,0,0,0,0,0xff,0xe0};
    const auto destination = reinterpret_cast<std::uintptr_t>(model_group_cache);
    std::memcpy(native_code.data() + 9, &destination, sizeof(destination));
    auto* const entry = reinterpret_cast<void*>(base + append::entry_rva);
    DWORD previous_protection{};
    require(VirtualProtect(entry, native_code.size(), PAGE_EXECUTE_READWRITE, &previous_protection) != 0,
            "mapped group append update");
    write(base + append::entry_rva, native_code);
    DWORD ignored{};
    require(VirtualProtect(entry, native_code.size(), previous_protection, &ignored) != 0 &&
            FlushInstructionCache(GetCurrentProcess(), entry, native_code.size()) != 0,
            "mapped group append protection");
    const auto hook = append::plan();
    rf::HookManager manager(reinterpret_cast<void*>(base), 0xb00000);
    append::bind(base);
    manager.install("shared group append", std::span(&hook, 1));
    append::write_sent_cache(base, previous);
    sent_cache_probe.change = true;
    const auto first_call = sent_cache_probe.calls;
    require(forwarded(package, group) == 0 && append::read_sent_cache(base) == sent_cache_probe.next &&
            sent_cache_probe.calls == first_call + 1,
            "outbox-only adapter must forward the native failure without cache correction");

    append::restore_sent_cache_on_failure();
    append::restore_sent_cache_on_failure();
    append::write_sent_cache(base, previous);
    require(forwarded(package, group) == 0 && append::read_sent_cache(base) == previous,
            "the native group fix restores all four cache fields after a failed append");
    sent_cache_probe.change = false;
    require(forwarded(package, group) == 0 && append::read_sent_cache(base) == previous,
            "an unchanged cache remains intact after native failure");
    sent_cache_probe.change = true;
    const auto before_null = sent_cache_probe.calls;
    require(forwarded(package, nullptr) == 0 && append::read_sent_cache(base) == previous &&
            sent_cache_probe.calls == before_null + 1, "the native null-group path returns unchanged");

    sent_cache_probe.result = 1;
    require(forwarded(package, group) == 1 && append::read_sent_cache(base) == sent_cache_probe.next,
            "successful native group append must commit its cache");

    sent_cache_probe.result = 0;
    append::write_sent_cache(base, previous);
    write(base + outbox::stamp_rva, std::uint32_t{41});
    write(fixture.package, std::uint32_t{41});
    write(fixture.package + 0x10, std::int16_t{0});
    constexpr std::array<std::int16_t, 1> slots{3};
    require(outbox::append(base, 0, slots, halt, [] { return true; }) == outbox::AppendResult::rejected &&
            append::read_sent_cache(base) == previous, "a still-open outbox transaction owns its rollback");

    sent_cache_probe.close = true;
    const auto commands = command_calls;
    require(outbox::append(base, 0, slots, halt, [] { return true; }) == outbox::AppendResult::closed &&
            append::read_sent_cache(base) == sent_cache_probe.next && command_calls == commands &&
            read<std::uint32_t>(fixture.package) == 42,
            "a closed outbox transaction must bypass the native fix and preserve the successor package and cache");
    require(manager.remove("shared group append") && manager.count() == 0,
            "shared group append rollback");
    append::unbind();
    install(append::entry_rva, add_group);
    write(fixture.package, offered_packet);
    write(base + outbox::stamp_rva, original_stamp);
    append::write_sent_cache(base, initial_cache);
}

}

int main() {
    Fixture fixture;
    test_append_and_batches(fixture);
    test_shared_group_append(fixture);
    test_world_and_object_identity(fixture);
    test_rollback(fixture);
    test_military_preference(fixture);
    test_typed_capture_and_capacity(fixture);
    test_command_targets(fixture);
    test_repeat_and_target_policies(fixture);
    test_receiver_capacity(fixture);
    test_build_once(fixture);
    test_independent_spell(fixture);
    test_named_spell_payload();
    test_named_spell_receive(fixture);
    test_object_checkpoint();
    test_replay_command_framing();
    test_explicit_host_command_outbox(fixture);
    using rf::command_outbox::AppendResult;
    expected_command = halt;
    constexpr std::array<std::int16_t, 1> slots{3};
    for (const bool native_accepted : {false, true}) {
        fixture.next_frame();
        reject_command = !native_accepted;
        replace_outbox_on_command = true;
        write(base + rf::command_outbox::stamp_rva, std::uint32_t{10});
        write(fixture.package, std::uint32_t{10});
        const auto result = rf::command_outbox::append(base, 0, slots, halt, [] { return true; });
        require(result == (native_accepted ? AppendResult::appended_before_close : AppendResult::closed) &&
                read<std::uint32_t>(fixture.package) == 11 &&
                read<std::int16_t>(fixture.package + 0x10) == 0 &&
                read<std::uint32_t>(fixture.package + 0x214) == 567, "new outbox was not rolled back");
    }
    replace_outbox_on_command = false;
    reject_command = false;
    test_registered_command_sender(fixture);
    test_planned_group_submission(fixture);
    test_native_group_order_turn(fixture);
    test_native_group_order_capture(fixture);
    test_solo_turn_after_native_package(fixture);
    std::puts("PASS selection orders, registered sender, receiver capacity, build placement and per-unit spells");
}

