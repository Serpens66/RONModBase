#include "core/platform.hpp"
#include "game/ee2024/automatic_script_compiler.hpp"
#include "game/ee2024/automatic_script_hooks.hpp"
#include "game/ee2024/automatic_script_session.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/host_commands.hpp"
#include "game/ee2024/host_virtual_address_space.hpp"
#include "game/ee2024/command_outbox.hpp"
#include "game/ee2024/group_append.hpp"
#include "game/ee2024/map_target_input.hpp"
#include "game/ee2024/map_size_profiles.hpp"
#include "game/ee2024/minimap_drag.hpp"
#include "game/ee2024/minimap_blip_filter.hpp"
#include "game/ee2024/object_lifetimes.hpp"
#include "game/ee2024/replay_playback.hpp"
#include "game/ee2024/replay_header.hpp"
#include "game/ee2024/replay_recording.hpp"
#include "game/ee2024/random_ranges.hpp"
#include "game/ee2024/replay_selection.hpp"
#include "game/ee2024/selection_call.hpp"
#include "game/ee2024/selection_named_spells.hpp"
#include "game/ee2024/selection_orders.hpp"
#include "game/ee2024/selection_spell_receive.hpp"
#include "hooks/command_packages.hpp"
#include "hooks/simulation.hpp"
#include "hooks/simulation_state.hpp"
#include "fixes/multiplayer_fingerprint/native_lobby.hpp"
#include "fixes/mod_observation/module.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <span>
#include <tuple>
#include <stdexcept>
#include <thread>
#include <vector>
#include <share.h>

namespace {

using rf::host_commands::Context;
using rf::host_commands::Registration;

constexpr unsigned decode_site = 0x54c6d4;
constexpr unsigned after_decode = 0x54c6df;
constexpr unsigned apply_padding = 0x54c70f;
constexpr unsigned after_padding = 0x54c717;
constexpr unsigned leave_decoder = 0x54c7c6;
constexpr unsigned stock_switch = 0x54a72f;
constexpr unsigned stock_return = 0x54ac6a;
constexpr unsigned current_game = 0x8061ec;
constexpr std::uintptr_t game_marker = 0x1234abcd;
constexpr std::uint32_t stamp = 0x83217742;
constexpr int seat = 5;
constexpr std::uint8_t kind = 6;
constexpr std::uint8_t version = 1;

std::uintptr_t base, stock_exit, pad_decode, observed_package, observed_cursor, observed_game, advanced_cursor;
unsigned stock_calls, record_calls, disposition, stack_errors, simulated_pad;
int observed_length;
bool callback_before_padding;
Context received_context{};
std::array<std::uint8_t, 16> received_body{};
std::size_t received_size{};

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

template<class T>
void store(void* memory, std::size_t offset, const T& value) {
    std::memcpy(static_cast<std::uint8_t*>(memory) + offset, &value, sizeof(value));
}

template<class T>
void write_mapped(std::uint8_t* image, unsigned rva, const T& value) {
    auto* const page = image + rva;
    DWORD previous{}, scratch{};
    require(VirtualProtect(page, sizeof(value), PAGE_EXECUTE_WRITECOPY, &previous) != FALSE,
            "Could not make private fixture memory writable");
    store(page, 0, value);
    require(VirtualProtect(page, sizeof(value), previous, &scratch) != FALSE &&
            FlushInstructionCache(GetCurrentProcess(), page, sizeof(value)) != FALSE,
            "Could not restore private fixture memory protection");
}

safetyhook::MidHookFn automatic_script_lookup{};
const void* scoped_script_file{};
bool exact_lookup_was_consumed{};
unsigned automatic_invocations{};

int __cdecl observe_automatic_script_lookup(void*, const void* script, int count) {
    std::array<std::uint8_t, 20> empty_string{};
    safetyhook::Context context{};
    context.ecx = reinterpret_cast<std::uintptr_t>(script);
    context.edx = reinterpret_cast<std::uintptr_t>(empty_string.data());
    automatic_script_lookup(context);
    const bool exact = context.edx == reinterpret_cast<std::uintptr_t>(scoped_script_file);
    context.edx = reinterpret_cast<std::uintptr_t>(empty_string.data());
    automatic_script_lookup(context);
    exact_lookup_was_consumed = exact && count == 0 && context.edx == reinterpret_cast<std::uintptr_t>(empty_string.data());
    ++automatic_invocations;
    return 6; // Propagate the native script error without disabling the script.
}

void verify_automatic_script_plans(std::uint8_t* image, std::size_t size) {
    const auto host = reinterpret_cast<std::uintptr_t>(image);
    namespace bhs = rf::automatic_script_hooks;
    auto plan = bhs::plans(host);
    const auto localization = rf::automatic_script_compiler::localization_plan(host);
    auto resolver = rf::automatic_script_compiler::resolve_plans(host);
    auto lifecycle = bhs::lifecycle_plans(host);
    static constexpr std::array relocations{
        std::pair{0x5c6cb1u, 0x88cbb0u}, std::pair{0x5557b5u, 0x8c21b0u},
        std::pair{0x5557ddu, 0x8061ecu}, std::pair{0x5c01d5u, 0x6c55a0u},
        std::pair{0x18c486u, 0x683960u}};
    std::array<std::uintptr_t, relocations.size()> saved{};
    for (std::size_t i = 0; i < relocations.size(); ++i) {
        const auto [site, target] = relocations[i];
        std::memcpy(&saved[i], image + site, sizeof(saved[i]));
        write_mapped(image, site, host + target);
    }
    rf::HookManager manager(image, size);
    std::vector<rf::HookRequest> combined(plan.begin(), plan.end());
    combined.push_back(localization);
    combined.insert(combined.end(), resolver.begin(), resolver.end());
    combined.insert(combined.end(), lifecycle.begin(), lifecycle.end());
    manager.install("automatic BHS fixture", combined);
    require(manager.count() == combined.size() && manager.recheck() == 0,
        "Automatic BHS hooks did not pass mapped validation and installation");
    require(manager.remove("automatic BHS fixture"), "Automatic BHS hooks did not restore their original bytes");

    std::vector<std::pair<bhs::Phase, bhs::Position>> calls;
    calls.reserve(4);
    bhs::bind({&calls, [](void* owner, bhs::Phase phase, bhs::Position position) noexcept {
        static_cast<decltype(calls)*>(owner)->emplace_back(phase, position);
    }, [](void*, const void* file) noexcept { return file == scoped_script_file; }});
    safetyhook::Context context{};
    std::array<std::uint8_t, 0x11> turn{};
    context.esi = reinterpret_cast<std::uintptr_t>(turn.data());
    const auto call = [&](std::size_t index) {
        reinterpret_cast<safetyhook::MidHookFn>(plan[index].destination)(context);
    };
    call(2);
    call(3);
    call(4);
    call(5);
    turn[0x10] = 1;
    call(4);
    turn[0x10] = 0; // The first script may unpause before the second half of the same dispatch.
    call(5);
    std::array<std::uint8_t, 20> file{};
    store(file.data(), 8, std::uint16_t{1});
    scoped_script_file = file.data();
    automatic_script_lookup = reinterpret_cast<safetyhook::MidHookFn>(plan.front().destination);
    exact_lookup_was_consumed = false;
    require(bhs::run_exact(file.data(), file.data(), observe_automatic_script_lookup) == 6 && exact_lookup_was_consumed,
            "The BHS lookup was not scoped to one call or masked the VM error");

    const std::array<const void*, 1> registry{file.data()};
    std::uintptr_t prior_registry{};
    std::memcpy(&prior_registry, image + 0x88cbb0, sizeof(prior_registry));
    write_mapped(image, 0x88cbb0, registry.data());
    const std::array<std::uint8_t, 20> unqualified{};
    context.ebx = 0;
    context.esi = reinterpret_cast<std::uintptr_t>(unqualified.data());
    context.eip = host + 0x5c6cb0;
    call(1);
    require(context.eip == host + 0x5c6d0e, "Native lookup can select an unqualified host-managed script");
    context.esi = reinterpret_cast<std::uintptr_t>(file.data());
    context.eip = host + 0x5c6cb0;
    call(1);
    require(context.eip == host + 0x5c6cb0, "The unqualified lookup guard also filtered an explicitly selected source");

    std::array<std::uint8_t, 0xe0> compiled_file{};
    std::array<std::uint8_t, 0xcc> compiled_script{};
    const std::array<const void*, 1> compiled_scripts{compiled_script.data()};
    const std::array<const void*, 1> compiled_files{compiled_file.data()};
    const auto set_string = [](void* data, std::size_t offset, std::wstring_view value) {
        store(data, offset, value.data());
        store(data, offset + 8, static_cast<std::uint16_t>(value.size()));
        store(data, offset + 10, std::uint8_t{1});
    };
    set_string(compiled_file.data(), 0x6c, L"additional.bhs");
    set_string(compiled_script.data(), 0xac, L"additional");
    store(compiled_file.data(), 0x20, 1);
    store(compiled_file.data(), 0x2c, compiled_scripts.data());
    int prior_file_count{};
    std::memcpy(&prior_file_count, image + 0x88cba4, sizeof(prior_file_count));
    write_mapped(image, 0x88cba4, 1);
    write_mapped(image, 0x88cbb0, compiled_files.data());

    rf::automatic_script_session::Session session(host, nullptr, observe_automatic_script_lookup);
    namespace save_bhs = rf::automatic_script_checkpoint;
    require(session.publish({{}, {{0, L"additional", false}}, {0}}) && session.owns(compiled_file.data()),
            "The automatic BHS session could not bind its compiled script");
    require(!session.publish({{}, {{0, L"other", false}}, {0}}), "The BHS session adopted a different script");
    std::vector<std::uint8_t> checkpoint(save_bhs::payload_size);
    require(session.save(checkpoint), "The BHS session could not write its effective order");
    rf::SimulationStateDispatch saved_world;
    saved_world.enable_bhs_checkpoint(session);
    const auto world_payload = saved_world.encode();
    const auto world_checksum = saved_world.checksum();
    require(!world_payload.empty() && world_checksum, "An active BHS order was absent from save or checksum data");
    session.clear();
    const rf::SimulationStateDispatch legacy_world;
    require(!legacy_world.decode(world_payload) && saved_world.encode().empty() && !saved_world.checksum(),
            "An inactive BHS session changed the stock save path or accepted a foreign BHS save");
    require(saved_world.decode(world_payload) && session.owns(compiled_file.data()) && saved_world.checksum() == world_checksum,
            "The native save extension did not restore the BHS session's effective order");
    scoped_script_file = compiled_file.data() + 0x6c;
    automatic_invocations = 0;
    session.dispatch(bhs::Phase::simulation, bhs::Position::before_game_script);
    session.dispatch(bhs::Phase::solo_pause, bhs::Position::after_game_script);
    require(!automatic_invocations, "The BHS session ran a script on the wrong side of the placeholder or during a pause");
    session.dispatch(bhs::Phase::simulation, bhs::Position::after_game_script);
    session.dispatch(bhs::Phase::simulation, bhs::Position::after_game_script);
    require(exact_lookup_was_consumed && automatic_invocations == 2,
            "The BHS session did not retry the same exact script after a VM error");

    write_mapped(image, 0x88cba4, prior_file_count);
    write_mapped(image, 0x88cbb0, prior_registry);
    scoped_script_file = nullptr;
    automatic_script_lookup = nullptr;
    bhs::bind({});
    require(calls == decltype(calls){
        {bhs::Phase::simulation, bhs::Position::before_game_script},
        {bhs::Phase::simulation, bhs::Position::after_game_script},
        {bhs::Phase::solo_pause, bhs::Position::before_game_script},
        {bhs::Phase::solo_pause, bhs::Position::after_game_script}}, "Automatic BHS frame or pause ordering differs");
    for (std::size_t i = 0; i < relocations.size(); ++i)
        write_mapped(image, relocations[i].first, saved[i]);
}

__declspec(naked) int invoke_decode(std::uintptr_t, void*, const std::uint8_t*) {
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 0x14
        push esi
        push edi
        mov ecx, [ebp + 12]
        mov [ebp - 0x14], ecx
        lea edi, [ecx + 0x10]
        mov esi, [ebp + 16]
        push esi
        jmp dword ptr [ebp + 8]
    }
}

void exercise_nested() noexcept;

__declspec(naked) void native_resume() {
    __asm {
        mov dword ptr [observed_game], ecx
        pushad
        call exercise_nested
        popad
        mov ecx, dword ptr [simulated_pad]
        mov edx, eax
        jmp dword ptr [pad_decode]
    }
}

__declspec(naked) void complete_command() {
    __asm {
        mov dword ptr [disposition], 1
        mov dword ptr [advanced_cursor], esi
        mov dword ptr [observed_length], edx
        lea ecx, [ebp - 0x1c]
        cmp esp, ecx
        je correct_stack
        inc dword ptr [stack_errors]
        mov esp, ecx
    correct_stack:
        pop edi
        pop esi
        mov esp, ebp
        pop ebp
        ret
    }
}

__declspec(naked) void native_abort() {
    __asm {
        mov dword ptr [disposition], 2
        mov eax, -999
        lea ecx, [ebp - 0x1c]
        cmp esp, ecx
        je correct_stack
        inc dword ptr [stack_errors]
        mov esp, ecx
    correct_stack:
        pop edi
        pop esi
        mov esp, ebp
        pop ebp
        ret
    }
}

__declspec(naked) void observe_native_stock() {
    __asm {
        mov dword ptr [observed_package], ebx
        mov dword ptr [observed_cursor], edx
        inc dword ptr [stock_calls]
        mov eax, 21
        jmp dword ptr [stock_exit]
    }
}

bool record(const Context& context, std::span<const std::uint8_t> body) noexcept {
    ++record_calls;
    callback_before_padding |= observed_game != game_marker;
    received_context = context;
    received_size = body.size();
    std::copy_n(body.begin(), std::min(body.size(), received_body.size()), received_body.begin());
    return body.empty() || body.front() != 0xff;
}

rf::HookRequest jump_probe(unsigned rva, std::vector<std::uint8_t> expected, std::uintptr_t target) {
    auto code = rf::selection_call::bytes(base + rva, target);
    code.front() = 0xe9;
    code.resize(expected.size(), 0x90);
    return {"host command fixture probe", rva, std::move(expected), rf::HookKind::bytes, nullptr,
            nullptr, {}, {}, std::move(code)};
}

class Package {
public:
    static constexpr unsigned payload_offset = 0x12;

    Package() {
        store(memory_.data(), 0, stamp);
        store(memory_.data(), 4, seat);
    }

    std::uint8_t* cursor(std::size_t offset = 0) { return memory_.data() + payload_offset + offset; }
    void remaining(std::int16_t count) { store(memory_.data(), 0x10, count); }

    std::int16_t remaining() const {
        std::int16_t count{};
        std::memcpy(&count, memory_.data() + 0x10, sizeof(count));
        return count;
    }

    int invoke(std::uint8_t* data) {
        disposition = 0;
        observed_game = 0;
        return invoke_decode(base + decode_site, memory_.data(), data);
    }
    void* address() { return memory_.data(); }

private:
    // The final bytes are outside the 512-byte data field and must never be treated as payload.
    std::array<std::uint8_t, 0x218> memory_{};
};

Package* nested_packet = nullptr;
int nested_result = 0;
void (*after_decode_probe)() noexcept = nullptr;

void exercise_nested() noexcept {
    if (after_decode_probe) after_decode_probe();
    if (nested_packet == nullptr) return;
    auto& packet = *nested_packet;
    nested_packet = nullptr;
    nested_result = packet.invoke(packet.cursor());
}

void verify_nested_frames() {
    Package outer;
    Package inner;
    constexpr std::array<std::uint8_t, 1> outer_body{0x41};
    constexpr std::array<std::uint8_t, 1> inner_body{0x42};
    constexpr std::size_t bytes = rf::host_commands::header_size + outer_body.size();
    require(rf::host_commands::encode(kind, version, outer_body, {outer.cursor(), bytes}) == bytes &&
            rf::host_commands::encode(kind, version, inner_body, {inner.cursor(), bytes}) == bytes,
            "Nested command frames failed to encode");
    simulated_pad = 1;
    outer.remaining(bytes + 1);
    inner.remaining(bytes + 1);
    nested_packet = &inner;
    const auto previous = record_calls;
    require(outer.invoke(outer.cursor()) == bytes + 1 && nested_result == bytes + 1 &&
            record_calls == previous + 2 && received_body.front() == outer_body.front(),
            "A nested native reader displaced the enclosing command before its padding check");
}

void verify_records(Package& package) {
    constexpr std::array<std::uint8_t, 3> body{0x15, 0x21, 0x49};
    constexpr std::size_t bytes = rf::host_commands::header_size + body.size();
    auto* const cmd = package.cursor(90);
    const auto encoded = rf::host_commands::encode(kind, version, body, {cmd, bytes});
    require(encoded == bytes &&
            std::equal(cmd, cmd + 5, std::array<std::uint8_t, 5>{rf::host_commands::opcode,
                       static_cast<std::uint8_t>(bytes), 0, version, kind}.begin()),
            "Host command envelope encoding changed");

    simulated_pad = 2;
    package.remaining(static_cast<std::int16_t>(bytes + simulated_pad));
    require(package.invoke(cmd) == static_cast<int>(bytes + simulated_pad) &&
            disposition == 1 && observed_game == game_marker && observed_length == static_cast<int>(bytes) &&
            advanced_cursor == reinterpret_cast<std::uintptr_t>(cmd + bytes + simulated_pad) &&
            package.remaining() == static_cast<std::int16_t>(bytes + simulated_pad), "Valid command must leave padding and cursor advancement to the stock loop");
    require(record_calls == 1 && stock_calls == 0 && !callback_before_padding && received_context.stamp == stamp &&
            received_context.seat == seat && received_context.simulation_frame == -1 && received_size == body.size() &&
            std::equal(body.begin(), body.end(), received_body.begin()),
            "Host command callback received incorrect context or payload boundaries");

    // An ordinary native command immediately following the host record keeps its own ABI.
    auto* const stock = cmd + bytes + simulated_pad;
    simulated_pad = 0;
    *stock = 0x17;
    package.remaining(21);
    require(package.invoke(stock) == 21 && disposition == 1 && observed_game == game_marker &&
            observed_length == 21 && advanced_cursor == reinterpret_cast<std::uintptr_t>(stock + 21) &&
            stock_calls == 1 && record_calls == 1 &&
            observed_package == reinterpret_cast<std::uintptr_t>(package.address()) &&
            observed_cursor == reinterpret_cast<std::uintptr_t>(stock),
            "Native command lost the original package, cursor, or consumed length");
}

void verify_rejections(Package& package) {
    constexpr std::array<std::uint8_t, 6> record_bytes{rf::host_commands::opcode, 6, 0, version, kind, 42};
    const auto reject = [&](std::uint8_t* cmd, std::int16_t remaining, unsigned expected_calls) {
        const auto callbacks_before = record_calls;
        package.remaining(remaining);
        require(package.invoke(cmd) == -999 && disposition == 2 && package.remaining() == 0 &&
                stock_calls == 1 && record_calls == callbacks_before + expected_calls,
                "Invalid command failed to abort without native dispatch or consumed padding");
    };
    auto* const cmd = package.cursor(20);
    const auto restore = [&] { std::copy(record_bytes.begin(), record_bytes.end(), cmd); };

    restore();
    reject(cmd, 4, 0);                   // Truncated header.
    reject(cmd, 5, 0);                   // Body longer than current remaining bytes.
    simulated_pad = 1;
    reject(cmd, 6, 0);                   // Frame fits, but native padding is truncated.
    simulated_pad = 0;
    reject(cmd, -1, 0);                  // Invalid signed remaining count.
    reject(cmd, 513, 0);                 // Remaining outside the package capacity.
    cmd[1] = 4;
    reject(cmd, 6, 0);                   // Frame claims fewer bytes than its header.
    restore();
    cmd[2] = 0x80;
    reject(cmd, 6, 0);                   // Little-endian size overflows the package.
    restore();
    cmd[3] = 2;
    reject(cmd, 6, 0);                   // Version is not registered.
    restore();
    cmd[4] = 7;
    reject(cmd, 6, 0);                   // Unknown kind.
    restore();
    cmd[5] = 0xff;
    reject(cmd, 6, 1);                   // Handler rejects an invalid body.

    auto* const boundary = package.cursor(507);
    std::copy(record_bytes.begin(), record_bytes.end(), boundary);
    reject(boundary, 6, 0);              // Last byte is beyond the physical 512-byte data field.
    reject(package.cursor() - 1, 6, 0);  // Pointer before the native data field.

    constexpr std::array<std::uint8_t, 1> body{42};
    std::array<std::uint8_t, 5> too_small{0xab, 0xab, 0xab, 0xab, 0xab};
    require(rf::host_commands::encode(kind, version, body, too_small) == 0 &&
            std::all_of(too_small.begin(), too_small.end(), [](auto byte) { return byte == 0xab; }),
            "Truncated output must leave the caller's buffer unchanged");
}

void verify_exact_capacity(Package& package) {
    constexpr std::size_t body_size = 512 - rf::host_commands::header_size;
    auto output = std::span{package.cursor(), std::size_t{512}};
    std::fill_n(output.begin(), body_size, std::uint8_t{0x41});
    // Input aliases the framed output and must be moved out of the header's way.
    require(rf::host_commands::encode(kind, version, output.first(body_size), output) == 512 &&
            std::all_of(output.begin() + rf::host_commands::header_size, output.end(),
                        [](auto byte) { return byte == 0x41; }),
            "Aliased command body must keep all bytes up to the exact package limit");
    package.remaining(512);
    const auto previous = record_calls;
    require(package.invoke(package.cursor()) == 512 && disposition == 1 && record_calls == previous + 1 &&
            received_size == body_size && advanced_cursor == reinterpret_cast<std::uintptr_t>(package.cursor(512)),
            "A complete zero-pad frame at the package boundary was rejected or mis-sized");
}

void verify_replay_schema_scope(Package& package) {
    constexpr std::array<std::uint8_t, 1> body{0x41};
    const auto frame = std::span{package.cursor(), std::size_t{64}};
    const auto size = rf::host_commands::encode(kind, version, body, frame);
    const auto previous = record_calls;
    simulated_pad = 0;
    rf::host_commands::begin_replay({});
    package.remaining(static_cast<std::int16_t>(size));
    require(package.invoke(package.cursor()) == -999 && record_calls == previous,
            "Native recordings must refuse host-only commands");
    constexpr std::array wrong{rf::host_commands::Schema{kind, version + 1}};
    rf::host_commands::begin_replay(wrong);
    package.remaining(static_cast<std::int16_t>(size));
    require(package.invoke(package.cursor()) == -999 && record_calls == previous,
            "Replay must refuse installed versions absent from its declaration");
    constexpr std::array accepted{rf::host_commands::Schema{kind, version}};
    rf::host_commands::begin_replay(accepted);
    package.remaining(static_cast<std::int16_t>(size));
    require(package.invoke(package.cursor()) == static_cast<int>(size) && record_calls == previous + 1,
            "Replay lost a declared host command version");
    rf::host_commands::end_replay();
    frame[0] = 0x17;
    const auto stock_before = stock_calls;
    package.remaining(20);
    require(package.invoke(package.cursor()) == -999 && stock_calls == stock_before && package.remaining() == 0,
            "Truncated stock spell reached the native dispatcher");

    rf::host_commands::require_extended_decoder(false);
    package.remaining(20);
    const auto feedback_only_result = package.invoke(package.cursor());
    rf::host_commands::require_extended_decoder(true);
    require(feedback_only_result == 21 && stock_calls == stock_before + 1,
            "A feedback-only decoder must defer stock framing decisions to Vanilla");
}

void verify_address_space_measurement() {
    namespace memory = rf::host_virtual_address_space;
    constexpr std::uint64_t mib = std::uint64_t{1} << 20;
    constexpr memory::Sample below{RONMODBASE_HOST_VIRTUAL_ADDRESS_SPACE_MEASURED, 3199};
    constexpr memory::Sample threshold{RONMODBASE_HOST_VIRTUAL_ADDRESS_SPACE_MEASURED, 3200};
    constexpr memory::Sample failed{RONMODBASE_HOST_VIRTUAL_ADDRESS_SPACE_MEASUREMENT_FAILED, 0};
    require(sizeof(RONModBaseHostVirtualAddressSpaceV1) == 12 &&
        memory::observation(true, 4096 * mib, 896 * mib + 1) == below &&
        memory::observation(true, 4096 * mib, 896 * mib) == threshold &&
        memory::observation(true, 4096 * mib, 0).occupied_mib == 4096 &&
        memory::observation(false, 4096 * mib, 896 * mib) == failed &&
        memory::observation(true, 0, 0) == failed && memory::observation(true, 1, 2) == failed &&
        memory::observation(true, UINT64_MAX, 0) == failed,
        "Address-space measurements must use validated 64-bit virtual space and whole occupied MiB");
    auto invalid = memory::encode(failed);
    invalid[1] = 1;
    require(memory::decode(memory::encode(threshold)) == threshold && !memory::decode(invalid) &&
        !memory::decode(memory::encode({})) && memory::decode(memory::encode({}), true) == memory::Sample{},
        "Only canonical published observations belong to the wire; the default belongs to a checkpoint");

    memory::State state;
    require(state.due(12) && !state.pending(), "A new run awaits its first sample");
    state.observe(12, threshold);
    require(state.pending() == threshold && state.applied() == memory::Sample{} && !state.due(161) &&
        state.due(162) && state.due(11), "Sampling and native append retries must precede any applied change");
    state.sent();
    state.observe(162, below);
    require(!state.pending() && state.applied() == memory::Sample{}, "A newer measurement waits behind the native echo");
    state.apply(threshold);
    require(state.pending() == below && state.applied() == threshold, "The echo applies first, then the latest sample is eligible");
    state.clear_publisher();
    require(!state.pending() && state.applied() == threshold && state.due(0),
        "Losing publication must leave the last committed sample available");
    state.restore(failed);
    require(!state.pending() && state.applied() == failed, "Recovery must clear only local sampling progress");

    rf::multiplayer_fingerprint::HostAuthorityGrant grant{seat, true};
    const auto first_read_after_owner_change = grant.observe(false, false);
    const auto owner_pointer_restored = grant.observe(true, true);
    require(first_read_after_owner_change.seat == seat && !first_read_after_owner_change.can_publish &&
        owner_pointer_restored.seat == seat && !owner_pointer_restored.can_publish,
        "A migration before the first read preserves the start-approved receiver seat and revokes publication");
}

unsigned ordinary_checksum_calls{}, scenario_checksum_calls{}, script_checksum_calls{};
std::uintptr_t checksum_probe_exit{};

void* __cdecl no_checksum_source_separator(const char*, int) { return nullptr; }
void __fastcall ignore_checksum_log(void*, void*, const char*, int, int, const wchar_t*) {}
void __fastcall ignore_checksum_values(void*, void*, const char*, int, int, const wchar_t*, const void*) {}

template<class T>
T read_checksum_fixture(const void* buffer, std::size_t offset = 0) {
    T value{};
    std::memcpy(&value, static_cast<const std::uint8_t*>(buffer) + offset, sizeof(value));
    return value;
}

void verify_checksum_walker(const void* walker) {
    require(read_checksum_fixture<std::int32_t>(walker, 4) == 0 &&
            read_checksum_fixture<std::int32_t>(walker, 8) == 1,
            "The shortened checksum must retain the native read-only checksum walker");
}

void __fastcall observe_scenario_checksum(const void* walker, void*) {
    verify_checksum_walker(walker);
    ++scenario_checksum_calls;
}

void __fastcall observe_script_checksum(void*, void*, const void* walker) {
    verify_checksum_walker(walker);
    ++script_checksum_calls;
}

__declspec(naked) void finish_ordinary_checksum_probe() {
    __asm {
        inc dword ptr [ordinary_checksum_calls]
        lea esp, [ebp - 38h]
        jmp dword ptr [checksum_probe_exit]
    }
}

void verify_solo_checksum_shortcut(std::uint8_t* image, std::size_t image_size) {
    const auto host = reinterpret_cast<std::uintptr_t>(image);
    const auto previous_probe_base = std::exchange(base, host);
    checksum_probe_exit = host + 0x536b8c;
    const std::pair<unsigned, unsigned> relocations[]{
        {0x5365a4, 0x73f920}, {0x5365bf, 0x6c543c}, {0x5365f0, 0x8c4b3c},
        {0x536adf, 0x8c4b3c}, {0x536b36, 0x8c4b3c}, {0x536b79, 0x8c4b3c},
    };
    std::array<std::uintptr_t, std::size(relocations)> original{};
    for (std::size_t index = 0; index < original.size(); ++index) {
        const auto [operand, target] = relocations[index];
        original[index] = read_checksum_fixture<std::uintptr_t>(image + operand);
        write_mapped(image, operand, host + target);
    }
    const auto original_separator = read_checksum_fixture<std::uintptr_t>(image + 0x6c543c);
    const auto original_network_replay = read_checksum_fixture<std::uint8_t>(image + 0xaa51c4);
    const auto original_tracking = read_checksum_fixture<std::uint8_t>(image + 0x8065fc);
    const auto original_game = read_checksum_fixture<std::uintptr_t>(image + 0x8061ec);
    write_mapped(image, 0x6c543c, &no_checksum_source_separator);
    write_mapped(image, 0xaa51c4, std::uint8_t{0});
    write_mapped(image, 0x8065fc, std::uint8_t{0});
    std::array<std::uint8_t, 0x824> game{};
    store(game.data(), 0x558, std::uint32_t{1});
    write_mapped(image, 0x8061ec, reinterpret_cast<std::uintptr_t>(game.data()));

    const std::array probes{
        jump_probe(0x634d0, {0x55,0x8b,0xec,0x64,0xa1,0,0,0,0}, reinterpret_cast<std::uintptr_t>(ignore_checksum_log)),
        jump_probe(0x536616, {0xe8,0xb5,0x0b,0,0}, reinterpret_cast<std::uintptr_t>(finish_ordinary_checksum_probe)),
        jump_probe(0x597ad0, {image + 0x597ad0, image + 0x597ad0 + 8}, reinterpret_cast<std::uintptr_t>(observe_scenario_checksum)),
        jump_probe(0x5c41a0, {image + 0x5c41a0, image + 0x5c41a0 + 8}, reinterpret_cast<std::uintptr_t>(observe_script_checksum)),
        jump_probe(0x63930, {0x55,0x8b,0xec,0x64,0xa1,0,0,0,0}, reinterpret_cast<std::uintptr_t>(ignore_checksum_values)),
        rf::HookRequest{"turn completion fixture return", 0x53fb68, {0xe8,0x93,0xcc,0,0},
                        rf::HookKind::bytes, nullptr, nullptr, {}, {}, {0xc3,0x90,0x90,0x90,0x90}},
        rf::HookRequest{"replay loop fixture return", 0x53f108, {image + 0x53f108, image + 0x53f10d},
                        rf::HookKind::bytes, nullptr, nullptr, {}, {}, {0xc3,0x90,0x90,0x90,0x90}},
    };
    rf::HookManager manager(image, image_size);
    manager.install("solo checksum fixture continuations", probes);
    const auto plans = rf::solo_checksum_plans(host);
    const auto run = [&](unsigned caller, bool reduced) {
        ordinary_checksum_calls = scenario_checksum_calls = script_checksum_calls = 0;
        reinterpret_cast<void(*)()>(host + caller)();
        require(ordinary_checksum_calls == unsigned(!reduced) && scenario_checksum_calls == unsigned(reduced) &&
                script_checksum_calls == unsigned(reduced), "Only the admitted solo checksum may jump to its native scenario and script passes");
    };
    constexpr unsigned turn_tail = 0x53fb63;
    run(turn_tail, false);
    manager.install_additional("solo checksum shortcut", plans);
    run(turn_tail, true);
    game[0x820] = 8; // Recording still uses the solo command path.
    run(turn_tail, true);
    for (const auto& [offset, flag] : std::array{
            std::pair{0x820u, std::uint8_t{4}}, std::pair{0x820u, std::uint8_t{0x10}},
            std::pair{0x821u, std::uint8_t{8}}, std::pair{0x823u, std::uint8_t{8}},
            std::pair{0x55cu, std::uint8_t{1}}}) {
        const auto prior = std::exchange(game[offset], flag);
        run(turn_tail, false);
        game[offset] = prior;
    }
    write_mapped(image, 0xaa51c4, std::uint8_t{1});
    run(turn_tail, false);
    write_mapped(image, 0xaa51c4, std::uint8_t{0});
    write_mapped(image, 0x8065fc, std::uint8_t{1});
    run(turn_tail, false);
    write_mapped(image, 0x8065fc, std::uint8_t{0});
    run(0x53f103, false);
    require(manager.recheck() == 0 && manager.remove("solo checksum shortcut"), "Restore the native solo checksum walk");
    run(turn_tail, false);
    require(manager.remove("solo checksum fixture continuations"), "Restore the solo checksum fixture");
    for (std::size_t index = 0; index < original.size(); ++index)
        write_mapped(image, relocations[index].first, original[index]);
    write_mapped(image, 0x6c543c, original_separator);
    write_mapped(image, 0xaa51c4, original_network_replay);
    write_mapped(image, 0x8065fc, original_tracking);
    write_mapped(image, 0x8061ec, original_game);
    base = previous_probe_base;
}

unsigned feedback_sound_calls{};
std::uintptr_t feedback_lookup_result{};
unsigned __fastcall play_feedback_fixture(void*, void*) { ++feedback_sound_calls; return 7; }

__declspec(naked) void finish_feedback_lookup() {
    __asm { jmp dword ptr [feedback_lookup_result] }
}

void verify_forwarded_order_feedback(std::uint8_t* image, std::size_t image_size) {
    namespace feedback = rf::command_feedback;
    namespace outbox = rf::command_outbox;
    const auto host = reinterpret_cast<std::uintptr_t>(image);
    const auto previous_base = std::exchange(base, host);
    std::array<std::uint8_t, 0x900> game{};
    std::array<std::uint8_t, 0x300> console{};
    std::uint8_t world{}, leaders{};
    store(game.data(), 0x550, 744);
    store(game.data(), 0x558, 1);
    const auto row = 0x44 + seat * 0x8c;
    store(game.data(), row + 0x30, std::uint16_t{1});
    game[row + 0x33] = 2;
    store(console.data(), 0x2a0, seat);
    store(console.data(), 0x298, 2);

    constexpr std::array slots{0x8061ecu, 0x806188u, 0x806210u, 0x806180u};
    const std::array replacements{reinterpret_cast<std::uintptr_t>(game.data()),
        reinterpret_cast<std::uintptr_t>(&world), reinterpret_cast<std::uintptr_t>(console.data()),
        reinterpret_cast<std::uintptr_t>(&leaders)};
    std::array<std::uintptr_t, slots.size()> saved{};
    for (std::size_t i = 0; i < slots.size(); ++i) {
        saved[i] = read_checksum_fixture<std::uintptr_t>(image + slots[i]);
        write_mapped(image, slots[i], replacements[i]);
    }
    const auto playback_rva = outbox::manager_rva + 0x15264;
    const auto saved_playback = image[playback_rva];
    const auto saved_stamp = read_checksum_fixture<std::uint32_t>(image + outbox::stamp_rva);
    const auto saved_package = read_checksum_fixture<std::array<std::uint8_t, 536>>(image + outbox::package_rva);
    write_mapped(image, playback_rva, std::uint8_t{0});

    // Keep the native entry, stack arguments, output call and both native results.
    constexpr unsigned automatic_caller = 0x30062b, manual_caller = 0x2d2cfd;
    const auto caller_return = [&](unsigned caller) {
        const auto* after = image + caller + 7;
        return rf::HookRequest{"feedback fixture return", caller + 7, {*after}, rf::HookKind::bytes,
                               nullptr, nullptr, {}, {}, {0xc3}};
    };
    feedback_lookup_result = host + 0x57f7c3;
    const std::array probes{
        jump_probe(0x57f780, {image + 0x57f780, image + 0x57f787},
                   reinterpret_cast<std::uintptr_t>(finish_feedback_lookup)),
        jump_probe(0x57fb30, {image + 0x57fb30, image + 0x57fb35},
                   reinterpret_cast<std::uintptr_t>(play_feedback_fixture)),
        caller_return(automatic_caller), caller_return(manual_caller),
    };
    rf::HookManager manager(image, image_size);
    manager.install("feedback fixture probes", probes);
    manager.install_additional("forwarded order feedback", feedback::plans());
    feedback::enable();

    constexpr std::array<std::uint8_t, 3> prefix{0x43, 0xa1, 0xb2};
    constexpr std::array<std::uint8_t, 13> body{0x14, 17};
    std::array<std::uint8_t, 536> received{};
    std::uint32_t current_stamp = 900;
    const auto mark = [&] {
        std::array<std::uint8_t, 536> outgoing{};
        store(outgoing.data(), outbox::count_offset, static_cast<std::int16_t>(prefix.size()));
        std::ranges::copy(prefix, outgoing.begin() + outbox::data_offset);
        write_mapped(image, outbox::stamp_rva, current_stamp++);
        write_mapped(image, outbox::package_rva, outgoing);
        const auto id = feedback::before_append(host, host + outbox::package_rva, body);
        require(id != 0, "Record a bounded feedback ticket before native append");
        received = outgoing;
        store(received.data(), 0, current_stamp);
        store(received.data(), 4, seat);
        store(received.data(), outbox::count_offset, static_cast<std::int16_t>(body.size()));
        std::ranges::copy(body, received.begin() + outbox::data_offset + prefix.size());
        return id;
    };
    const auto audio = [&](unsigned caller, bool silent) {
        const auto before = feedback_sound_calls;
        const auto result = reinterpret_cast<unsigned(*)()>(host + caller)();
        require(silent ? result == 0 && feedback_sound_calls == before
                       : result == 7 && feedback_sound_calls == before + 1,
                "Stock result and sound must change only for the exact automatic rejection");
    };
    const auto sound_at = [&](std::size_t offset, bool silent) {
        const feedback::Scope scope{host, reinterpret_cast<std::uintptr_t>(received.data()),
            received.data() + outbox::data_offset + offset, body.size()};
        audio(automatic_caller, silent);
        audio(manual_caller, false);
    };

    RONModBaseForwardedOrderFeedbackV1 starting{};
    require(feedback::read_diagnostics(starting), "Read the current process counters with the feedback service active");
    audio(automatic_caller, false);
    feedback_lookup_result = host + 0x57f7cd;
    audio(automatic_caller, true);
    feedback_lookup_result = host + 0x57f7c3;
    RONModBaseForwardedOrderFeedbackV1 after_requests{};
    require(feedback::read_diagnostics(after_requests) && after_requests.requested == starting.requested + 2 &&
            after_requests.muted == starting.muted,
            "Both native requests must count, including no available variant, without counting a mute");
    feedback::after_append(mark(), true);
    sound_at(0, false);
    store(received.data(), 4, seat - 1);
    sound_at(prefix.size(), false);
    store(received.data(), 4, seat);
    sound_at(prefix.size(), true);
    sound_at(prefix.size(), false);
    feedback::after_append(mark(), false);
    sound_at(prefix.size(), false);
    feedback::after_append(mark(), true);
    received[outbox::data_offset + 1] ^= 1;
    sound_at(prefix.size(), false);

    feedback::after_append(mark(), true);
    game[0x820] = 0x10;
    sound_at(prefix.size(), false);
    game[0x820] = 0;
    store(game.data(), 0x550, 1000);
    sound_at(prefix.size(), false);

    const auto immediate = mark();
    sound_at(prefix.size(), true);
    feedback::after_append(immediate, true);
    sound_at(prefix.size(), false);
    RONModBaseForwardedOrderFeedbackV1 totals{};
    require(feedback::read_diagnostics(totals) && totals.requested == starting.requested + 22 &&
            totals.muted == starting.muted + 2,
            "Only two actual output calls were muted, including the synchronous Immediate path");
    require(manager.recheck() == 0 && manager.remove("forwarded order feedback"), "Remove the optional audio hook");
    feedback::after_append(mark(), true);
    sound_at(prefix.size(), false);
    feedback::enable(false);
    require(!feedback::read_diagnostics(totals), "Do not publish counters for an unavailable feedback service");
    require(manager.remove("feedback fixture probes"), "Restore the native audio fixture probes");

    write_mapped(image, playback_rva, saved_playback);
    write_mapped(image, outbox::stamp_rva, saved_stamp);
    write_mapped(image, outbox::package_rva, saved_package);
    for (std::size_t i = 0; i < slots.size(); ++i) write_mapped(image, slots[i], saved[i]);
    base = previous_base;
}

void verify_shared_replay_plans(std::uint8_t* image, const rf::BuildIdentity& identity) {
    const auto host = reinterpret_cast<std::uintptr_t>(image);
    // The test maps an executable rather than running the loader's entry point.
    write_mapped(image, decode_site + 7, host + current_game);
    write_mapped(image, 0x53eecc, host + 0xaa51c4);
    write_mapped(image, 0x5432b8, host + current_game);
    write_mapped(image, 0x552e16, host + 0xae12e4);
    write_mapped(image, 0x1ad7bc, host + 0x8c21b0);
    write_mapped(image, 0x5bf2d9, host + 0x88cbb0);

    const auto session = +[]() noexcept -> rf::replay_archive::Session { return {}; };
    const auto validate = +[](std::span<const std::uint8_t>) noexcept { return true; };
    const std::array registrations{Registration{kind, version, record, validate}};
    const rf::replay_playback::PackageEnvironment packages{
        {}, false, false, std::make_shared<const rf::mods::GameplayInventory>()};
    auto plans = rf::mod_observation::hooks(identity);
    const auto append = [&](auto group) {
        std::ranges::move(group, std::back_inserter(plans));
    };
    append(rf::host_commands::plans(host, registrations));
    append(rf::replay_playback::plans(host, session, registrations, nullptr, packages));
    append(rf::replay_recording::reserve_plans(host, session));
    append(rf::replay_playback::setup_script_plans(host));
    append(rf::object_lifetimes::plans());
    append(rf::object_lifetimes::world_start_plans(host));
    rf::SimulationStateDispatch simulation_state;
    append(simulation_state.plans(host));
    rf::HookManager manager(image, identity.image_size);
    require(std::ranges::count(plans, rf::replay_playback::wide_string_assign_rva, &rf::HookRequest::rva) == 1,
            "Replay recording and fresh setup must share one guarded native string assignment");
    manager.install("shared replay and simulation", plans);
    require(manager.count() == plans.size() && manager.recheck() == 0,
            "Replay, mod observation and simulation hooks could not share one validated image");
    require(manager.remove("shared replay and simulation") && manager.count() == 0,
            "The combined replay and simulation plan did not restore its sites");
}

std::uint32_t __stdcall validate_replay_service(void*, const std::uint8_t* body, std::uint32_t length) {
    return length == 1 && body[0] == 42;
}

std::uint32_t __stdcall execute_replay_service(void* context, std::uint32_t noted_stamp, std::int32_t noted_seat,
                                              const std::uint8_t* body, std::uint32_t length) {
    if (noted_stamp != stamp || noted_seat != seat || !validate_replay_service(nullptr, body, length)) return 0;
    ++*static_cast<unsigned*>(context);
    return 1;
}

void verify_replay_service(Package& package, const unsigned& calls) {
    constexpr std::array<std::uint8_t, 1> body{42};
    const auto frame = std::span{package.cursor(), std::size_t{64}};
    const auto size = rf::host_commands::encode(0x71, 2, body, frame);
    package.remaining(static_cast<std::int16_t>(size));
    require(package.invoke(package.cursor()) == -999 && calls == 0,
            "The replay-only SDK executed a command in an unadmitted live packet");
}

std::uintptr_t admitted_network_game;
int fixture_host_seat = seat + 1;
char active_digest = 'a';

std::uint32_t __stdcall read_scoped_agreement(std::uintptr_t game, char* output, std::uint32_t size) noexcept {
    if (!admitted_network_game || game != admitted_network_game || !output ||
        size != rf::multiplayer_fingerprint::simulation_digest_size) return 0;
    std::memset(output, active_digest, size);
    return 1;
}

std::uint32_t __stdcall read_fixture_host_authority(std::uintptr_t game,
    rf::multiplayer_fingerprint::HostAuthority* role) noexcept {
    if (game != admitted_network_game) return 0;
    *role = {fixture_host_seat, 0};
    return 1;
}

struct PluginCommandProbe {
    unsigned validations{};
    unsigned runs{};
    std::int32_t frame{-1};
    std::uint64_t generation{};
    std::uint64_t wrong_type{};
};

std::uint32_t __stdcall validate_simulation_plugin(void* context, const std::uint8_t* bytes, std::uint32_t length) {
    ++static_cast<PluginCommandProbe*>(context)->validations;
    return length == 1 && bytes[0] == 42;
}

std::uint32_t __stdcall execute_simulation_plugin(void* context, std::uint32_t incoming_stamp, std::int32_t incoming_seat,
    std::int32_t frame, const std::uint8_t* bytes, std::uint32_t length) {
    auto& probe = *static_cast<PluginCommandProbe*>(context);
    ++probe.runs;
    probe.frame = frame;
    std::uint32_t occupants{};
    const RONModBaseGarrisonObjectV1 identity{seat, 0, 0xfffc};
    probe.generation = rf::SimulationDispatch::read_building_generation(&identity, 447);
    probe.wrong_type = rf::SimulationDispatch::read_building_generation(&identity, 446);
    return incoming_stamp == stamp && incoming_seat == seat && length == 1 && bytes[0] == 42 &&
        rf::SimulationDispatch::read_garrison(seat, 0, 0xfffc, nullptr, 0, &occupants) == RONMODBASE_READ_GARRISON_OK;
}

void verify_simulation_command_scope(std::uint8_t* image) {
    constexpr unsigned world_slot = 0x806188;
    constexpr unsigned console_slot = 0x806210;
    constexpr unsigned object_tables_slot = 0x80618c;
    constexpr unsigned use_mp_playback_rva = 0xa8ff60 + 0x15264;
    constexpr std::uint8_t scoped_kind = 0x72;
    const auto original_pointer = [image](unsigned rva) {
        std::uintptr_t value{};
        std::memcpy(&value, image + rva, sizeof value);
        return value;
    };
    const auto original_world = original_pointer(world_slot);
    const auto original_console = original_pointer(console_slot);
    const auto original_tables = original_pointer(object_tables_slot);
    const auto original_game = original_pointer(current_game);
    const auto original_playback = image[use_mp_playback_rva];
    write_mapped(image, use_mp_playback_rva, std::uint8_t{0});

    struct State {
        unsigned calls{};
        std::int32_t received_frame{-1};
        int received_seat{-1};
        std::uint32_t received_stamp{};
        std::uint32_t query_result{};
        std::uint32_t garrison_result{};
        std::uint32_t occupants{};
    };
    static State state;
    state = {};
    constexpr std::array registrations{Registration{scoped_kind, version,
        [](const Context& context, std::span<const std::uint8_t> bytes) noexcept {
            ++state.calls;
            state.received_frame = context.simulation_frame;
            state.received_seat = context.seat;
            state.received_stamp = context.stamp;
            state.query_result = rf::SimulationDispatch::queue_message(seat, "test", 4);
            state.occupants = 999;
            state.garrison_result = rf::SimulationDispatch::read_garrison(seat, 0, 0xfffc, nullptr, 0, &state.occupants);
            return bytes.size() == 1 && bytes.front() == 42;
        }, nullptr, {}, true}};
    rf::host_commands::configure(registrations);

    std::array<std::uint8_t, 0x900> game{};
    std::array<std::uint8_t, 0x140> world{};
    std::array<std::uint8_t, 0x300> console{};
    std::uint8_t cell{};
    store(world.data(), 0, 1);
    store(world.data(), 4, 1);
    store(world.data(), 8, 1);
    store(world.data(), 0x134, &cell);
    store(console.data(), 0x298, seat + 1);
    store(game.data(), 0x550, 744);
    store(game.data(), 0x558, 1);
    write_mapped(image, current_game, game.data());
    write_mapped(image, world_slot, world.data());
    write_mapped(image, console_slot, console.data());
    std::array<std::uint8_t, 0x200> object_tables{};
    std::array<std::uint8_t, 0x32> building{};
    std::array<std::uint8_t, 8> build_type{};
    const std::array<const void*, 1> entries{building.data()};
    store(building.data(), 8, std::uint8_t{1});
    store(building.data(), 9, std::uint8_t{seat});
    store(building.data(), 0x28, std::int16_t{-1});
    store(building.data(), 0x30, std::uint16_t{0xfffc});
    store(building.data(), 0, base + 0x742174);
    store(building.data(), 0x10, std::uint32_t{0x63637});
    store(building.data(), 0x14, std::uint32_t{0x63637});
    store(building.data(), 0x18, build_type.data());
    store(build_type.data(), 4, std::int32_t{447});
    auto& lifetimes = rf::object_lifetimes::live_state();
    lifetimes.begin_new_world();
    require(lifetimes.record(seat, 0, 0xfffc), "Register the Airbase UID in the checked world");
    store(object_tables.data(), 0x1f4, 1);
    auto* const owner_table = object_tables.data() + 4 + seat * 0x1c;
    store(owner_table, 4, 1);
    store(owner_table, 8, 1);
    store(owner_table, 0x10, entries.data());
    write_mapped(image, object_tables_slot, object_tables.data());

    Package package;
    constexpr std::array<std::uint8_t, 1> payload{42};
    const auto size = rf::host_commands::encode(scoped_kind, version, payload, {package.cursor(), 64});
    require(size == 6, "Scoped record produced an unexpected size");
    const auto invoke = [&](int padding, bool complete) {
        simulated_pad = padding;
        package.remaining(static_cast<std::int16_t>(size + (complete ? padding : 0)));
        return package.invoke(package.cursor());
    };
    const auto sdk_unavailable = [] {
        std::uint32_t count{};
        return rf::SimulationDispatch::queue_message(seat, "test", 4) == RONMODBASE_SIMULATION_MESSAGE_UNAVAILABLE &&
            rf::SimulationDispatch::read_garrison(seat, 0, 0xfffc, nullptr, 0, &count) == RONMODBASE_READ_GARRISON_UNAVAILABLE;
    };

    require(sdk_unavailable() && invoke(2, false) == -999 && state.calls == 0,
            "A record with missing native padding must not open the simulation scope");
    require(invoke(2, true) == 8 && state.calls == 1 && state.received_frame == 744 &&
        state.received_seat == seat && state.received_stamp == stamp &&
        state.query_result == RONMODBASE_SIMULATION_MESSAGE_OTHER_PLAYER &&
        state.garrison_result == RONMODBASE_READ_GARRISON_OK && state.occupants == 0 && sdk_unavailable(),
        "The handler may query the current frame and use simulation services only during execution");

    store(game.data(), 0x558, 0);
    require(invoke(0, true) == -999 && state.calls == 1, "A world that is closing cannot open a command scope");
    store(game.data(), 0x558, 1);
    store(game.data(), 0x821, std::uint8_t{8});
    require(invoke(0, true) == -999 && state.calls == 1, "The editor cannot open a command scope");
    store(game.data(), 0x821, std::uint8_t{0});
    store(world.data(), 8, 2);
    require(invoke(0, true) == -999 && state.calls == 1, "An inconsistent map cannot expose simulation services");
    store(world.data(), 8, 1);

    static std::uint8_t* pending_game;
    pending_game = game.data();
    after_decode_probe = []() noexcept { store(pending_game, 0x550, 745); };
    require(invoke(0, true) == -999 && state.calls == 1,
            "Advancing the simulation between decode and apply invalidates the pending record");
    after_decode_probe = nullptr;
    pending_game = nullptr;

    store(game.data(), 0x820, std::uint8_t{4});
    require(invoke(1, true) == -999 && state.calls == 1, "Multiplayer requires a fingerprint provider");
    rf::host_commands::bind_network_simulation(read_scoped_agreement);
    admitted_network_game = reinterpret_cast<std::uintptr_t>(world.data());
    require(invoke(1, true) == -999 && state.calls == 1, "An agreement for another game cannot be used");
    admitted_network_game = reinterpret_cast<std::uintptr_t>(game.data());
    require(invoke(1, true) == 7 && state.calls == 2 && state.received_frame == 745 && sdk_unavailable(),
            "A confirmed multiplayer game can execute the scoped record after padding");

    after_decode_probe = []() noexcept { active_digest = 'b'; };
    require(invoke(1, true) == -999 && state.calls == 2, "A new multiplayer digest invalidates a pending record");
    after_decode_probe = []() noexcept { admitted_network_game = 0; };
    require(invoke(1, true) == -999 && state.calls == 2, "Revoking the agreement before apply blocks the record");
    after_decode_probe = nullptr;

    store(game.data(), 0x820, std::uint8_t{0x10});
    require(invoke(0, true) == -999 && state.calls == 2, "The native playback flag cannot run a live command");
    store(game.data(), 0x820, std::uint8_t{0});
    write_mapped(image, use_mp_playback_rva, std::uint8_t{1});
    require(invoke(0, true) == -999 && state.calls == 2, "The native replay-forwarding mode also requires archive admission");
    write_mapped(image, use_mp_playback_rva, std::uint8_t{0});

    constexpr std::array admitted{rf::host_commands::Schema{scoped_kind, version}};
    store(game.data(), 0x820, std::uint8_t{0x14});
    rf::host_commands::begin_replay({});
    require(invoke(1, true) == -999 && state.calls == 2, "A stock replay cannot execute a scoped host command");
    rf::host_commands::end_replay();
    rf::host_commands::begin_replay(admitted);
    after_decode_probe = []() noexcept {
        constexpr std::array schema{rf::host_commands::Schema{scoped_kind, version}};
        rf::host_commands::end_replay();
        rf::host_commands::begin_replay(schema);
    };
    require(invoke(1, true) == -999 && state.calls == 2, "Reopening an archive invalidates the old reader's record");
    after_decode_probe = nullptr;
    require(invoke(1, true) == 7 && state.calls == 3 && state.received_frame == 745 && sdk_unavailable(),
            "An admitted archive uses the same scoped dispatch without taking the live session path");
    rf::host_commands::end_replay();
    rf::host_commands::bind_network_simulation(nullptr);
    active_digest = 'a';

    PluginCommandProbe probe;
    const RONModBaseSimulationCommandV1 plugin{sizeof(plugin), scoped_kind, version,
        validate_simulation_plugin, execute_simulation_plugin, &probe};
    const std::array plugin_records{Registration{scoped_kind, version, nullptr, nullptr, {}, false, plugin}};
    rf::host_commands::configure(plugin_records);
    store(game.data(), 0x820, std::uint8_t{0});
    require(invoke(0, true) == -999 && probe.validations == 0 && probe.runs == 0,
            "An unready recording path keeps registered plugin commands off the live path");
    rf::host_commands::enable_live_plugin_commands(true);
    package.cursor()[5] = 77;
    require(invoke(0, true) == -999 && probe.validations == 1 && probe.runs == 0,
            "Reject a malformed plugin body before calling execute");
    package.cursor()[5] = 42;
    require(invoke(0, true) == 6 && probe.validations == 2 && probe.runs == 1 && probe.frame == 745 &&
        probe.generation == 1 && probe.wrong_type == 0 && sdk_unavailable(),
            "Use the public callback ABI with native seat, stamp, frame, context and simulation SDK");
    after_decode_probe = []() noexcept { rf::host_commands::enable_live_plugin_commands(false); };
    require(invoke(0, true) == -999 && probe.runs == 1,
            "Live registration must still be enabled after native padding");
    after_decode_probe = nullptr;

    store(game.data(), 0x820, std::uint8_t{0x10});
    rf::host_commands::begin_replay(admitted);
    require(lifetimes.record(seat, 0, 0xfffc), "Assign the same native UID to a new Airbase in the same slot");
    require(invoke(0, true) == 6 && probe.runs == 2 && probe.frame == 745 && probe.generation == 2 && sdk_unavailable(),
            "A declared archive can execute the same public subscription with live commands off");
    rf::host_commands::end_replay();

    namespace host = rf::host_commands;
    namespace memory = rf::host_virtual_address_space;
    const auto& memory_command = host::host_virtual_address_space_command();
    const auto& memory_checkpoint = host::host_virtual_address_space_checkpoint();
    const std::array memory_records{Registration{memory::kind, memory::version, nullptr, nullptr, {}, false, memory_command}};
    host::configure(memory_records);
    host::enable_host_virtual_address_space();
    host::enable_live_plugin_commands(true);
    host::bind_network_simulation(read_scoped_agreement);
    admitted_network_game = reinterpret_cast<std::uintptr_t>(game.data());
    fixture_host_seat = seat + 1;
    host::bind_host_authority(read_fixture_host_authority);
    const auto read_sample = [&](RONModBaseHostVirtualAddressSpaceV1& result) {
        return rf::SimulationDispatch::apply_command(base, rf::SimulationDispatch::command_world(base),
            [](void* output, std::int32_t) noexcept {
                return host::read_host_virtual_address_space(static_cast<RONModBaseHostVirtualAddressSpaceV1*>(output)) == 1;
            }, &result);
    };
    RONModBaseHostVirtualAddressSpaceV1 snapshot{sizeof(snapshot), 98, 99};
    require(!host::read_host_virtual_address_space(&snapshot) && snapshot.status == 98 && snapshot.occupied_mib == 99,
        "Address-space SDK must leave output untouched outside the owning simulation callback");
    memory_checkpoint.restore(nullptr, 0);
    store(game.data(), 0x820, std::uint8_t{4});
    auto unknown_size = snapshot;
    --unknown_size.size;
    require(!read_sample(unknown_size) && unknown_size.status == 98 && unknown_size.occupied_mib == 99,
        "An incorrect public address-space structure size leaves output untouched");

    const auto play_sample = [&](memory::Sample sample) {
        const auto body = memory::encode(sample);
        const auto used = host::encode(memory::kind, memory::version, body, {package.cursor(), 64});
        package.remaining(static_cast<std::int16_t>(used));
        simulated_pad = 0;
        return package.invoke(package.cursor());
    };
    constexpr memory::Sample measured{RONMODBASE_HOST_VIRTUAL_ADDRESS_SPACE_MEASURED, 3200};
    constexpr memory::Sample failed{RONMODBASE_HOST_VIRTUAL_ADDRESS_SPACE_MEASUREMENT_FAILED, 0};
    require(play_sample(measured) == 10 && read_sample(snapshot) &&
        snapshot.status == RONMODBASE_HOST_VIRTUAL_ADDRESS_SPACE_WAITING && !snapshot.occupied_mib,
        "A structurally valid record from a guest cannot set the address-space observation");
    fixture_host_seat = seat;
    require(play_sample(measured) == 10 && read_sample(snapshot) && snapshot.status == measured.status &&
        snapshot.occupied_mib == measured.occupied_mib,
        "All peers must commit the same admitted host record even when local publication is disabled");

    std::array<std::uint8_t, memory::sample_size> saved_sample{};
    require(memory_checkpoint.write(saved_sample.data(), saved_sample.size()) &&
        memory_checkpoint.validate(saved_sample.data(), saved_sample.size()) && memory::decode(saved_sample) == measured,
        "Checkpoint must store the last applied sample");
    store(game.data(), 0x820, std::uint8_t{0});
    require(read_sample(snapshot) && snapshot.occupied_mib == measured.occupied_mib,
        "A formerly multiplayer game preserves its admitted state while holding after host loss");
    store(game.data(), 0x820, std::uint8_t{4});
    host::bind_host_authority(nullptr);
    require(!read_sample(snapshot) && snapshot.occupied_mib == measured.occupied_mib,
        "An unavailable multiplayer authority is distinct from a measured failure");

    host::begin_replay({});
    require(!read_sample(snapshot) && play_sample(failed) == -999,
        "A native-only playback neither reads nor applies the address-space schema");
    memory_checkpoint.restore(saved_sample.data(), saved_sample.size());
    host::begin_replay({}, true);
    require(read_sample(snapshot) && snapshot.occupied_mib == measured.occupied_mib,
        "A verified archive can restore a saved observation without a subsequent memory command");
    constexpr std::array memory_schemas{host::Schema{memory::kind, memory::version}};
    host::begin_replay(memory_schemas, true);
    require(play_sample(failed) == 10 && read_sample(snapshot) && snapshot.status == failed.status && !snapshot.occupied_mib,
        "A declared replay applies a recorded failed measurement without a live producer");
    host::end_replay();
    host::enable_live_plugin_commands(false);
    host::bind_network_simulation(nullptr);
    memory_checkpoint.restore(nullptr, 0);
    write_mapped(image, use_mp_playback_rva, original_playback);
    write_mapped(image, current_game, original_game);
    write_mapped(image, world_slot, original_world);
    write_mapped(image, console_slot, original_console);
    write_mapped(image, object_tables_slot, original_tables);
    lifetimes.invalidate();
}

void verify(std::uint8_t* image, std::size_t image_size) {
    base = reinterpret_cast<std::uintptr_t>(image);
    stock_exit = base + stock_return;
    pad_decode = base + apply_padding;
    write_mapped(image, current_game, game_marker);

    // Rebase the original absolute MOV operand in the private SEC_IMAGE view if necessary.
    write_mapped(image, decode_site + 7, base + current_game);
    std::vector<std::uint8_t> switch_instruction{0xff, 0x24, 0x85, 0, 0, 0, 0};
    std::memcpy(switch_instruction.data() + 3, image + stock_switch + 3, 4);
    const std::array probes{
        jump_probe(after_decode, {0x8b, 0xd0, 0x89, 0x55, 0xd4},
                   reinterpret_cast<std::uintptr_t>(native_resume)),
        jump_probe(after_padding, {0x66, 0x29, 0x07, 0x89, 0x75, 0xe4},
                   reinterpret_cast<std::uintptr_t>(complete_command)),
        jump_probe(leave_decoder, {0x8b, 0x45, 0xec, 0xc7, 0x40, 0x08, 0, 0, 0, 0},
                   reinterpret_cast<std::uintptr_t>(native_abort)),
        jump_probe(stock_switch, std::move(switch_instruction),
                   reinterpret_cast<std::uintptr_t>(observe_native_stock)),
    };
    unsigned replay_service_calls{};
    const std::array registrations{Registration{kind, version, record},
        Registration{0x71, 2, nullptr, nullptr, {sizeof(RONModBaseReplayCommandV1), 0x71, 2,
                                               validate_replay_service, execute_replay_service, &replay_service_calls}}};
    const auto bridge = rf::host_commands::plans(base, registrations);
    const std::array duplicates{registrations.front(), registrations.front()};
    bool rejected_duplicate = false;
    try {
        rf::host_commands::plans(base, duplicates);
    } catch (const std::invalid_argument&) {
        rejected_duplicate = true;
    }
    require(rejected_duplicate, "Two owners claimed the same command kind and version");
    rf::HookManager manager(image, image_size);
    const auto spell_dependencies = rf::selection_spell_receive::guards();
    manager.install_additional("named caster dependencies", spell_dependencies);
    manager.install("host command probes", probes);
    manager.install_additional("host command decoder", bridge);
    require(manager.recheck() == 0, "Mapped host command bridge guards failed recheck");

    Package package;
    verify_records(package);
    verify_rejections(package);
    verify_exact_capacity(package);
    verify_nested_frames();
    verify_replay_schema_scope(package);
    verify_replay_service(package, replay_service_calls);
    constexpr std::array declared{rf::host_commands::Schema{0x71, 2}};
    rf::host_commands::begin_replay(declared);
    package.remaining(6);
    require(package.invoke(package.cursor()) == 6 && replay_service_calls == 1,
            "The admitted replay service did not receive the validated body and native seat and stamp");
    package.cursor()[5] = 43;
    package.remaining(6);
    require(package.invoke(package.cursor()) == -999 && replay_service_calls == 1,
            "A malformed replay service body reached its execution callback");
    rf::host_commands::end_replay();
    verify_simulation_command_scope(image);
    require(stack_errors == 0, "Decoder bridge changed the native stack depth");

    require(manager.remove("host command decoder") && manager.remove("host command probes") &&
            manager.remove("named caster dependencies"),
            "Host command fixture rollback failed");
    const auto restored = [&](const auto& group) {
        for (const auto& hook : group)
            require(std::equal(hook.expected.begin(), hook.expected.end(), image + hook.rva),
                    "Rollback failed to restore a native command instruction");
    };
    restored(bridge);
    restored(probes);
    restored(spell_dependencies);
}

template<class T>
T load(std::uintptr_t memory, std::size_t offset) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(memory + offset), sizeof(value));
    return value;
}

std::uintptr_t native_assign_uid;

__declspec(naked) int assign_uid(void*, void*) {
    __asm {
        push edi
        mov edi, [esp + 8]
        mov ecx, [esp + 12]
        jmp dword ptr [native_assign_uid]
    }
}

__declspec(naked) void finish_uid_assignment() {
    __asm {
        pop edi
        ret
    }
}

void verify_native_lifetime_observer(std::uint8_t* image, std::size_t image_size) {
    namespace lifetimes = rf::object_lifetimes;
    native_assign_uid = base + 0x2477a7;
    const std::array probes{jump_probe(0x2477c2, {0x85, 0xc0, 0x74, 0x36, 0x68, 0x80, 0xff, 0x41, 0x00},
        reinterpret_cast<std::uintptr_t>(finish_uid_assignment))};
    auto rebased_probes = probes;
    // The following push operand belongs to the original executable's relocation table.
    std::memcpy(rebased_probes.front().expected.data() + 5, image + 0x2477c7, sizeof(std::uintptr_t));
    const auto observer = lifetimes::plans();
    rf::HookManager manager(image, image_size);
    manager.install("lifetime fixture probe", rebased_probes);
    manager.install_additional("object lifetimes", observer);
    auto& state = lifetimes::live_state();
    state.begin_new_world();

    std::array<std::uint8_t, 0x48> object{};
    std::array<std::uint8_t, 0x1d6> pool{};
    store(object.data(), 9, std::uint8_t{9});
    store(object.data(), 0x0a, std::int16_t{32767});
    store(object.data(), 0x32, std::uint16_t{37});
    store(object.data(), 0x44, 315);
    store(pool.data(), 0x1d4, std::uint16_t{0xffff});
    require(assign_uid(object.data(), pool.data()) == 315 &&
            load<std::uint16_t>(reinterpret_cast<std::uintptr_t>(object.data()), 0x32) == 0 &&
            load<std::uint16_t>(reinterpret_cast<std::uintptr_t>(pool.data()), 0x1d4) == 0 &&
            state.generation(9, 32767, 0xffff) == 1,
            "Native UID assignment, wrap and stock continuation must survive lifetime observation");
    require(assign_uid(object.data(), pool.data()) == 315 && state.generation(9, 32767, 0) == 2 &&
            state.generation(9, 32767, 0xffff) == 0, "A reused native slot must retire its previous identity");
    state.invalidate();
    require(assign_uid(object.data(), pool.data()) == 315 && state.generation(9, 32767, 1) == 0,
            "Native assignment must continue while no tracked world is admitted");
    require(manager.remove("object lifetimes") && manager.remove("lifetime fixture probe"),
            "Native lifetime observer fixture rollback failed");
}

struct WorldInitProbe {
    int loading;
    int scenario;
    int result;
    bool called{};
    std::array<std::uint8_t, 0x822> game_storage{};
};

int __fastcall inspect_world_init(WorldInitProbe* probe, void*, int loading, int scenario, int editor) {
    auto& state = rf::object_lifetimes::live_state();
    require(loading == probe->loading && scenario == probe->scenario && editor == 0,
            "The world initializer changed the native argument order or values");
    require(state.generation(5, 120, 10) == 0 && state.checksum() == 0 && state.snapshot_size() == 0,
            "A world in initialization must not expose an old identity or a partial snapshot");
    rf::SimulationStateDispatch state_dispatch;
    state_dispatch.enable_object_lifetimes(state, rf::SimulationStateDispatch::LifetimeCheckpoints::optional);
    require(state.record(5, 119, 9) == (loading == 0), "Only a fresh initializer can track pre-close references");
    state_dispatch.reset(true);
    require(state.record(5, 120, 10) == (loading == 0) && state.generation(5, 120, 10) == 0,
            "Preinitialization must track a fresh world and ignore save preparation");
    probe->called = true;
    return probe->result;
}

__declspec(naked) int invoke_world_init(std::uintptr_t, WorldInitProbe*, int) {
    __asm {
        push edi
        mov edi, [esp + 12]
        mov eax, [esp + 16]
        jmp dword ptr [esp + 8]
    }
}

__declspec(naked) void finish_world_init() {
    __asm {
        pop edi
        ret
    }
}

struct MapTargetProbe {
    bool consume{};
    int calls{};
    RONModBaseMapTargetInputV1 input{};
};

const char* __stdcall observe_map_target(void* context, const RONModBaseMapTargetInputV1* input) {
    auto& probe = *static_cast<MapTargetProbe*>(context);
    ++probe.calls;
    probe.input = *input;
    return probe.consume ? "" : nullptr;
}

struct NativeMapTargetProbe {
    enum class Output { flight, position, missing_object, unchecked_generation, replaced_object };
    RONModBaseMapTargetInputV2 input{};
    Output output{};
    std::uint8_t* target{};
    unsigned calls{}, stock_checks{};
    bool mask_passed{}, accepted{}, followup_consumed{}, unrelated_passed{};
};

NativeMapTargetProbe* native_map_target_probe{};
unsigned stock_map_group_appends{}, stock_map_command_appends{};

__declspec(naked) void native_map_group_append_probe() {
    __asm {
        inc stock_map_group_appends
        mov eax, 7
        mov esp, ebp
        pop ebp
        ret 4
    }
}

__declspec(naked) void native_map_command_append_probe() {
    __asm {
        inc stock_map_command_appends
        mov eax, 7
        pop edi
        pop esi
        mov esp, ebp
        pop ebp
        ret 8
    }
}

std::uint32_t __stdcall arm_native_map_target(void*, const RONModBaseMapTargetInputV1*) {
    return RONMODBASE_MAP_CAPTURE_SELECTION | RONMODBASE_MAP_CAPTURE_SELECTION_FOLLOWUPS;
}

const char* __stdcall finish_native_map_target(void* context, const RONModBaseMapTargetInputV2* input) {
    auto& probe = *static_cast<NativeMapTargetProbe*>(context);
    ++probe.calls;
    probe.input = *input;
    return "";
}

void __fastcall inspect_native_right_click(void*, void*) {
    using Output = NativeMapTargetProbe::Output;
    auto& probe = *native_map_target_probe;
    ++probe.stock_checks;
    const auto primary = rf::selection_orders::primary_group(base, 2);
    auto* const package = reinterpret_cast<void*>(base + rf::command_outbox::package_rva);
    using NativeGroupAppend = int (__thiscall *)(void*, const void*);
    using NativeCommandAppend = int (__thiscall *)(void*, const std::uint8_t*, std::int16_t);
    const auto group_entry = reinterpret_cast<NativeGroupAppend>(base + rf::group_append::entry_rva);
    const auto command_entry = reinterpret_cast<NativeCommandAppend>(base + rf::group_append::command_entry_rva);
    const auto emit = [&](auto& body, std::uintptr_t group) {
        return group_entry(package, reinterpret_cast<void*>(group)) == 7 &&
            command_entry(package, body.data(), static_cast<std::int16_t>(body.size())) == 1;
    };
    std::array<std::uint8_t, 9> unitmask{0x20};
    store(unitmask.data(), 1, 0x40000);
    store(unitmask.data(), 5, 1);
    probe.mask_passed = !emit(unitmask, primary);
    std::array<std::uint8_t, 25> flight{0x1c};
    store(flight.data(), 1, probe.output == Output::missing_object ? 999 :
        probe.output == Output::unchecked_generation ? 122 : 120);
    store(flight.data(), 5, 5);
    store(flight.data(), 13, 1);
    std::array<std::uint8_t, 17> point{0x16};
    store(point.data(), 1, 370);
    store(point.data(), 5, 510);
    probe.accepted = probe.output == Output::position ? emit(point, primary) : emit(flight, primary);
    probe.followup_consumed = probe.accepted && emit(point, primary);
    probe.unrelated_passed = !emit(point, primary + 1);
    if (probe.output == Output::replaced_object) store(probe.target, 0x30, std::uint16_t{99});
}

std::uintptr_t main_target_cleanup{}, minimap_target_exit{};
unsigned stock_main_target_calls{}, stock_minimap_target_calls{};

__declspec(naked) void native_main_target_probe() {
    __asm {
        inc stock_main_target_calls
        jmp dword ptr [main_target_cleanup]
    }
}

__declspec(naked) void native_minimap_target_probe() {
    __asm {
        inc stock_minimap_target_calls
        jmp dword ptr [minimap_target_exit]
    }
}

SHORT WINAPI mock_map_key_state(int) { return 0; }

// Enter at the audited instruction with the register/stack contract of the
// stock Right-Up method. Native cleanup restores our saved nonvolatiles.
__declspec(naked) void __stdcall invoke_map_target(std::uintptr_t, void*, int, int) {
    __asm {
        push ebp
        mov ebp, esp
        push 0
        push 0
        push offset resumed
        push ebp
        mov ebp, esp
        sub esp, 20h
        push esi
        push edi
        mov eax, [ebp]
        mov edx, [eax + 0ch]
        mov [esp + 0ch], edx
        mov esi, [eax + 10h]
        mov edi, [eax + 14h]
        jmp dword ptr [eax + 8]
    resumed:
        pop ebp
        ret 16
    }
}

void verify_map_target_input(rf::HookManager& manager, std::uint8_t* image, std::uint8_t* console,
    std::uint8_t* target) {
    using namespace rf::map_target_input;
    constexpr unsigned active_minimap = 0xa399ac, current_options = 0x806204, preferences = 0xacd064;
    constexpr unsigned key_state_slot = 0x6c53e8, key_state_reference = 0x4c7263;
    constexpr unsigned native_click = 0x3c4e70;
    constexpr unsigned after_group_start = rf::group_append::entry_rva + 5;
    constexpr unsigned after_command_start = rf::group_append::command_entry_rva + 10;
    constexpr unsigned building_range_end = 0x8ab304;
    const auto old_map = load<std::uintptr_t>(base, active_minimap);
    const auto old_options = load<std::uintptr_t>(base, current_options);
    const auto old_preferences = load<unsigned>(base, preferences);
    const auto old_key_state = load<std::uintptr_t>(base, key_state_slot);
    const auto old_reference = load<std::uintptr_t>(base, key_state_reference);
    const auto old_range_end = load<int>(base, building_range_end);
    std::array<std::uint8_t, 0x28> options{};
    std::uint32_t map{};
    write_mapped(image, active_minimap, &map);
    write_mapped(image, current_options, options.data());
    write_mapped(image, preferences, 0u);
    write_mapped(image, key_state_slot, &mock_map_key_state);
    write_mapped(image, key_state_reference, base + key_state_slot);
    write_mapped(image, building_range_end, 124);
    main_target_cleanup = base + 0x3cd8c8;
    minimap_target_exit = base + 0x4c76e7;
    stock_main_target_calls = stock_minimap_target_calls = 0;
    auto minimap_probe = jump_probe(0x4c7267, {0x98,0x33,0xc9,0xc1,0xe8,0x08},
                                   reinterpret_cast<std::uintptr_t>(native_minimap_target_probe));
    auto main_probe = jump_probe(0x3cd5aa, {0xa1,0,0,0,0}, reinterpret_cast<std::uintptr_t>(native_main_target_probe));
    std::memcpy(main_probe.expected.data() + 1, image + 0x3cd5ab, sizeof(std::uintptr_t));
    const std::array probes{std::move(main_probe), std::move(minimap_probe),
        jump_probe(native_click, {image + native_click, image + native_click + 5},
            reinterpret_cast<std::uintptr_t>(inspect_native_right_click)),
        jump_probe(after_group_start, {image + after_group_start, image + after_group_start + 5},
            reinterpret_cast<std::uintptr_t>(native_map_group_append_probe)),
        jump_probe(after_command_start, {image + after_command_start, image + after_command_start + 5},
            reinterpret_cast<std::uintptr_t>(native_map_command_append_probe))};
    const auto sites = Dispatch::plans(base);
    manager.install_additional("map target native fixture probes", probes);
    manager.install_additional("map target gesture", sites);
    const std::array native_guard{Dispatch::native_target_guard()};
    manager.install_additional("map target native call", native_guard);
    auto append_entries = std::array{rf::group_append::plan(), rf::group_append::command_plan()};
    manager.install_additional("map target shared append entries", append_entries);
    rf::group_append::bind(base);
    rf::group_append::bind_command(base);
    Dispatch dispatch;
    MapTargetProbe early{}, late{};
    dispatch.add({sizeof(RONModBaseMapTargetListenerV1), &early, observe_map_target});
    dispatch.add({sizeof(RONModBaseMapTargetListenerV1), &late, observe_map_target});
    dispatch.attach(base);
    store(console, 0x310, 120);
    store(console, 0x314, 234);
    store(console, 0x2dc, 2);
    const auto main = base + 0x3cd595;
    const auto mini = base + 0x4c725f;
    const auto console_register = reinterpret_cast<int>(console);
    invoke_map_target(main, nullptr, 0, console_register);
    require(early.calls == 1 && late.calls == 1 && stock_main_target_calls == 1 &&
            early.input.surface == RONMODBASE_MAP_TARGET_MAIN && early.input.world_x == 120 &&
            early.input.world_y == 234, "An unclaimed main target continues the original instructions");

    early.consume = true;
    store(console, 0x2dc, 2);
    store(console, 0x2f0, 1);
    invoke_map_target(main, nullptr, 0, console_register);
    require(early.calls == 2 && late.calls == 1 && stock_main_target_calls == 1 &&
            load<int>(reinterpret_cast<std::uintptr_t>(console),0x2dc) == 0 &&
            load<int>(reinterpret_cast<std::uintptr_t>(console),0x2f0) == 0,
            "The first consumer wins and the stock main cleanup clears both gestures");
    store(options.data(), 0x24, 1);
    invoke_map_target(main, nullptr, 0, console_register);
    store(options.data(), 0x24, 0);
    write_mapped(image, preferences, 0x400u);
    invoke_map_target(main, nullptr, 0, console_register);
    write_mapped(image, preferences, 0u);
    require(early.calls == 2 && late.calls == 1 && stock_main_target_calls == 3,
            "Options targeting and right-click deselection continue without calling plugins");

    early.consume = false;
    invoke_map_target(mini, &map, 123, 345);
    require(early.calls == 3 && late.calls == 2 && stock_minimap_target_calls == 1 &&
            late.input.surface == RONMODBASE_MAP_TARGET_MINIMAP && late.input.world_x == 123 &&
            late.input.world_y == 345, "Minimap uses the projected pair and preserves the imported stock call");
    late.consume = true;
    invoke_map_target(mini, &map, 345, 123);
    invoke_map_target(mini, nullptr, 345, 123);
    invoke_map_target(mini, &map, -1, 0);
    require(early.calls == 4 && late.calls == 3 && stock_minimap_target_calls == 3 &&
            late.input.world_x == 345 && late.input.world_y == 123,
            "One minimap gesture is consumed and unrelated or invalid input stays native");

    NativeMapTargetProbe native{};
    native.target = target;
    native_map_target_probe = &native;
    stock_map_group_appends = stock_map_command_appends = 0;
    dispatch.add(RONModBaseMapTargetListenerV2{sizeof(RONModBaseMapTargetListenerV2), &native,
        arm_native_map_target, finish_native_map_target});
    const auto click = [&] {
        store(console, 0x2f0, 1);
        invoke_map_target(main, nullptr, 0, console_register);
    };
    click();
    require(!native.stock_checks && !native.calls, "An earlier V1 claimant still wins over an armed V2");
    late.consume = false;
    click();
    require(native.stock_checks == 1 && native.calls == 1 && native.mask_passed && native.accepted &&
        native.followup_consumed && native.unrelated_passed &&
        stock_map_group_appends == 4 && stock_map_command_appends == 2 &&
        native.input.anchor_kind == RONMODBASE_MAP_TARGET_NATIVE_OBJECT &&
        native.input.world_x == 120 && native.input.world_y == 234 &&
        native.input.anchor_x == 128 && native.input.anchor_y == 384 &&
        native.input.target_owner == 5 && native.input.target_slot == 120 &&
        native.input.target_uid == 10 && native.input.target_generation == 1,
        "Flight keeps its native object anchor, passes the preparatory command and takes one scoped target");
    inspect_native_right_click(nullptr, nullptr);
    require(!native.accepted && !native.followup_consumed, "Outside the gesture scope, stock commands always pass");
    native.output = NativeMapTargetProbe::Output::position;
    click();
    require(native.accepted && native.input.anchor_kind == RONMODBASE_MAP_TARGET_NATIVE_POSITION &&
        native.input.anchor_x == 370 && native.input.anchor_y == 510 && native.input.target_slot == -1,
        "A native point command supplies its own signed position");
    native.output = NativeMapTargetProbe::Output::missing_object;
    click();
    require(!native.accepted && native.input.anchor_kind == RONMODBASE_MAP_TARGET_UNAVAILABLE,
        "An out-of-range Flight target continues natively without yielding a projected replacement");
    native.output = NativeMapTargetProbe::Output::unchecked_generation;
    click();
    require(native.accepted && native.input.anchor_kind == RONMODBASE_MAP_TARGET_NATIVE_OBJECT &&
        native.input.target_slot == 122 && native.input.target_uid == 30 && !native.input.target_generation,
        "A verified native Flight object works without an optional lifetime record");
    native.output = NativeMapTargetProbe::Output::replaced_object;
    click();
    require(native.accepted && native.input.anchor_kind == RONMODBASE_MAP_TARGET_UNAVAILABLE &&
        native.input.target_slot == -1, "The selected anchor cannot escape the gesture after slot reuse");
    store(target, 0x30, std::uint16_t{10});
    const auto previous_clicks = native.stock_checks;
    invoke_map_target(mini, &map, 123, 345);
    require(native.stock_checks == previous_clicks &&
        native.input.anchor_kind == RONMODBASE_MAP_TARGET_PROJECTED &&
        native.input.anchor_x == 123 && native.input.anchor_y == 345,
        "The V2 minimap gesture retains its terrain projection");
    native_map_target_probe = nullptr;
    require(manager.recheck() == 0 && manager.remove("map target shared append entries") &&
            manager.remove("map target native call") && manager.remove("map target gesture") &&
            manager.remove("map target native fixture probes"), "Native map target hooks must roll back");
    rf::group_append::unbind();
    write_mapped(image, key_state_reference, old_reference);
    write_mapped(image, key_state_slot, old_key_state);
    write_mapped(image, preferences, old_preferences);
    write_mapped(image, current_options, old_options);
    write_mapped(image, active_minimap, old_map);
    write_mapped(image, building_range_end, old_range_end);
}

struct HudTickProbe {
    int calls{};
    int graphic_tick{};
    bool reads_allowed{};
    bool inspect_view{};
    int focus_x{500};
    bool stale_focus{};
    std::uint32_t view_result{RONMODBASE_LOCAL_MAP_VIEW_UNAVAILABLE};
    std::uint32_t focus_result{RONMODBASE_LOCAL_MAP_VIEW_UNAVAILABLE};
    RONModBaseLocalMapViewV1 view{};
    bool inspect_fog{};
    RONModBaseFogRectV1 fog_rect{0, 0, 2, 2};
    std::array<std::uint8_t, 4> fog{};
    std::uint32_t fog_result{RONMODBASE_LOCAL_MAP_VIEW_UNAVAILABLE};
    bool inspect_terrain{};
    RONModBaseMapRectV1 terrain_rect{0, 0, 2, 1};
    std::array<RONModBaseLocalMapCellV1, 2> terrain{};
    std::uint32_t terrain_result{RONMODBASE_LOCAL_MAP_VIEW_UNAVAILABLE};
};

struct LocalCameraProbe {
    unsigned calls{};
    int x{}, y{};
} local_camera_probe;

struct BorderProbe {
    unsigned called{};
    int owner{};
    int mode{};
    std::uintptr_t viewer{};
} border_probe;

__declspec(naked) void return_border_visibility() {
    __asm {
        pop edi
        pop esi
        pop ebp
        ret 8
    }
}

void observe_border_visibility(safetyhook::Context& context) {
    ++border_probe.called;
    border_probe.owner = static_cast<int>(context.esi);
    border_probe.viewer = context.edi;
    border_probe.mode = load<int>(context.ebp, 12);
    context.eax = border_probe.owner == 5;
    context.eip = reinterpret_cast<std::uintptr_t>(return_border_visibility);
}

__declspec(naked) void finish_local_camera_probe() {
    __asm {
        pop ebp
        ret 8
    }
}

void observe_local_camera_move(safetyhook::Context& context) {
    ++local_camera_probe.calls;
    const auto* args = reinterpret_cast<const std::uint32_t*>(context.ebp);
    local_camera_probe.x = static_cast<std::int32_t>(args[2]);
    local_camera_probe.y = static_cast<std::int32_t>(args[3]);
    context.eip = reinterpret_cast<std::uintptr_t>(finish_local_camera_probe);
}

const char* __stdcall observe_aircraft_hud_tick(void* context, const RONModBaseLocalHudTickV1* event) {
    auto& probe = *static_cast<HudTickProbe*>(context);
    ++probe.calls;
    probe.graphic_tick = event->graphic_tick;
    if (probe.inspect_view) {
        probe.view_result = rf::minimap_drag::read_local_view(&probe.view, sizeof(probe.view));
        probe.focus_result = rf::minimap_drag::focus_local_view(
            probe.view.world_revision + (probe.stale_focus ? 1 : 0), probe.focus_x, 300);
    }
    if (probe.inspect_fog) {
        probe.fog_result = rf::minimap_drag::read_local_fog(
            probe.view.world_revision + (probe.stale_focus ? 1 : 0), &probe.fog_rect,
            probe.fog.data(), static_cast<std::uint32_t>(probe.fog.size()));
    }
    RONModBaseLocalUnitSelectionV1 selection{};
    RONModBaseLocalSelectedUnitV1 selected{};
    if (probe.inspect_terrain) {
        probe.terrain_result = rf::minimap_drag::read_local_terrain(
            probe.view.world_revision + (probe.stale_focus ? 1 : 0), &probe.terrain_rect,
            probe.terrain.data(), static_cast<std::uint32_t>(probe.terrain.size()));
    }
    if (!rf::SimulationDispatch::read_local_selected_units(388, &selected, 1, &selection) || selection.count != 1)
        return nullptr;
    RONModBaseResidentUnitLocationV1 location{};
    const RONModBaseGarrisonObjectV1 current{selection.owner, selected.object_slot, selected.object_uid};
    const RONModBaseGarrisonObjectV1 foreign{selection.owner ^ 1, selected.object_slot, selected.object_uid};
    const auto read = rf::SimulationDispatch::read_resident_unit_location;
    probe.reads_allowed = event->size == sizeof(*event) && read(&current, &location) == RONMODBASE_READ_GARRISON_OK &&
        location.domain == 2 && !location.contained && read(&foreign, &location) == RONMODBASE_READ_GARRISON_UNAVAILABLE;
    return nullptr;
}

struct MarkerPassProbe {
    std::array<RONModBaseMinimapMarkerEventV1, 4> events{};
    unsigned count{}, native_calls{}, filtered{};
    bool cut{};
} marker_probe;
rf::minimap_blip_filter::Dispatch* fixture_marker_dispatch{};
std::uint8_t* fixture_marker_game{};

void __stdcall capture_marker_event(void*, const RONModBaseMinimapMarkerEventV1* event) {
    if (marker_probe.count < marker_probe.events.size())
        marker_probe.events[marker_probe.count++] = *event;
}

std::uint32_t __stdcall hide_fixture_marker(void*, const RONModBaseMinimapBlipV1*) {
    ++marker_probe.filtered;
    return 1;
}

void __fastcall simulate_marker_draw(void* map, void*) {
    ++marker_probe.native_calls;
    const auto category = std::uint32_t{RONMODBASE_MINIMAP_BLIP_UNIT};
    std::array<std::uint32_t, 9> args{710, 120, 0xff220011, 0x33333333, 2, 2, 5, 3, 0};
    safetyhook::Context point{};
    point.esp = reinterpret_cast<std::uintptr_t>(args.data());
    point.ecx = reinterpret_cast<std::uintptr_t>(map);
    fixture_marker_dispatch->apply(point, 0x4cd6b1, category);
    if (marker_probe.cut) store(fixture_marker_game, 0x820, std::uint8_t{0x10});
}

void replace_marker_draw(safetyhook::Context& context) {
    context.eip = reinterpret_cast<std::uintptr_t>(simulate_marker_draw);
}

void verify_marker_pass(rf::HookManager& manager, std::uint8_t* image, std::uint8_t* game) {
    constexpr unsigned draw_site = 0x4c846c, native_draw = 0x4cc700;
    constexpr unsigned map_global = 0xa399ac, scene_global = 0x80620c, options_global = 0x806204;
    const auto old_map = load<std::uintptr_t>(base, map_global);
    const auto old_scene = load<std::uintptr_t>(base, scene_global);
    const auto old_options = load<std::uintptr_t>(base, options_global);
    const auto old_continuation = load<std::uint8_t>(base, draw_site + 6);
    std::array<std::uint8_t, 0x428> vtable{};
    std::array<std::uint8_t, 0x230> scene{};
    std::array<std::uint8_t, 0x28> options{};
    store(vtable.data(), 0x424, base + native_draw);
    auto* table = vtable.data();
    write_mapped(image, map_global, &table);
    write_mapped(image, scene_global, scene.data());
    write_mapped(image, options_global, options.data());
    write_mapped(image, draw_site + 6, std::uint8_t{0xc3}); // Return after the guarded draw CALL.
    rf::minimap_blip_filter::Dispatch markers;
    markers.add_observer({sizeof(RONModBaseMinimapMarkerObserverV1), nullptr, capture_marker_event});
    markers.add({sizeof(RONModBaseMinimapBlipFilterV1), nullptr, hide_fixture_marker});
    markers.attach(base);
    fixture_marker_dispatch = &markers;
    fixture_marker_game = game;
    const std::array probes{
        rf::minimap_blip_filter::Dispatch::observation_plan(base),
        rf::HookRequest{"replace marker fixture draw", native_draw, {0x55,0x8b,0xec,0x6a,0xff}, rf::HookKind::mid_hook,
            reinterpret_cast<void*>(replace_marker_draw)},
    };
    manager.install_additional("marker observation fixture", probes);
    const auto draw = reinterpret_cast<rf::minimap_blip_filter::Dispatch::NativeRender>(base + draw_site);
    marker_probe = {};
    scene[0x229] = 1;
    draw(&table);
    require(marker_probe.native_calls == 1 && marker_probe.count == 3 && marker_probe.filtered == 1 &&
        marker_probe.events[0].stage == RONMODBASE_MINIMAP_MARKER_BEGIN &&
        marker_probe.events[1].stage == RONMODBASE_MINIMAP_MARKER_POINT &&
        marker_probe.events[1].player == 5 && marker_probe.events[1].marker.world_x == 710 &&
        marker_probe.events[1].marker.category == RONMODBASE_MINIMAP_BLIP_UNIT &&
        marker_probe.events[1].rgb == 0x220011 && marker_probe.events[1].outline_rgb == 0x333333 &&
        marker_probe.events[2].stage == RONMODBASE_MINIMAP_MARKER_END &&
        marker_probe.events[2].rebuilt_layers == 0x1f, "Read typed marker events across the guarded native draw call");
    marker_probe = {};
    scene[0x229] = 0;
    draw(&table);
    require(marker_probe.count == 3 && marker_probe.events[2].rebuilt_layers == 0x08,
        "An ordinary pass replaces units only");
    marker_probe = {};
    store(options.data(), 0x24, 1);
    draw(&table);
    require(marker_probe.count == 3 && marker_probe.events[2].rebuilt_layers == 0x1e,
        "A placement pass does not replace the cached ruin layer");
    marker_probe = {};
    marker_probe.cut = true;
    draw(&table);
    require(marker_probe.count == 3 && marker_probe.events[2].rebuilt_layers == 0,
        "A change during the draw invalidates buffered points");
    marker_probe = {};
    draw(&table);
    require(marker_probe.count == 0 && marker_probe.native_calls == 1,
        "Native replay keeps its drawing path without exposing a marker sample");
    store(game, 0x820, std::uint8_t{0});

    require(manager.remove("marker observation fixture"), "Remove mapped marker-pass fixture");
    write_mapped(image, draw_site + 6, old_continuation);
    write_mapped(image, map_global, old_map);
    write_mapped(image, scene_global, old_scene);
    write_mapped(image, options_global, old_options);
}

void verify_local_building_selection(rf::HookManager& manager, std::uint8_t* image, WorldInitProbe& game) {
    auto& lifetimes = rf::object_lifetimes::live_state();
    constexpr int local_owner = 5, local_seat = 2, airbase_type = 447;
    constexpr unsigned objects_global = 0x80618c, world_global = 0x806188, console_global = 0x806210;
    constexpr unsigned leaders_global = 0x806180, primary_groups = 0xa8d434;
    const auto mapped_game = reinterpret_cast<std::uint8_t*>(&game);
    std::array<std::uint8_t, 0x164> world{};
    std::array<std::uint8_t, 0x318> console{};
    std::array<std::uint8_t, 0x1f8> objects{};
    std::array<std::uint8_t, 0x9f0 * (local_seat + 1)> groups{};
    std::array<std::uint8_t, 0x40> first{}, second{}, retired{}, aircraft{};
    std::array<std::uint8_t, 0xe0> aircraft_data{};
    std::array<std::uint8_t, 0x21c> aircraft_type{};
    std::array<std::uint8_t, 8> type{}, other_type{};
    std::array<void*, 124> entries{}, unit_entries{};
    std::uint8_t cell{};
    store(mapped_game, 0x558, 1);
    store(mapped_game, 0x44 + local_seat * 0x8c + 0x30, std::uint16_t{1});
    store(mapped_game, 0x44 + local_seat * 0x8c + 0x33, std::uint8_t{local_owner});
    store(world.data(), 0, 1);
    store(world.data(), 4, 1);
    store(world.data(), 8, 1);
    store(world.data(), 0x134, &cell);
    store(console.data(), 0x298, local_owner);
    store(console.data(), 0x2a0, local_seat);
    store(objects.data(), 0x1f4, 1);
    const auto install_array = [](std::uint8_t* descriptor, int count, auto data) {
        store(descriptor, 4, count);
        store(descriptor, 8, count);
        store(descriptor, 0x10, data);
    };
    store(type.data(), 4, airbase_type);
    store(other_type.data(), 4, airbase_type + 1);
    const auto initialize_building = [&](auto& building, std::int16_t slot, std::uint16_t uid, const void* rules) {
        entries[slot] = building.data();
        store(building.data(), 0, base + 0x742174);
        store(building.data(), 8, std::uint8_t{1});
        store(building.data(), 9, std::uint8_t{local_owner});
        store(building.data(), 0x0a, slot);
        store(building.data(), 0x10, std::uint32_t{0x63637 ^ 128});
        store(building.data(), 0x14, std::uint32_t{0x63637 ^ 384});
        store(building.data(), 0x18, rules);
        store(building.data(), 0x30, uid);
    };
    initialize_building(first, 120, 10, type.data());
    initialize_building(second, 121, 20, other_type.data());
    initialize_building(retired, 122, 30, type.data());
    require(lifetimes.record(local_owner, 121, 20) && lifetimes.record(local_owner, 122, 31),
            "Seed an exact building and a stale UID");
    initialize_building(aircraft, 123, 40, aircraft_type.data());
    store(aircraft.data(), 0, std::uintptr_t{});
    store(aircraft_type.data(), 4, 388);
    store(aircraft_type.data(), 0x218, 2);
    store(aircraft_data.data(), 9, std::uint8_t{local_owner});
    store(aircraft_data.data(), 0xa, std::int16_t{123});
    store(aircraft_data.data(), 0x18, aircraft_type.data());
    store(aircraft_data.data(), 0x30, std::uint16_t{40});
    store(aircraft_data.data(), 0x82, std::int16_t{-1});
    unit_entries[123] = aircraft_data.data();
    require(lifetimes.record(local_owner, 123, 40), "Track the selected aircraft in the same object lifetime table");
    constexpr unsigned units_list = 0x80aeb0 + local_owner * 0x1c;
    const auto old_units_count = load<int>(base, units_list + 4);
    const auto old_units_capacity = load<int>(base, units_list + 8);
    const auto old_units_data = load<std::uintptr_t>(base, units_list + 0x10);
    write_mapped(image, units_list + 4, static_cast<int>(unit_entries.size()));
    write_mapped(image, units_list + 8, static_cast<int>(unit_entries.size()));
    write_mapped(image, units_list + 0x10, unit_entries.data());
    store(objects.data(), 0x15c + local_owner * sizeof(int), static_cast<int>(entries.size()));
    install_array(objects.data() + 4 + local_owner * 0x1c, static_cast<int>(entries.size()), entries.data());
    const unsigned globals[]{current_game, world_global, objects_global, console_global, leaders_global};
    const void* values[]{mapped_game, world.data(), objects.data(), console.data(), &cell};
    std::array<std::uintptr_t, std::size(globals)> originals{};
    for (std::size_t i = 0; i < std::size(globals); ++i) {
        originals[i] = load<std::uintptr_t>(base, globals[i]);
        write_mapped(image, globals[i], values[i]);
    }
    const auto old_count = load<int>(base, primary_groups + 4);
    const auto old_capacity = load<int>(base, primary_groups + 8);
    const auto old_storage = load<std::uintptr_t>(base, primary_groups + 0x10);
    write_mapped(image, primary_groups + 4, local_seat + 1);
    write_mapped(image, primary_groups + 8, local_seat + 1);
    write_mapped(image, primary_groups + 0x10, groups.data());
    auto* const selected = groups.data() + local_seat * 0x9f0;
    store(selected, 0x0c, 3);
    store(selected, 0x4a, std::uint8_t{local_owner});
    store(selected, 0x8cc, std::int16_t{121});
    store(selected, 0x8ce, std::int16_t{122});
    store(selected, 0x8d0, std::int16_t{120});

    const auto read = rf::SimulationDispatch::read_local_selected_buildings;
    RONModBaseLocalBuildingSelectionV1 selection{0, -1, 999};
    RONModBaseLocalSelectedBuildingV1 building{};
    const auto garrison = rf::SimulationDispatch::read_local_building_garrison;
    std::uint32_t occupants_count = 99;
    require(garrison(&selection, &building, nullptr, 0, &occupants_count) ==
        RONMODBASE_READ_GARRISON_INVALID_ARGUMENT && !occupants_count, "Reject an invalid local garrison subject");
    require(!read(-1, &building, 1, &selection) && selection.count == 999,
            "The local building query must require an input scope");
    {
        const rf::LocalSelectionScope input{base};
        require(read(-1, &building, 1, &selection) && selection.count == 2 &&
            selection.owner == local_owner && selection.world_revision == lifetimes.revision() &&
            building.object_slot == 121 && building.object_uid == 20 && building.generation == 1,
            "Keep stock selection order, count through a short buffer and reject a stale occupant of a slot");
        require(read(airbase_type, &building, 1, &selection) && selection.count == 1 &&
            building.object_slot == 120 && building.object_uid == 10 && building.generation == 1 &&
            building.type_index == airbase_type, "Filter by exact building type");
        require(read(airbase_type, nullptr, 0, &selection) && selection.count == 1, "Permit a count-only query");
        store(first.data(), 0x28, std::int16_t{123});
        store(first.data(), 0x3e, std::int8_t{local_owner});
        store(aircraft.data(), 0x28, std::int16_t{-1});
        store(aircraft_data.data(), 0x82, std::int16_t{120});
        store(aircraft_data.data(), 0xb4, std::int8_t{local_owner});
        RONModBaseLocalGarrisonOccupantV1 row{{-1, -1, 0, -1, -1}, 9};
        require(garrison(&selection, &building, nullptr, 0, &occupants_count) == RONMODBASE_READ_GARRISON_OK &&
            occupants_count == 1, "Read the length of the local building's verified direct chain");
        require(garrison(&selection, &building, &row, 0, &occupants_count) ==
            RONMODBASE_READ_GARRISON_BUFFER_TOO_SMALL && occupants_count == 1 && row.has_orders == 9,
            "Short buffers keep all rows untouched");
        require(garrison(&selection, &building, &row, 1, &occupants_count) == RONMODBASE_READ_GARRISON_OK &&
            row.occupant.object_slot == 123 && row.occupant.object_uid == 40 && row.occupant.type_index == 388 &&
            row.occupant.domain == 2 && !row.has_orders, "Report the parked aircraft and empty native order list");
        store(aircraft_data.data(), 0xdc, aircraft_data.data());
        require(garrison(&selection, &building, &row, 1, &occupants_count) == RONMODBASE_READ_GARRISON_OK &&
            row.has_orders, "A nonempty order head counts even when the native count is zero");
        store(aircraft_data.data(), 0xdc, std::uintptr_t{});
        auto replaced_building = building;
        ++replaced_building.generation;
        require(garrison(&selection, &replaced_building, &row, 1, &occupants_count) ==
            RONMODBASE_READ_GARRISON_CONTAINER_MISSING && !occupants_count,
            "Reject a garrison identity from another lifetime");
        auto foreign_origin = selection;
        foreign_origin.owner ^= 1;
        require(garrison(&foreign_origin, &building, &row, 1, &occupants_count) ==
            RONMODBASE_READ_GARRISON_UNAVAILABLE, "Reject a foreign local owner");
        store(aircraft_data.data(), 0x82, std::int16_t{-1});
        require(garrison(&selection, &building, &row, 1, &occupants_count) ==
            RONMODBASE_READ_GARRISON_INVALID_CHAIN && !occupants_count && row.has_orders,
            "Reject a broken back-link without returning partial occupant data");
        store(first.data(), 0x28, std::int16_t{-1});
        {
            const rf::LocalSelectionScope no_input{0};
            require(garrison(&selection, &building, &row, 1, &occupants_count) ==
                RONMODBASE_READ_GARRISON_UNAVAILABLE, "Require a local input scope for the exact garrison identity");
        }
        const auto find = rf::SimulationDispatch::find_local_building_near;
        require(find(-1, 128, 384, 0, &selection, &building) && building.object_slot == 120,
            "At equal distance prefer the lower native slot instead of selection order");
        require(find(airbase_type + 1, 120, 375, 17, &selection, &building) && building.object_slot == 121 &&
            !find(airbase_type, 120, 375, 16, &selection, &building) && building.object_slot == 121,
            "Manhattan distance is inclusive, with the exact type and untouched output on refusal");
        auto stale_world = selection;
        --stale_world.world_revision;
        require(!find(airbase_type, 128, 384, 0, &stale_world, &building),
            "Do not use a selection captured in an earlier world");

        const auto read_units = rf::SimulationDispatch::read_local_selected_units;
        RONModBaseLocalSelectedUnitV1 selected_unit{};
        store(selected, 0x0c, 4);
        store(selected, 0x8d2, std::int16_t{123});
        require(read_units(388, &selected_unit, 1, &selection) && selection.count == 1 &&
            selected_unit.object_slot == 123 && selected_unit.object_uid == 40 &&
            selected_unit.generation == 1 && selected_unit.domain == 2 && !selected_unit.contained,
            "The local unit query ignores buildings and carries the native aircraft identity and containment");
        store(aircraft_data.data(), 0x82, std::int16_t{120});
        require(read_units(388, &selected_unit, 1, &selection) && selected_unit.contained,
            "Report the native containment rather than guessing from the selected type");
        store(aircraft_data.data(), 0x82, std::int16_t{-1});
        store(aircraft_data.data(), 0x30, std::uint16_t{41});
        require(read_units(-1, &selected_unit, 1, &selection) && selection.count == 0,
            "Reject a selected slot with inconsistent object and unit identities");
        store(aircraft_data.data(), 0x30, std::uint16_t{40});
        store(selected, 0x0c, 3);

        bool other_thread_read = true;
        std::thread other([&] {
            const rf::LocalSelectionScope wrong_thread{base};
            other_thread_read = read(airbase_type, nullptr, 0, &selection);
        });
        other.join();
        require(!other_thread_read, "A foreign thread must never read the live object lifetime state");
        store(selected, 0x4a, std::uint8_t{4});
        require(read(-1, nullptr, 0, &selection) && selection.count == 0, "Skip another player's selection");
        store(selected, 0x0c, 129);
        require(!read(-1, nullptr, 0, &selection), "Reject a malformed native selection length");
        store(selected, 0x0c, 3);
        store(mapped_game, 0x820, std::uint8_t{0x10});
        require(!read(-1, nullptr, 0, &selection), "Decline replay UI selection");
    }
    store(mapped_game, 0x820, std::uint8_t{0});
    {
        rf::minimap_drag::Dispatch hud;
        HudTickProbe first_listener{}, second_listener{};
        hud.add({sizeof(RONModBaseLocalHudListenerV1), &first_listener, observe_aircraft_hud_tick});
        hud.add({sizeof(RONModBaseLocalHudListenerV1), &second_listener, observe_aircraft_hud_tick});
        hud.attach(base, false);
        store(selected, 0x4a, std::uint8_t{local_owner});
        store(selected, 0x0c, 4);
        store(mapped_game, 0x844, 73);
        safetyhook::Context render{};
        render.ecx = 1;
        hud.apply(render);
        require(first_listener.calls == 1 && second_listener.calls == 1 &&
            first_listener.graphic_tick == 73 && first_listener.reads_allowed && second_listener.reads_allowed,
            "The same render entry dispatches every listener with scoped own-unit reads and the graphic clock");
        require(!rf::SimulationDispatch::read_local_selected_units(388, nullptr, 0, &selection),
            "The render callback must close the local read scope");
        hud.apply(render);
        require(first_listener.calls == 2 && second_listener.calls == 2 && first_listener.graphic_tick == 73,
            "A repeated graphic tick is still allowed to observe a changed selection");
        std::thread wrong_thread([&] { hud.apply(render); });
        wrong_thread.join();
        store(mapped_game, 0x820, std::uint8_t{0x10});
        hud.apply(render);
        require(first_listener.calls == 2 && second_listener.calls == 2,
            "HUD subscribers must not observe another thread or native playback");
        store(mapped_game, 0x820, std::uint8_t{0});

        constexpr unsigned worldmap_global = 0xa399ac, active_camera_global = 0xa335a8;
        constexpr unsigned main_camera_global = 0x806200, world_data_global = 0x8061d0;
        const auto old_worldmap = load<std::uintptr_t>(base, worldmap_global);
        const auto old_active_camera = load<std::uintptr_t>(base, active_camera_global);
        const auto old_main_camera = load<std::uintptr_t>(base, main_camera_global);
        const auto old_world_data = load<std::uintptr_t>(base, world_data_global);
        std::array<std::uint8_t, 0x1328> map{};
        std::array<std::uint8_t, 0x360> camera{};
        store(map.data(), 0x10d0, 100);
        store(map.data(), 0x10d4, 400);
        store(map.data(), 0x10d8, 200);
        store(map.data(), 0x10dc, 400);
        store(camera.data(), 0x304, 210.0f);
        store(camera.data(), 0x308, 250.0f);
        write_mapped(image, worldmap_global, map.data());
        write_mapped(image, active_camera_global, camera.data());
        write_mapped(image, main_camera_global, camera.data());
        write_mapped(image, world_data_global, world.data());
        render.ecx = reinterpret_cast<std::uintptr_t>(map.data());
        const rf::HookRequest camera_move{"observe camera setter after its validated entry", 0x444a68,
            {0x56,0x8b,0xf1,0x8b,0x4d,0x0c}, rf::HookKind::mid_hook, reinterpret_cast<void*>(observe_local_camera_move)};
        manager.install_additional("scoped local camera probe", std::span(&camera_move, 1));
        first_listener.inspect_view = second_listener.inspect_view = true;
        hud.apply(render);
        require(first_listener.view_result == RONMODBASE_LOCAL_MAP_VIEW_OK &&
            first_listener.view.world_revision == lifetimes.revision() && first_listener.view.width_cells == 1 &&
            first_listener.view.view_left_x == 100 && first_listener.view.view_bottom_y == 400 &&
            first_listener.focus_result == RONMODBASE_LOCAL_MAP_VIEW_OK &&
            second_listener.focus_result == RONMODBASE_LOCAL_MAP_VIEW_BUSY &&
            local_camera_probe.calls == 1 && local_camera_probe.x == 460 && local_camera_probe.y == 250 &&
            load<int>(reinterpret_cast<std::uintptr_t>(camera.data()), 0x28c) == 1,
            "The local HUD reads actual bounds and only the first provider can move the main camera");
        first_listener.stale_focus = true;
        second_listener.focus_x = 768;
        hud.apply(render);
        require(first_listener.focus_result == RONMODBASE_LOCAL_MAP_VIEW_UNAVAILABLE &&
            second_listener.focus_result == RONMODBASE_LOCAL_MAP_VIEW_INVALID_TARGET && local_camera_probe.calls == 1,
            "Do not move to a stale world revision or to coordinates past the last playable point");
        first_listener.stale_focus = false;
        second_listener.focus_x = 500;
        store(map.data(), 0x1320, 1);
        hud.apply(render);
        require(first_listener.focus_result == RONMODBASE_LOCAL_MAP_VIEW_BUSY && local_camera_probe.calls == 1,
            "A companion request cannot override an active native minimap drag");
        store(map.data(), 0x1320, 0);
        store(camera.data(), 0x35c, std::uint8_t{4});
        hud.apply(render);
        require(first_listener.focus_result == RONMODBASE_LOCAL_MAP_VIEW_BUSY && local_camera_probe.calls == 1,
            "Native camera locks take priority");
        store(camera.data(), 0x35c, std::uint8_t{0});
        write_mapped(image, active_camera_global, old_active_camera);
        hud.apply(render);
        require(first_listener.view_result == RONMODBASE_LOCAL_MAP_VIEW_UNAVAILABLE && local_camera_probe.calls == 1,
            "A temporarily active secondary camera cannot accept a main-view request");
        require(rf::minimap_drag::focus_local_view(lifetimes.revision(), 1, 1) == RONMODBASE_LOCAL_MAP_VIEW_UNAVAILABLE,
            "Camera requests outside the authorized game callback are refused");
        write_mapped(image, active_camera_global, camera.data());

        constexpr unsigned game_const_global = 0x8061e8, leaders_const_global = 0x8061e0;
        constexpr std::array<unsigned, 6> fog_operands{0x2b540c, 0x2b5420, 0x2b5509, 0x2b551b, 0x2b55d9, 0x2b55ec};
        std::array<std::uint32_t, fog_operands.size()> old_fog_operands{};
        for (std::size_t n = 0; n < fog_operands.size(); ++n) {
            old_fog_operands[n] = load<std::uint32_t>(base, fog_operands[n]);
            write_mapped(image, fog_operands[n], base + (n % 2 ? leaders_const_global : game_const_global));
        }
        const auto old_game_const = load<std::uintptr_t>(base, game_const_global);
        const auto old_leaders_const = load<std::uintptr_t>(base, leaders_const_global);
        const auto old_reveal = load<std::uint8_t>(reinterpret_cast<std::uintptr_t>(mapped_game), 0x30);
        std::vector<std::uint8_t> fog_leaders(0x6eec * (local_owner + 1));
        constexpr std::uint8_t ally = 1u << 3, enemy = 1u << 4;
        fog_leaders[0x6eec * local_owner + 0x6929] = (1u << local_owner) | ally;
        write_mapped(image, game_const_global, mapped_game);
        write_mapped(image, leaders_const_global, fog_leaders.data());

        std::array<std::uint8_t, 0x1c> world_cell{};
        world_cell[0x0f] = 0xff; // Unclaimed territory avoids the optional alliance call.
        std::array<std::uint8_t, 4> seen{ally, enemy, 0, 0}, seen2{0, ally, enemy, 0};
        store(world.data(), 0x0c, 2);
        store(world.data(), 0x10, 2);
        store(world.data(), 0x14, 4);
        store(world.data(), 0x134, world_cell.data());
        store(world.data(), 0x15c, seen.data());
        store(world.data(), 0x160, seen2.data());
        store(mapped_game, 0x30, std::uint8_t{0});
        store(map.data(), 0x1320, 1);
        first_listener.inspect_fog = true;
        hud.apply(render);
        require(first_listener.fog_result == RONMODBASE_LOCAL_MAP_VIEW_OK &&
            first_listener.fog == std::array<std::uint8_t, 4>{3, 2, 0, 0},
            "Use the actual native ally mask and prefer current sight before explored fog");
        store(mapped_game, 0x30, std::uint8_t{2});
        hud.apply(render);
        require(first_listener.fog_result == RONMODBASE_LOCAL_MAP_VIEW_OK &&
            first_listener.fog == std::array<std::uint8_t, 4>{3, 2, 1, 1},
            "Report the native territory tier when the revealed-map option exposes the ground");
        const auto verified_fog = first_listener.fog;
        first_listener.fog_rect.x = 1;
        hud.apply(render);
        require(first_listener.fog_result == RONMODBASE_LOCAL_MAP_VIEW_INVALID_TARGET &&
            first_listener.fog == verified_fog, "Reject fog reads that extend beyond the world without writing");
        first_listener.fog_rect.x = 0;
        store(world.data(), 0x14, 3);
        hud.apply(render);
        require(first_listener.fog_result == RONMODBASE_LOCAL_MAP_VIEW_UNAVAILABLE &&
            first_listener.fog == verified_fog, "An inconsistent native fog grid is not readable");
        store(world.data(), 0x14, 4);
        first_listener.stale_focus = true;
        hud.apply(render);
        require(first_listener.fog_result == RONMODBASE_LOCAL_MAP_VIEW_UNAVAILABLE &&
            first_listener.fog == verified_fog, "Do not sample fog for an earlier world revision");

        const rf::HookRequest border_visibility{"probe native minimap border eligibility", 0x2d5f6a,
            {0x85,0xf6,0x78,0x4d,0x69,0xce,0xec,0x6e,0x00,0x00}, rf::HookKind::mid_hook,
            reinterpret_cast<void*>(observe_border_visibility)};
        manager.install_additional("scoped local terrain probe", std::span(&border_visibility, 1));
        constexpr unsigned color_game_operand = 0x4c2984, color_preferences_operand = 0x4c2997;
        constexpr unsigned color_preferences_rva = 0xacd064, border_color_rva = 0xa39ce0 + 100 + 0x34;
        const auto old_color_game = load<std::uint32_t>(base, color_game_operand);
        const auto old_color_preferences = load<std::uint32_t>(base, color_preferences_operand);
        const auto old_preferences = load<std::uint32_t>(base, color_preferences_rva);
        const auto old_color = load<std::uint32_t>(base, border_color_rva);
        write_mapped(image, color_game_operand, base + game_const_global);
        write_mapped(image, color_preferences_operand, base + color_preferences_rva);
        write_mapped(image, color_preferences_rva, std::uint32_t{0});
        write_mapped(image, border_color_rva, std::uint32_t{0xff112233});
        fog_leaders[0x6eec * local_owner + 0x6928] = 1;

        std::array<std::uint8_t, 0x38> terrain_cells{};
        store(terrain_cells.data(), 0, std::uint16_t{0x20});
        store(terrain_cells.data(), 0x1c, std::uint16_t{0x20});
        terrain_cells[0x0f] = local_owner;
        terrain_cells[0x1c + 0x0f] = 0xff;
        std::array<std::uint8_t, 8> terrain_seen{ally, ally, 0, 0, ally, ally}, terrain_seen2{};
        store(world.data(), 0, 2);
        store(world.data(), 8, 2);
        store(world.data(), 0x0c, 4);
        store(world.data(), 0x14, 8);
        store(world.data(), 0x134, terrain_cells.data());
        store(world.data(), 0x15c, terrain_seen.data());
        store(world.data(), 0x160, terrain_seen2.data());
        store(mapped_game, 0x30, std::uint8_t{0});
        first_listener.inspect_fog = false;
        first_listener.inspect_terrain = true;
        first_listener.stale_focus = false;
        border_probe = {};
        hud.apply(render);
        auto& terrain = first_listener.terrain;
        require(first_listener.terrain_result == RONMODBASE_LOCAL_MAP_VIEW_OK &&
            terrain[0].fog == RONMODBASE_LOCAL_FOG_VISIBLE && terrain[0].ground == RONMODBASE_MAP_GROUND_FOREST &&
            terrain[0].border_owner == local_owner && terrain[0].border_rgb == 0x112233 &&
            terrain[1].fog == RONMODBASE_LOCAL_FOG_UNKNOWN && terrain[1].ground == RONMODBASE_MAP_GROUND_UNKNOWN &&
            terrain[1].border_owner == -1 && terrain[1].border_rgb == 0 &&
            border_probe.called == 1 && border_probe.mode == 1 &&
            border_probe.viewer == reinterpret_cast<std::uintptr_t>(fog_leaders.data() + 0x6eec * local_owner),
            "Native fog and palette must mask an unknown world cell and reveal the visible allied forest");
        terrain_cells[0x1c + 0x0f] = 2;
        terrain_seen2[2] = terrain_seen2[3] = terrain_seen2[6] = terrain_seen2[7] = ally;
        hud.apply(render);
        require(first_listener.terrain_result == RONMODBASE_LOCAL_MAP_VIEW_OK &&
            terrain[1].fog == RONMODBASE_LOCAL_FOG_EXPLORED && terrain[1].ground == RONMODBASE_MAP_GROUND_PLAINS &&
            terrain[1].border_owner == -1 && border_probe.owner == 2,
            "Explored cells suppress live forest updates and the native border rule can hide an owner");
        terrain_cells[0x1c + 2] = 2;
        store(terrain_cells.data(), 0x1c, std::uint16_t{0x100});
        hud.apply(render);
        require(terrain[1].ground == RONMODBASE_MAP_GROUND_COASTAL_OCEAN,
            "Keep the original large-map palette class for coastal ocean");
        first_listener.terrain_rect.x = 1;
        hud.apply(render);
        require(first_listener.terrain_result == RONMODBASE_LOCAL_MAP_VIEW_INVALID_TARGET &&
            terrain[1].ground == RONMODBASE_MAP_GROUND_COASTAL_OCEAN, "Out-of-world terrain leaves output unchanged");
        require(manager.remove("scoped local terrain probe"), "Remove mapped fixture border visibility probe");
        write_mapped(image, color_game_operand, old_color_game);
        write_mapped(image, color_preferences_operand, old_color_preferences);
        write_mapped(image, color_preferences_rva, old_preferences);
        write_mapped(image, border_color_rva, old_color);
        store(world.data(), 0, 1);
        store(world.data(), 8, 1);
        store(world.data(), 0x0c, 2);
        store(world.data(), 0x14, 4);
        for (std::size_t n = 0; n < fog_operands.size(); ++n)
            write_mapped(image, fog_operands[n], old_fog_operands[n]);
        store(mapped_game, 0x30, old_reveal);
        store(world.data(), 0x134, &cell);
        write_mapped(image, game_const_global, old_game_const);
        write_mapped(image, leaders_const_global, old_leaders_const);
        write_mapped(image, active_camera_global, old_active_camera);
        require(manager.remove("scoped local camera probe"), "Remove mapped fixture camera probe");
        write_mapped(image, worldmap_global, old_worldmap);
        write_mapped(image, main_camera_global, old_main_camera);
        write_mapped(image, world_data_global, old_world_data);
    }
    verify_marker_pass(manager, image, mapped_game);
    const auto command_world = rf::SimulationDispatch::command_world(base);
    require(rf::SimulationDispatch::read_player_owner(local_seat) == -1 &&
            rf::SimulationDispatch::apply_command(base, command_world, [](void*, std::int32_t) noexcept {
                const auto owner = rf::SimulationDispatch::read_player_owner;
                const RONModBaseGarrisonObjectV1 current{local_owner, 123, 40}, wrong{local_owner, 123, 41};
                const auto generation = rf::SimulationDispatch::read_resident_unit_generation;
                return owner(local_seat) == local_owner && owner(0) == -1 && owner(-1) == -1 && owner(8) == -1 &&
                    generation(&current, 388) == 1 && !generation(&current, 447) && !generation(&wrong, 388);
            }, nullptr), "A scoped package seat must resolve to the active object owner, even when they differ");
    const auto observe_retirement = [&](std::uint32_t expected) {
        return rf::SimulationDispatch::apply_command(base, command_world, [](void* context, std::int32_t) noexcept {
            const RONModBaseGarrisonObjectV1 aircraft{local_owner, 123, 40};
            RONModBaseRetiredUnitV1 retired{{-1, -1}, 99};
            const auto outcome = rf::SimulationDispatch::read_retired_unit(&aircraft, 1, 388, &retired);
            const auto expected = *static_cast<std::uint32_t*>(context);
            if (outcome != expected) return false;
            if (outcome == RONMODBASE_READ_RETIRED_UNIT_CONFIRMED)
                return retired.point.x == 128 && retired.point.y == 384 && retired.remaining_frames == 30;
            return !retired.point.x && !retired.point.y && !retired.remaining_frames;
        }, &expected);
    };
    store(aircraft.data(), 0, base + 0x7417d0);
    require(observe_retirement(RONMODBASE_READ_RETIRED_UNIT_UNCONFIRMED), "An active aircraft does not prove a loss");
    store(aircraft.data(), 8, std::uint8_t{0});
    require(observe_retirement(RONMODBASE_READ_RETIRED_UNIT_UNCONFIRMED), "An inactive aircraft without a retirement marker is unconfirmed");
    store(aircraft.data(), 0x32, std::uint16_t{30});
    unit_entries[123] = nullptr;
    require(observe_retirement(RONMODBASE_READ_RETIRED_UNIT_CONFIRMED),
        "The verified retired record remains usable without the deactivated UnitData entry");
    require(lifetimes.record(local_owner, 123, 40) &&
        observe_retirement(RONMODBASE_READ_RETIRED_UNIT_UNCONFIRMED), "A wrapped UID does not confirm the prior generation");
    verify_map_target_input(manager, image, console.data(), first.data());
    write_mapped(image, units_list + 4, old_units_count);
    write_mapped(image, units_list + 8, old_units_capacity);
    write_mapped(image, units_list + 0x10, old_units_data);
    write_mapped(image, primary_groups + 4, old_count);
    write_mapped(image, primary_groups + 8, old_capacity);
    write_mapped(image, primary_groups + 0x10, old_storage);
    for (std::size_t i = 0; i < std::size(globals); ++i)
        write_mapped(image, globals[i], originals[i]);
}

void verify_native_world_start(std::uint8_t* image, std::size_t image_size) {
    namespace lifetimes = rf::object_lifetimes;
    const auto finish = reinterpret_cast<std::uintptr_t>(finish_world_init);
    const std::array probes{
        jump_probe(0x18c480, {0x55, 0x8b, 0xec, 0x6a, 0xff}, reinterpret_cast<std::uintptr_t>(inspect_world_init)),
        jump_probe(0x184b5b, {0x6a, 1, 0x8b, 0xcf, 0xe8, 0x1c, 0, 1, 0}, finish),
        jump_probe(0x184b8c, {0xe8, 0x7f, 0xe7, 0x3b, 0}, finish),
        jump_probe(0x184dbf, {0xf6, 0x87, 0x22, 8, 0, 0, 0x88}, finish),
        jump_probe(0x184e06, {0x80, 0xbf, 0x22, 8, 0, 0, 0}, finish),
    };
    const auto hooks = lifetimes::world_start_plans(base);
    rf::HookManager manager(image, image_size);
    manager.install("world initialization fixture", probes);
    manager.install_additional("world initialization", hooks);

    auto& state = lifetimes::live_state();
    state.begin_new_world();
    require(state.record(5, 120, 10) && state.record(5, 120, 10), "Could not seed an old world");
    WorldInitProbe fresh{0, 1, 0};
    WorldInitProbe failure{0, 0, 7};
    WorldInitProbe saved{1, 0, 0};
    require(invoke_world_init(base + 0x184daf, &fresh, 1) == 0 && fresh.called &&
            state.generation(5, 120, 10) == 1, "Fresh initialization must publish only its own assignments");
    require(!state.generation(5, 119, 9),
            "World::init must drop pre-close lifetimes and publish post-close assignments");
    verify_local_building_selection(manager, image, fresh);
    require(invoke_world_init(base + 0x184daf, &failure, 0) == 7 && failure.called &&
            state.generation(5, 120, 10) == 0 && !state.record(5, 120, 10) &&
            !lifetimes::on_world_thread(&failure),
            "Failed initialization must discard all partially initialized lifetimes");
    require(invoke_world_init(base + 0x184daf, &fresh, 1) == 0 && state.generation(5, 120, 10) == 1,
            "A retry must start with an empty set of lifetimes");
    require(invoke_world_init(base + 0x184b4a, &saved, 99) == 0 && saved.called &&
            state.generation(5, 120, 10) == 0, "Opening a save must wait for checkpoint restoration");
    require(manager.remove("world initialization") && manager.remove("world initialization fixture"),
            "World initialization rollback failed");
    for (const auto& hook : hooks)
        require(std::equal(hook.expected.begin(), hook.expected.end(), image + hook.rva),
                "Rollback failed to restore a native world initialization instruction");
}

int __fastcall native_unit(std::uintptr_t, void*) { return 1; }
int __fastcall native_captain(std::uintptr_t unit, void*) { return load<std::int16_t>(unit, 0x8e) < 0; }

int native_cast_actions;
int native_cast_spell{0x28b}, native_cast_target{-1};
int native_cast_x{}, native_cast_y{};
std::array<std::int16_t, 2> native_cast_slots{1};
int native_cast_count{1};

void __fastcall inspect_native_cast(std::uintptr_t group, void*, int spell, int target, int owner, int x, int y) {
    require(load<std::uintptr_t>(group, 0) == base + 0x747c34 &&
            load<std::uintptr_t>(group, 0x9cc) == base + 0x747c4c && load<int>(group, 4) == -1 &&
            load<int>(group, 0x0c) == native_cast_count &&
            std::ranges::equal(std::span(native_cast_slots).first(native_cast_count),
                std::span(reinterpret_cast<const std::int16_t*>(group + 0x8cc), native_cast_count)),
            "The native Group constructor and scratch layout must represent exactly the intended caster slots");
    require(spell == native_cast_spell && target == native_cast_target &&
            owner == (native_cast_target < 0 ? -1 : 0) && x == native_cast_x && y == native_cast_y,
            "The group action receives the intended native spell and target arguments");
    ++native_cast_actions;
}

void verify_native_scenario_filter(std::uint8_t* image, std::size_t image_size) {
    namespace spell = rf::selection_spell_command;
    namespace receive = rf::selection_spell_receive;
    constexpr unsigned action = 0x2fe1a0;
    constexpr unsigned objects_slot = 0x80618c;
    constexpr unsigned unit_table = 0x80aeb0;
    constexpr unsigned ignore_orders = 0x8c02f8;
    constexpr unsigned ignore_table = 0xad6570;
    const std::pair<unsigned, unsigned> operands[]{
        {0x2fe2c7, 0x8061b4}, {0x313e8e, current_game}, {0x3140cf, 0x747c4c}, {0x3140d7, 0x747c34},
        {0x314128, objects_slot}, {0x314149, 0x80aec0}, {0x314159, 0x6ceb0},
        {0x31417c, 0x80aec0}, {0x31419b, 0x80aec0}, {0x3141b6, objects_slot},
        {0x314223, objects_slot}, {0x31423d, 0x80aec0}, {0x3142e0, current_game},
        {0x314319, 0x80aec0}, {0x747c44, 0x314110},
    };
    for (const auto& [operand, target] : operands)
        write_mapped(image, operand, base + target);

    std::array<std::uint8_t, 0x560> game{};
    std::array<std::uint8_t, 0x200> objects{};
    std::array<std::uintptr_t, 0x3b> unit_vtable{};
    std::array<std::uint8_t, 0xbc> captain{}, follower{};
    const std::array<void*, 2> units{captain.data(), follower.data()};
    store(game.data(), 0x44 + 0x8c * seat + 0x30, std::uint16_t{1});
    write_mapped(image, current_game, game.data());
    write_mapped(image, objects_slot, objects.data());
    store(objects.data(), 0x08, 2);
    store(objects.data(), 0x0c, 2);
    store(objects.data(), 0x14, units.data());
    store(objects.data(), 0x15c, 2);
    write_mapped(image, unit_table + 4, 2);
    write_mapped(image, unit_table + 8, 2);
    write_mapped(image, unit_table + 0x10, units.data());
    unit_vtable[0x18 / 4] = reinterpret_cast<std::uintptr_t>(native_unit);
    unit_vtable[0xe8 / 4] = reinterpret_cast<std::uintptr_t>(native_captain);
    for (std::size_t i = 0; i < units.size(); ++i) {
        store(units[i], 0, unit_vtable.data());
        store(units[i], 8, std::uint8_t{1});
        store(units[i], 0x0a, static_cast<std::int16_t>(i));
        store(units[i], 0x30, std::uint16_t{0xffff});
        store(units[i], 0x80, std::int16_t{42});
        store(units[i], 0x8e, static_cast<std::int16_t>(static_cast<int>(i) - 1));
        store(units[i], 0x90, std::int16_t{-1});
        store(units[i], 0xb6, std::uint8_t{7});
    }
    store(captain.data(), 0x90, std::int16_t{1});

    const std::array ignored{0};
    write_mapped(image, ignore_orders, 1);
    write_mapped(image, ignore_table + 4, 1);
    write_mapped(image, ignore_table + 8, 1);
    write_mapped(image, ignore_table + 0x10, ignored.data());

    const std::array probes{jump_probe(action, {0x55, 0x8b, 0xec, 0x6a, 0xff},
        reinterpret_cast<std::uintptr_t>(inspect_native_cast))};
    rf::HookManager manager(image, image_size);
    manager.install("observe named caster action", probes);
    const auto admit = +[](std::uintptr_t, const spell::NamedCast&) noexcept { return true; };
    auto& lifetimes = rf::object_lifetimes::live_state();
    lifetimes.begin_new_world();
    require(lifetimes.record(0, 1, 0xffff), "Named cast fixture lifetime registration failed");
    const spell::NamedCast cast{{1, 0, 0xffff, 1}, std::nullopt, 0x28b, 0, 0};
    std::array<std::uint8_t, 64> wire{};
    const auto size = spell::encode(cast, wire);
    require(size > rf::host_commands::header_size, "Named cast fixture encoding failed");
    const auto body = std::span{wire}.first(size).subspan(rf::host_commands::header_size);
    require(receive::receive(base, {stamp, seat}, body, admit) && native_cast_actions == 0 && follower[0xb6] == 7,
            "Vanilla Kill must remove the named follower when its captain is ignored");
    write_mapped(image, ignore_orders, 0);
    require(receive::receive(base, {stamp, seat}, body, admit) && native_cast_actions == 1 &&
            follower[0xb6] == seat && captain[0xb6] == 7 &&
            load<std::int16_t>(reinterpret_cast<std::uintptr_t>(follower.data()), 0x80) == 42,
            "Allowed follower must receive the authorized seat and retain its group link");
    namespace production = rf::selection_named_spells;
    production::plans(base);
    manager.validate(production::area_plans(base));
    manager.validate(production::group_plans(base));
    constexpr int bribe = 0x275, paradrop = 0x284;
    constexpr int rules_size = 0x2ac;
    std::array<std::uint8_t, 0x1cc> bribe_rule{}, area_rule{};
    std::array<std::uintptr_t, rules_size> rules{};
    std::array<std::uint8_t, 0x1c> spell_list{}, types_list{};
    rules[bribe] = reinterpret_cast<std::uintptr_t>(bribe_rule.data());
    rules[paradrop] = reinterpret_cast<std::uintptr_t>(area_rule.data());
    for (auto* table : {spell_list.data(), types_list.data()}) {
        store(table, 4, rules_size);
        store(table, 8, rules_size);
        store(table, 0x10, rules.data());
    }
    const auto old_spell_list = load<std::uintptr_t>(base, 0x8061a8);
    const auto old_types_list = load<decltype(types_list)>(base, 0xa85dcc);
    const auto old_world = load<std::uintptr_t>(base, 0x806188);
    const std::array<int, 2> bound_world{32, 32};
    write_mapped(image, 0x8061a8, spell_list.data());
    write_mapped(image, 0xa85dcc, types_list);
    write_mapped(image, 0x806188, bound_world.data());
    store(bribe_rule.data(), 4, bribe);
    store(bribe_rule.data(), 0x1c8, 0x1000u | 2);
    require(lifetimes.record(0, 0, 0xffff), "Bind the observed target generation");

    const auto target = receive::identify(base, 0, 0);
    require(target && target->generation == 1, "The production sender captures a shared target generation");
    const spell::NamedCast named{{1, 0, 0xffff, 1}, target, bribe, 0, 0};
    std::array<std::uint8_t, spell::body_size> named_body{};
    require(spell::encode_body(named, named_body) == named_body.size(), "Encode an unframed live sender body");
    const auto& command = production::registration();
    require(command.validate(command.context, named_body.data(), named_body.size()),
            "The registered schema accepts the exact caster and target");
    native_cast_spell = bribe;
    native_cast_target = 0;
    require(command.execute(command.context, stamp, seat, 7, named_body.data(), named_body.size()) &&
        native_cast_actions == 2, "The registered native command dispatches one named follower with its target");
    auto invalid_point = named;
    invalid_point.x = 32 * 768;
    require(spell::encode_body(invalid_point, named_body) &&
        command.execute(command.context, stamp, seat, 7, named_body.data(), named_body.size()) &&
        native_cast_actions == 2, "An off-map point must never reach the native cast action");

    require(spell::encode_body(named, named_body) && lifetimes.record(0, 0, 0xffff) &&
        command.execute(command.context, stamp, seat, 7, named_body.data(), named_body.size()) && native_cast_actions == 2,
        "An exact UID with a newer target lifetime consumes the packet without acting");
    store(bribe_rule.data(), 0x1c8, 2u);
    require(!production::admits(base, bribe, true), "Do not replace a spell whose live single-caster policy changed");
    store(bribe_rule.data(), 0x1c8, 0x1000u | 2 | 8);
    require(!production::admits(base, bribe, true), "The AREA target path is separate");

    store(area_rule.data(), 4, paradrop);
    store(area_rule.data(), 0x1c8, 0x1000u | 8);
    store(follower.data(), 0x10, 768 ^ 0x63637);
    store(follower.data(), 0x14, 768 ^ 0x63637);
    const auto& area_command = production::area_registration();
    const spell::NamedCast area{named.caster, std::nullopt, paradrop, 1200, 2500};
    require(spell::encode_body(area, named_body) && area_command.kind != command.kind &&
            area_command.kind == spell::area_kind && area_command.version == spell::area_version &&
            !command.validate(command.context, named_body.data(), named_body.size()) &&
            area_command.validate(area_command.context, named_body.data(), named_body.size()),
            "Only the new schema admits the native area spell");
    native_cast_target = -1;
    native_cast_spell = paradrop;
    native_cast_x = area.x;
    native_cast_y = area.y;
    require(area_command.execute(area_command.context, stamp, seat, 7, named_body.data(), named_body.size()) &&
            native_cast_actions == 3, "The area command reaches the native caster action with the selected point");
    auto invalid_area = area;
    invalid_area.x = 32 * 768;
    require(spell::encode_body(invalid_area, named_body) &&
            area_command.execute(area_command.context, stamp, seat, 7, named_body.data(), named_body.size()) &&
            native_cast_actions == 3, "Off-map area coordinates must never reach the native action");
    invalid_area = area;
    invalid_area.target = target;
    require(spell::encode_body(invalid_area, named_body) &&
            !area_command.validate(area_command.context, named_body.data(), named_body.size()),
            "The area schema refuses an object target");
    invalid_area = area;
    invalid_area.y = -1;
    require(spell::encode_body(invalid_area, named_body) &&
            !area_command.validate(area_command.context, named_body.data(), named_body.size()),
            "The area schema refuses a negative coordinate");
    store(follower.data(), 0x10, (32 * 768) ^ 0x63637);
    require(spell::encode_body(area, named_body) &&
            area_command.execute(area_command.context, stamp, seat, 7, named_body.data(), named_body.size()) &&
            native_cast_actions == 3, "The area command must not inspect territory at an off-map caster origin");
    store(follower.data(), 0x10, 768 ^ 0x63637);
    store(area_rule.data(), 0x1c8, 8u);
    require(spell::encode_body(area, named_body) &&
            area_command.execute(area_command.context, stamp, seat, 7, named_body.data(), named_body.size()) &&
            native_cast_actions == 3, "The receiver rechecks the live single-caster rule");

    namespace group_spell = rf::selection_group_spell;
    const auto current_target = receive::identify(base, 0, 0);
    require(current_target && current_target->generation == 2, "Bind the current target after slot reuse");
    store(bribe_rule.data(), 0x1c8, 0x1000u | 2);
    const auto old_options = load<std::uintptr_t>(base, 0x8061b4);
    std::array<std::uint8_t, 0x20> leader_options{};
    write_mapped(image, 0x8061b4, leader_options.data());
    std::array<spell::ObjectIdentity, 32> roster{*current_target, named.caster};
    for (std::size_t i = 2; i < roster.size(); ++i)
        roster[i] = {static_cast<std::uint16_t>(i), 0, 0xffff, 1};
    const group_spell::Cast group_cast{1, 0, current_target, bribe, 0, 0};
    std::array<std::uint8_t, group_spell::maximum_body_size> first_bytes{}, last_bytes{};
    const auto first_size = group_spell::encode_fragment(group_cast, roster, 0, first_bytes);
    const auto last_size = group_spell::encode_fragment(group_cast, roster, group_spell::casters_per_fragment, last_bytes);
    const auto& group_command = production::group_registration();
    require(group_command.validate(group_command.context, first_bytes.data(), first_size) &&
            group_command.validate(group_command.context, last_bytes.data(), last_size),
            "The group schema accepts the canonical two-fragment roster");
    require(group_command.execute(group_command.context, stamp, seat, 7, first_bytes.data(), first_size) &&
            native_cast_actions == 3, "An incomplete group spell must never dispatch a native cast");
    store(leader_options.data(), 0x1c, 1u);
    native_cast_spell = bribe;
    native_cast_target = 0;
    native_cast_x = native_cast_y = 0;
    native_cast_slots = {0, 1};
    native_cast_count = 2;
    require(group_command.execute(group_command.context, stamp, seat, 8, last_bytes.data(), last_size) &&
            native_cast_actions == 4 && captain[0xb6] == seat && follower[0xb6] == seat,
            "At completion use the live grouped preference and authorize the two resident slots");
    require(group_command.execute(group_command.context, stamp, seat, 9, last_bytes.data(), last_size) &&
            native_cast_actions == 4, "A duplicate tail cannot fire the spell again");

    store(leader_options.data(), 0x1c, 0u);
    native_cast_slots = {1};
    native_cast_count = 1;
    auto score = +[](std::uintptr_t, const spell::ObjectIdentity& id, int) noexcept { return id.index + 1; };
    receive::apply_group(base, {stamp, seat, 9}, {group_cast, roster}, score);
    require(native_cast_actions == 5, "Single mode chooses one highest-mana resident across the entire roster");
    write_mapped(image, 0x8061b4, old_options);
    native_cast_target = -1;
    native_cast_spell = 0x28b;
    native_cast_x = native_cast_y = 0;

    write_mapped(image, 0x806188, old_world);
    write_mapped(image, 0xa85dcc, old_types_list);
    write_mapped(image, 0x8061a8, old_spell_list);
    lifetimes.invalidate();
    require(manager.remove("observe named caster action"), "Named cast observation hook rollback failed");
}

struct LoadStream {
    const void* gzip{};
    std::span<const std::uint8_t> bytes;
    std::size_t cursor;
    int native_status;
    bool fail_seek{};
};

int __fastcall load_stock_save(void*, void*, LoadStream* stream) {
    require(rf::object_lifetimes::live_state().generation(3, 5, 0xffff) == 0,
            "Native reconstruction must start with the previous world's lifetimes unavailable");
    return stream->native_status;
}

int __fastcall tell_loaded_bytes(LoadStream* stream, void*) { return static_cast<int>(stream->cursor); }

int __fastcall read_loaded_bytes(LoadStream* stream, void*, void* output, int size) {
    const auto count = std::min(static_cast<std::size_t>(size), stream->bytes.size() - stream->cursor);
    std::memcpy(output, stream->bytes.data() + stream->cursor, count);
    stream->cursor += count;
    return static_cast<int>(count);
}

int __fastcall seek_loaded_bytes(LoadStream* stream, void*, int position, int origin) {
    if (stream->fail_seek || origin != 0 || position < 0 || static_cast<std::size_t>(position) > stream->bytes.size())
        return -1;
    stream->cursor = static_cast<std::size_t>(position);
    return stream->gzip ? position : 0;
}

void verify_lifetime_save_stream(std::uint8_t* image, std::size_t image_size) {
    const auto stock_load = jump_probe(0x1a6e30, {0x55, 0x8b, 0xec, 0x51, 0xa1, 0, 0, 0, 0},
                                       reinterpret_cast<std::uintptr_t>(load_stock_save));
    std::array probes{
        stock_load,
        jump_probe(0x63a5a0, {0x51, 0x8b, 0x41, 0x04, 0x85, 0xc0}, reinterpret_cast<std::uintptr_t>(tell_loaded_bytes)),
        jump_probe(0x63a560, {0x55, 0x8b, 0xec, 0x8b, 0x41, 0x04}, reinterpret_cast<std::uintptr_t>(seek_loaded_bytes)),
        jump_probe(0x63a650, {0x55, 0x8b, 0xec, 0x8b, 0x41, 0x04}, reinterpret_cast<std::uintptr_t>(read_loaded_bytes)),
    };
    std::memcpy(probes.front().expected.data() + 5, image + 0x1a6e35, sizeof(std::uintptr_t));
    rf::HookManager manager(image, image_size);
    manager.install("required checkpoint load probes", probes);

    rf::SimulationStateDispatch dispatch;
    auto& lifetimes = rf::object_lifetimes::live_state();
    dispatch.enable_object_lifetimes(lifetimes, rf::SimulationStateDispatch::LifetimeCheckpoints::required);
    lifetimes.begin_new_world();
    require(lifetimes.record(3, 5, 0xffff), "Initial lifetime fixture state unavailable");
    const auto payload = dispatch.encode();
    std::vector<std::uint8_t> bytes{'R', 'O', 'N', 'M', 'O', 'D', 'S', 1, 0, 0, 0, 0};
    store(bytes.data(), 8, static_cast<std::uint32_t>(payload.size()));
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    bytes.push_back(0x9a); // First byte of a possible native replay continuation.

    LoadStream embedded{nullptr, bytes, 0, 0};
    require(dispatch.load(nullptr, &embedded, base) == 0 && lifetimes.generation(3, 5, 0xffff) == 1 &&
            embedded.cursor == bytes.size() - 1 && bytes[embedded.cursor] == 0x9a,
            "Required state must restore successfully without consuming the next native section");
    LoadStream missing{nullptr, std::span{bytes}.last(1), 0, 0};
    require(dispatch.load(nullptr, &missing, base) != 0 && !lifetimes.generation(3, 5, 0xffff),
            "A missing required section must fail without leaving old lifetimes active");
    require(dispatch.decode(payload), "Could not reestablish the fixture checkpoint");
    LoadStream failed{nullptr, bytes, 0, 7};
    require(dispatch.load(nullptr, &failed, base) == 7 && failed.cursor == 0 &&
            !lifetimes.generation(3, 5, 0xffff), "Native load failure must not read or publish host state");
    rf::SimulationStateDispatch compatible;
    compatible.enable_object_lifetimes(lifetimes, rf::SimulationStateDispatch::LifetimeCheckpoints::optional);
    const std::array<std::uint8_t, 4> tail{0x19, 0x9a, 0x11, 0x22};
    require(compatible.decode(payload), "Could not seed the checkpoint before loading a stock save");
    LoadStream gzip{&tail, tail, 1, 0};
    LoadStream plain{nullptr, tail, 1, 0};
    require(compatible.load(nullptr, &gzip, base) == 0 && gzip.cursor == 1 &&
            compatible.load(nullptr, &plain, base) == 0 && plain.cursor == 1 &&
            !lifetimes.record(3, 5, 0xffff) && compatible.checksum() == 0 && compatible.encode().empty(),
            "Legacy continuation must be rewound with the correct result for both stream types");

    LoadStream prompt_failure{nullptr, tail, 1, 0, true};
    LoadStream truncated_marker{nullptr, std::span{bytes}.first(5), 0, 0};
    auto future = bytes;
    future[7] = 2;
    LoadStream future_marker{nullptr, future, 0, 0};
    LoadStream truncated_block{nullptr, std::span{bytes}.first(bytes.size() - 2), 0, 0};
    require(compatible.load(nullptr, &prompt_failure, base) != 0 &&
            compatible.load(nullptr, &truncated_marker, base) != 0 &&
            compatible.load(nullptr, &future_marker, base) != 0 &&
            compatible.load(nullptr, &truncated_block, base) != 0 && compatible.checksum() == 0,
            "The legacy path must reject failed rewinds and invalid extensions");

    LoadStream retry{nullptr, bytes, 0, 0};
    require(compatible.load(nullptr, &retry, base) == 0 && lifetimes.generation(3, 5, 0xffff) == 1 &&
            retry.cursor == bytes.size() - 1, "The compatible tracker must still restore a complete checkpoint");
    lifetimes.invalidate();
    require(manager.remove("required checkpoint load probes"), "Checkpoint fixture rollback failed");
}

std::uintptr_t read_replay_site, open_replay_site, close_replay_site;
std::uintptr_t check_network_site, select_network_site, read_network_site, network_game;
std::uint8_t* network_mode_flag;
std::filesystem::path requested_replay, opened_replay;
std::FILE* opened_stream;
int stream_opens, network_ui_starts, network_start_cleanup;
bool abort_opened_header, request_network_playback, agree_network_playback;
std::function<void()> apply_native_replay_selection;
std::string expected_network_manifest;
bool actual_packet_frame, refuse_packet_seek;
int payload_reads;
const std::string fixture_executable(64, 'a'), fixture_simulation(64, 'b');

__declspec(naked) int invoke_replay_header(void*) {
    __asm {
        mov ecx, [esp + 4]
        jmp dword ptr [read_replay_site]
    }
}

__declspec(naked) void* invoke_replay_stream(void*, const wchar_t*, const wchar_t*, const char*) {
    __asm {
        push edi
        mov edi, [esp + 8]
        mov ecx, [esp + 12]
        mov edx, [esp + 16]
        push ecx
        push dword ptr [esp + 24]
        jmp dword ptr [open_replay_site]
    }
}

__declspec(naked) void return_replay_stream() {
    __asm {
        pop edi
        ret
    }
}

__declspec(naked) void invoke_replay_close(void*) {
    __asm {
        mov ecx, [esp + 4]
        jmp dword ptr [close_replay_site]
    }
}

__declspec(naked) void return_from_probe() { __asm ret }

__declspec(naked) void finish_packet_eof() {
    __asm {
        cmp byte ptr [actual_packet_frame], 0
        je close_probe
        pop edi
        pop esi
        or eax, 0xffffffff
        pop ebx
        mov esp, ebp
        pop ebp
        ret 16
    close_probe:
        ret
    }
}

__declspec(naked) int invoke_network_start(void*, void*) {
    __asm {
        push edi
        mov edi, [esp + 8]
        mov ecx, [esp + 12]
        jmp dword ptr [check_network_site]
    }
}

__declspec(naked) void invoke_network_selection(std::uintptr_t, const void*) {
    __asm {
        mov ecx, [esp + 4]
        push dword ptr [esp + 8]
        jmp dword ptr [select_network_site]
    }
}

__declspec(naked) int invoke_network_header(void*) {
    __asm {
        mov ecx, [esp + 4]
        jmp dword ptr [read_network_site]
    }
}

__declspec(naked) void observe_network_ui() {
    __asm {
        or byte ptr [eax + 0x820], 0x10
        inc dword ptr [network_ui_starts]
        ret
    }
}

__declspec(naked) void resume_game_start() {
    __asm {
        setnz al
        movzx eax, al
        pop edi
        ret
    }
}

__declspec(naked) void finish_aborted_start() {
    __asm {
        mov eax, -1
        pop edi
        ret
    }
}

void __fastcall observe_game_close(std::uintptr_t game, void*, int full) {
    require(game == network_game && full == 1, "Rejected network replay did not use the game's normal shutdown ABI");
    ++network_start_cleanup;
}

void __fastcall native_check_network(std::uintptr_t manager, void*) {
    if (request_network_playback) invoke_network_selection(manager, &requested_replay);
}

void __fastcall native_select_network(void* record_game, void*, const void*) {
    *network_mode_flag = 1;
    invoke_network_header(record_game);
}

void* __cdecl read_staged_gzip(const wchar_t* name, const wchar_t* wide_mode, const char* mode,
                               const wchar_t* stack_name) {
    require(std::wcscmp(name, stack_name) == 0 && std::wcscmp(wide_mode, L"rb") == 0 && std::strcmp(mode, "rb") == 0,
            "Replay bridge changed the native gzip ABI");
    opened_replay = name;
    ++stream_opens;
    opened_stream = _wfsopen(name, wide_mode, _SH_DENYNO);
    return opened_stream;
}

__declspec(naked) void gzip_probe() {
    __asm {
        push dword ptr [esp + 8]
        push dword ptr [esp + 8]
        push edx
        push ecx
        call read_staged_gzip
        add esp, 16
        ret
    }
}

int __cdecl read_probe_gzip(std::FILE* stream, void* output, int size) {
    require(stream == opened_stream && size > 0, "Invalid native gzip probe read");
    return static_cast<int>(std::fread(output, 1, size, stream));
}

__declspec(naked) void gzip_read_probe() {
    __asm {
        push dword ptr [esp + 4]
        push edx
        push ecx
        call read_probe_gzip
        add esp, 12
        ret
    }
}

int __fastcall native_header_probe(std::uint8_t* record, void*) {
    const auto stream = invoke_replay_stream(record + 0x40, requested_replay.c_str(), L"rb", "rb");
    if (stream && apply_native_replay_selection) {
        store(record, 0x2c + 8, std::uint16_t{5});
        apply_native_replay_selection();
    }
    return stream && !abort_opened_header;
}

// The original string-assignment prologue has already saved EBP, ESI and EDI.
__declspec(naked) void clear_rejected_replay_name_probe() {
    __asm {
        mov word ptr [ecx + 8], 0
        mov eax, ecx
        pop edi
        pop esi
        pop ebp
        ret 4
    }
}

void __fastcall native_close_probe(void* file, void*) {
    require(opened_stream && std::filesystem::exists(opened_replay), "Staged replay was released before the native close");
    std::fclose(opened_stream);
    opened_stream = nullptr;
    store(file, 0, std::uintptr_t{});
    store(file, 4, std::uintptr_t{});
}

int __fastcall read_replay_field(void* file, void*, void* output, int size) {
    require(load<std::FILE*>(reinterpret_cast<std::uintptr_t>(file), 4) == opened_stream &&
            size > 0 && size <= 512, "Native replay field read has unsafe arguments");
    if (size > 4) ++payload_reads;
    return static_cast<int>(std::fread(output, 1, size, opened_stream));
}

int __fastcall seek_replay_field(void*, void*, int offset, int) {
    return refuse_packet_seek ? 1 : std::fseek(opened_stream, offset, SEEK_SET);
}

int __fastcall tell_replay_field(void*, void*) { return std::ftell(opened_stream); }

std::vector<std::uint8_t> replay_selection_prefix(bool picked = true, bool local_game = true, bool named_setup = false);

void verify_native_package_reads(std::uint8_t* image, const std::filesystem::path& path, void* record,
                                 const rf::replay_archive::Session& session,
                                 std::span<const Registration> registrations) {
    const std::pair<unsigned, unsigned> operands[]{
        {0x552dbe, 0x6c55d8}, {0x552df4, 0x6c55b4}, {0x552e57, 0xae12e4},
        {0x552e9d, 0xae12e4}, {0x552eb2, 0xae12e4}, {0x552ed1, 0xae12e4}, {0x552ef5, 0xae12e4},
    };
    for (const auto& [operand, target] : operands)
        write_mapped(image, operand, base + target);
    write_mapped(image, 0x6c55d8, &std::feof);
    write_mapped(image, 0x6c55b4, &std::fread);
    DWORD protection{};
    require(VirtualProtect(image + 0xae12e4, sizeof(int), PAGE_READWRITE, &protection) != FALSE,
            "Could not make native replay diagnostic counter writable");
    const auto file = static_cast<std::uint8_t*>(record) + 0x40;
    actual_packet_frame = true;
    using rf::command_framing::PacketFormat;
    const auto archive_path = path.parent_path() / L"packet-archive.ronreplay";
    const auto open = [&](std::span<const std::uint8_t> bytes, std::optional<PacketFormat> format = {},
                          bool forward = false, std::span<const rf::replay_archive::ObservedInput> inputs = {}) {
        const auto prefix = format ? replay_selection_prefix(false) : std::vector<std::uint8_t>{};
        {
            std::ofstream native(path, std::ios::binary);
            if (!prefix.empty()) native.write(reinterpret_cast<const char*>(prefix.data()), prefix.size());
            native.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        }
        requested_replay = path;
        if (format) {
            const rf::Handle out(CreateFileW(archive_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                             FILE_ATTRIBUTE_NORMAL, nullptr));
            require(static_cast<bool>(out), "Could not create packet archive fixture");
            constexpr std::array schemas{rf::host_commands::Schema{kind, version}};
            auto recorded = session;
            const auto selected = rf::multiplayer_fingerprint::replay_packages_fingerprint({}, {path.parent_path(), "en", false});
            if (!inputs.empty()) {
                recorded.selected_packages_sha256 = selected;
                recorded.observed_inputs = inputs;
            }
            rf::replay_archive::write(path, out.get(), recorded, schemas, *format);
            requested_replay = archive_path;
        }
        if (forward) {
            {
                const auto playback = rf::replay_archive::admit(archive_path, session, registrations);
                require(playback.has_value(), "Could not read the packet manifest for agreement");
                expected_network_manifest = playback->manifest_sha256();
            }
            require(invoke_network_start(reinterpret_cast<void*>(network_game), record) == 1,
                    "Could not open checked packet fixture for forwarding");
        } else {
            require(invoke_replay_header(record) == 1, "Could not open packet fixture as a native replay");
        }
        require(std::fseek(opened_stream, static_cast<long>(prefix.size()), SEEK_SET) == 0,
                "The packet fixture could not pass its native replay prefix");
        store(file, 0, std::uintptr_t{});
        store(file, 4, opened_stream);
    };
    const auto close = [&] {
        actual_packet_frame = false;
        invoke_replay_close(file);
        actual_packet_frame = true;
    };
    using NativeRead = int (__thiscall *)(void*, void*, int, int, int);
    const auto read = reinterpret_cast<NativeRead>(base + 0x552d90);
    std::array<std::uint8_t, 0x218> package{};
    constexpr std::size_t header = 18;
    std::array<std::uint8_t, header + 512> bytes{};
    store(bytes.data(), 0, 42);
    store(bytes.data(), 4, seat);
    store(bytes.data(), 8, 1);
    store(bytes.data(), 12, stamp);
    std::fill(bytes.begin() + header, bytes.end(), std::uint8_t{0x6b});
    store(bytes.data(), 16, std::uint16_t{512});

    open(bytes);
    require(read(record, package.data(), 41, -1, 0) == 0 && std::ftell(opened_stream) == 0,
            "A future frame no longer rewinds to the original record");
    require(read(record, package.data(), 42, seat - 1, 0) == 0 && std::ftell(opened_stream) == 0,
            "A different seat no longer rewinds to the original record");
    require(read(record, package.data(), 42, seat, 0) == 1 &&
            load<std::uint16_t>(reinterpret_cast<std::uintptr_t>(package.data()), 0x10) == 512 &&
            std::equal(package.begin() + 0x12, package.begin() + 0x212, bytes.begin() + header),
            "A maximum-size replay packet did not survive the exact reader");
    close();

    store(bytes.data(), 16, std::uint16_t{0});
    const auto reads_before_empty = payload_reads;
    open(std::span{bytes}.first(header));
    require(read(record, package.data(), 42, seat, 0) == 1 && payload_reads == reads_before_empty &&
            load<std::uint16_t>(reinterpret_cast<std::uintptr_t>(package.data()), 0x10) == 0,
            "An empty native replay packet was incorrectly treated as truncated");
    close();

    const auto check_rejection = [&](std::span<const std::uint8_t> input, std::optional<PacketFormat> format = {}) {
        open(input, format);
        package.fill(0xbb);
        require(read(record, package.data(), 42, seat, 1) == -1 && !opened_stream &&
                load<std::uint32_t>(reinterpret_cast<std::uintptr_t>(package.data()), 8) == 0 &&
                load<std::uint16_t>(reinterpret_cast<std::uintptr_t>(package.data()), 0x10) == 0 && package[0x212] == 0xbb,
                "Malformed replay bytes returned a package or bypassed native close");
    };
    const auto before_payload_reads = payload_reads;
    for (const auto size : {3, 5, 9, 13, 17})
        check_rejection(std::span{bytes}.first(size));
    store(bytes.data(), 4, -1);
    check_rejection(std::span{bytes}.first(header));
    store(bytes.data(), 4, 8);
    check_rejection(std::span{bytes}.first(header));
    store(bytes.data(), 4, seat);
    store(bytes.data(), 16, std::uint16_t{513});
    check_rejection(std::span{bytes}.first(header));
    store(bytes.data(), 16, std::uint16_t{0xffff});
    check_rejection(std::span{bytes}.first(header));
    require(payload_reads == before_payload_reads, "Bad length reached the native payload read");
    store(bytes.data(), 16, std::uint16_t{8});
    check_rejection(std::span{bytes}.first(header + 5));
    require(payload_reads == before_payload_reads + 1, "Short-body probe did not exercise the native body read");

    open(std::span{bytes}.first(header + 8));
    refuse_packet_seek = true;
    require(read(record, package.data(), 41, -1, 1) == -1 && !opened_stream,
            "A failed replay rewind did not stop subsequent reads");
    refuse_packet_seek = false;

    using rf::command_framing::Encoding;
    using rf::command_framing::Padding;
    constexpr PacketFormat solo{Encoding::plaintext, Padding::none, 0};
    constexpr std::array<std::uint8_t, 7> commands{rf::host_commands::opcode, 6, 0, version, kind, 42, 1};
    std::ranges::copy(commands, bytes.begin() + header);
    store(bytes.data(), 16, static_cast<std::uint16_t>(commands.size()));
    const auto packet = std::span{bytes}.first(header + commands.size());
    const auto calls_before_validation = record_calls;
    open(packet, solo);
    require(read(record, package.data(), 42, seat, 0) == 1 &&
            std::equal(commands.begin(), commands.end(), package.begin() + header),
            "An archived host command and adjacent stock command did not pass the native reader");
    close();

    bytes[header + 5] = 43;
    check_rejection(packet, solo);
    bytes[header + 5] = 42;
    bytes[header + 6] = 2;
    check_rejection(packet, solo);
    require(record_calls == calls_before_validation, "Replay validation executed the host command");

    // For this seed Vanilla emits one pad byte after the six-byte command.
    constexpr PacketFormat network{Encoding::network_recording, Padding::vanilla, 0x123400};
    bytes[header + 6] = 0xff;
    for (std::size_t index = 0; index + 1 < commands.size(); index += 2) {
        bytes[header + index] ^= 0x34;
        bytes[header + index + 1] ^= 0x12;
    }
    open(packet, network);
    require(read(record, package.data(), 42, seat, 0) == 1 &&
            std::equal(packet.begin() + header, packet.end(), package.begin() + header),
            "The native reader did not preserve the checked network recording representation");
    close();
    check_rejection(packet, solo);

    const auto game = reinterpret_cast<std::uint8_t*>(network_game);
    store(game, 0x10, network.seed);
    const auto diag = reinterpret_cast<const int*>(image + 0xae12e4);
    const auto before_forward = *diag;
    open(packet, network, true);
    require(read(record, package.data(), 42, seat, 0) == 1 &&
            std::equal(commands.begin(), commands.end() - 1, package.begin() + header) &&
            package[header + 6] == 0xff && *diag - before_forward == static_cast<int>(packet.size()),
            "Native forwarding did not receive plaintext with the original padding and file accounting");
    close();

    store(game, 0x10, network.seed + 1);
    open(packet, network, true);
    require(read(record, package.data(), 42, seat, 0) == -1 && !opened_stream,
            "A divergent live seed reached the native sender");
    store(game, 0x10, network.seed);

    std::ranges::copy(commands, bytes.begin() + header);
    store(bytes.data(), 16, std::uint16_t{6});
    const auto solo_packet = std::span{bytes}.first(header + 6);
    const auto before_padding = *diag;
    open(solo_packet, solo, true);
    require(read(record, package.data(), 42, seat, 0) == 1 &&
            load<std::uint16_t>(reinterpret_cast<std::uintptr_t>(package.data()), 0x10) == 7 &&
            std::equal(commands.begin(), commands.end() - 1, package.begin() + header) &&
            package[header + 6] == 0 && *diag - before_padding == static_cast<int>(solo_packet.size()),
            "Solo playback did not gain only the native network padding before forwarding");
    close();

    store(game, 0x10, std::uint32_t{0x5100});
    store(bytes.data(), 16, std::uint16_t{2});
    bytes[header] = 1;
    bytes[header + 1] = 1;
    open(std::span{bytes}.first(header + 2), solo, true);
    require(read(record, package.data(), 42, seat, 0) == -1 && !opened_stream,
            "An encoded short packet could be mistaken for an unencoded drop by the receiver");

    store(bytes.data(), 16, std::uint16_t{3});
    bytes[header] = 0x50;
    bytes[header + 1] = 0x07;
    bytes[header + 2] = 0x01;
    open(std::span{bytes}.first(header + 3), {PacketFormat{Encoding::network_recording, Padding::vanilla, 0x5100}}, true);
    require(read(record, package.data(), 42, seat, 0) == 1 &&
            std::equal(bytes.begin() + header, bytes.begin() + header + 3, package.begin() + header),
            "A locally recorded short drop was incorrectly decoded before native send");
    close();

    store(game, 0x10, network.seed);
    store(bytes.data(), 16, std::uint16_t{512});
    std::fill(bytes.begin() + header, bytes.end(), std::uint8_t{1});
    open(bytes, solo, true);
    package[0x212] = 0xab;
    require(read(record, package.data(), 42, seat, 0) == -1 && !opened_stream && package[0x212] == 0xab,
            "Repadding an oversized solo packet published a partial packet or overran its payload");

    rf::replay_playback::enable_gameplay_input_observation(true);
    std::ranges::copy(commands, bytes.begin() + header);
    store(bytes.data(), 16, static_cast<std::uint16_t>(commands.size()));
    std::vector<std::uint8_t> two_packets(packet.begin(), packet.end());
    two_packets.insert(two_packets.end(), packet.begin(), packet.end());
    const std::array<std::uint8_t, 3> scenario{'s', 'c', 'x'}, script{'b', 'h', 's'}, changed{'x', 'h', 's'};
    const std::array observed{rf::replay_archive::ObservedInput{RF_MOD_SCENARIO_READ, 3, 0, rf::sha256(scenario)},
                              rf::replay_archive::ObservedInput{RF_MOD_BHS_READ, 3, 1, rf::sha256(script)}};
    const auto observe_scenario = [&] {
        rf::replay_playback::observe_gameplay_input(RF_MOD_SCENARIO_READ, scenario.data(), scenario.size());
    };
    open(two_packets, solo, false, observed);
    observe_scenario();
    require(read(record, package.data(), 41, -1, 0) == 0 &&
            read(record, package.data(), 42, -1, 0) == 1, "A rewind advanced the replay-input boundary");
    rf::replay_playback::observe_gameplay_input(RF_MOD_BHS_READ, script.data(), script.size());
    require(read(record, package.data(), 42, -1, 0) == 1, "Matching BHS bytes did not admit the next packet");
    close();

    open(two_packets, solo, false, observed);
    require(read(record, package.data(), 42, -1, 1) == -1 && !opened_stream,
            "The first replay packet was returned before its required scenario read");

    open(two_packets, solo, false, observed);
    observe_scenario();
    require(read(record, package.data(), 42, -1, 1) == 1, "Missing script fixture did not reach the checkpoint");
    require(read(record, package.data(), 42, -1, 1) == -1 && !opened_stream,
            "A missing BHS read let the next replay packet through");

    open(two_packets, solo, false, observed);
    observe_scenario();
    require(read(record, package.data(), 42, -1, 1) == 1, "BHS mismatch fixture did not advance");
    rf::replay_playback::observe_gameplay_input(RF_MOD_BHS_READ, changed.data(), changed.size());
    require(read(record, package.data(), 42, -1, 1) == -1 && !opened_stream,
            "Changed BHS bytes let the next replay packet through");
    const std::array first_bhs{rf::replay_archive::ObservedInput{RF_MOD_BHS_READ, 3, 0, rf::sha256(script)}};
    const std::array<std::uint8_t, 4> startup_other_script{'o', 't', 'h', 'r'};
    const auto startup_log = path.parent_path() / L"initial-bhs.log";
    rf::configure_runtime_log(startup_log);
    open(two_packets, solo, false, first_bhs);
    const auto saved_flags = *reinterpret_cast<const std::uint32_t*>(image + 0x8c21b0);
    const auto saved_length = load<std::uint16_t>(reinterpret_cast<std::uintptr_t>(game), 0x508);
    write_mapped(image, 0x8c21b0, std::uint32_t{0x80});
    store(game, 0x508, std::uint16_t{10});
    rf::replay_playback::observe_gameplay_input(RF_MOD_BHS_READ, startup_other_script.data(), startup_other_script.size());
    const auto rejected_startup_bhs = read(record, package.data(), 42, -1, 1) == -1 && !opened_stream;
    write_mapped(image, 0x8c21b0, saved_flags);
    store(game, 0x508, saved_length);
    rf::configure_runtime_log(L"NUL");
    std::string startup_message;
    {
        std::ifstream log(startup_log, std::ios::binary);
        startup_message.assign(std::istreambuf_iterator<char>(log), {});
    }
    std::filesystem::remove(startup_log);
    require(rejected_startup_bhs && startup_message.contains(
        "REPLAY initial BHS: header named setup script false, live name length 10, native load flags 0x00000080") &&
        startup_message.contains(rf::sha256(script)) && startup_message.contains(rf::sha256(startup_other_script)),
        "An initial BHS mismatch must report the actual and expected hashes and the live native script state");

    rf::replay_playback::enable_gameplay_input_observation(false);
    actual_packet_frame = false;
    DWORD unused{};
    require(VirtualProtect(image + 0xae12e4, sizeof(int), protection, &unused) != FALSE,
            "Could not restore native replay diagnostic protection");
}

std::uintptr_t recorded_native_package{};
std::uintptr_t recorded_native_instance{};
unsigned native_header_writes{}, native_package_writes{}, native_finalizations{};
std::wstring fixture_recording_name;
bool refuse_recording_name{};

void __stdcall probe_recording_name(void* target, const wchar_t* name) {
    if (refuse_recording_name) return;
    fixture_recording_name = name;
    store(target, 0, fixture_recording_name.c_str());
    store(target, 8, static_cast<std::uint16_t>(fixture_recording_name.size()));
    store(target, 10, std::uint8_t{1});
}

__declspec(naked) void assign_recording_name_probe() {
    __asm {
        push edi
        push ecx
        call probe_recording_name
        pop edi
        pop esi
        pop ebp
        ret 4
    }
}

void __fastcall count_native_finalization(void*, void*, int) noexcept { ++native_finalizations; }
bool short_native_compression{};

std::uint32_t __fastcall count_native_compression(void*, void*, const std::uint8_t*, std::uint32_t size) noexcept {
    return short_native_compression ? size - 1 : size;
}

__declspec(naked) std::uint32_t invoke_record_compression(std::uintptr_t, void*, const std::uint8_t*, std::uint32_t) {
    __asm {
        mov eax, [esp + 4]
        mov ecx, [esp + 8]
        push dword ptr [esp + 16]
        push dword ptr [esp + 16]
        jmp eax
    }
}

std::uint32_t invoke_record_package(std::uintptr_t site, void* receiver, void* argument);

std::span<const std::uint8_t> fixture_written_header;
unsigned fixture_walk_tags{}, fixture_walk_data{};

void __fastcall save_walk_tag_probe(void*, void*, const void*) noexcept { ++fixture_walk_tags; }
void __fastcall save_walk_bytes_probe(void*, void*, const void*, const void*) noexcept { ++fixture_walk_data; }

void __fastcall game_header_walk_probe(void*, void*, void* walker) {
    using WriteTag = void (__thiscall *)(void*, const void*);
    using WriteBytes = void (__thiscall *)(void*, const void*, const void*);
    const auto* const methods = load<const std::uintptr_t*>(reinterpret_cast<std::uintptr_t>(walker), 0);
    const auto emit_tag = reinterpret_cast<WriteTag>(methods[1]);
    const auto emit_bytes = reinterpret_cast<WriteBytes>(methods[0]);
    std::array<std::uint8_t, 0x14> tag{};
    tag[0x10] = fixture_written_header[0];
    emit_tag(walker, tag.data());
    tag[0x10] = fixture_written_header[1];
    emit_tag(walker, tag.data());
    emit_bytes(walker, fixture_written_header.data() + 2, fixture_written_header.data() + fixture_written_header.size());
}

void __fastcall count_native_header(void* record, void*) noexcept {
    ++native_header_writes;
    recorded_native_instance = reinterpret_cast<std::uintptr_t>(record);
    std::array<std::uint8_t, 0x2c> walker{};
    store(walker.data(), 0, base + 0x735ac4);
    store(walker.data(), 0x28, base + 0xa8f7e8);
    invoke_record_package(base + 0x552af4, record, walker.data());
    require(load<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(walker.data()), 0) == base + 0x735ac4,
            "Replay header observation left the native writer's table changed");
}

void __fastcall count_native_package(void* record, void*, void* packet) noexcept {
    ++native_package_writes;
    recorded_native_instance = reinterpret_cast<std::uintptr_t>(record);
    recorded_native_package = reinterpret_cast<std::uintptr_t>(packet);
}

__declspec(naked) std::uint32_t invoke_record_package(std::uintptr_t, void*, void*) {
    __asm {
        mov eax, [esp + 4]
        mov ecx, [esp + 8]
        push dword ptr [esp + 12]
        jmp eax
    }
}

std::vector<std::uint8_t> replay_selection_prefix(const rf::replay_header::Selection& selection) {
    std::vector<std::uint8_t> bytes{0x16, 0x42};
    const auto append = [&](const auto& value) {
        const auto offset = bytes.size();
        bytes.resize(offset + sizeof(value));
        store(bytes.data(), offset, value);
    };
    const auto string = [&](std::wstring_view value) {
        append(static_cast<std::uint32_t>(value.size()));
        const auto offset = bytes.size();
        bytes.resize(offset + value.size() * sizeof(wchar_t));
        if (!value.empty()) std::memcpy(bytes.data() + offset, value.data(), value.size() * sizeof(wchar_t));
    };
    string(L"(Version: 00.2024.06.2000)");
    bytes.resize(bytes.size() + 54);
    for (unsigned seat_index = 0; seat_index < 8; ++seat_index) {
        append(std::uint8_t{0x50});
        append(static_cast<std::uint16_t>(seat_index == 3));
        if (seat_index == 3) {
            bytes.resize(bytes.size() + 57);
            string(L"Fixture seat");
        }
    }
    append(selection.scenario.id);
    string(selection.scenario_script);
    string(selection.scenario_path);
    string(selection.scenario.directory);
    append(selection.game.id);
    string(selection.game.directory);
    return bytes;
}

std::vector<std::uint8_t> replay_selection_prefix(bool picked, bool local_game, bool named_setup) {
    rf::replay_header::Selection selection{};
    selection.scenario_script = named_setup ? L"Fixture Script" : picked ? L"Fixture Script.bhs" : L"";
    if (picked) {
        selection.scenario_path = L"Fixture World.scx";
        selection.scenario = {10987654321, L"Workshop path"};
    }
    if (local_game && (picked || named_setup))
        selection.game = {rf::replay_header::PackageSelection::local_id, L"Fixture Local Game Mod"};
    return replay_selection_prefix(selection);
}

void verify_replay_bhs_bundle() {
    using namespace rf::replay_archive;
    const auto folder = std::filesystem::temp_directory_path();
    const auto stem = std::wstring(L"ronmodbase-bhs-bundle-") + std::to_wstring(GetCurrentProcessId());
    const auto native_path = folder / (stem + L".rec");
    const auto archive_path = folder / (stem + L".ronreplay");
    const auto stage_path = folder / (stem + L"-staged.rec");
    struct FixtureFiles {
        std::array<std::filesystem::path, 3> paths;
        ~FixtureFiles() { for (const auto& path : paths) DeleteFileW(path.c_str()); }
    } fixture{{native_path, archive_path, stage_path}};
    const std::string native_bytes = "original native replay bytes";
    {
        std::ofstream native(native_path, std::ios::binary);
        native << native_bytes;
        require(static_cast<bool>(native), "Could not write BHS replay native fixture");
    }

    BhsBundle bundle{
        {{"profile/bonus.bhs", {'a', 'd', 'd'}}, {"game/No_Nukes.bhs", {'n', 'o'}},
         {"profile/lib/helpers.bhs", {'l', 'i', 'b'}}, {"profile/lang/bonus.xml", {'x', 'm', 'l'}}},
        {{1, true, true}, {0, false, false}}};
    const std::string executable(64, '1'), simulation(64, '2'), packages(64, '3');
    const Session session{executable, simulation, packages, {}, {}, {}, &bundle};
    const auto save = [&](const Session& recorded) {
        const rf::Handle out(CreateFileW(archive_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                         FILE_ATTRIBUTE_NORMAL, nullptr));
        require(static_cast<bool>(out), "Could not create BHS replay archive fixture");
        write(native_path, out.get(), recorded, {}, {});
    };
    save(session);
    auto playback = admit(archive_path, session, {});
    require(!playback && playback.error() == Rejection::unchecked_bhs_bundle,
            "BHS replay playback admission accepted sources without a verifier");
    playback = admit(archive_path, session, {}, {}, {}, ReadPurpose::metadata);
    require(playback && playback->bhs_bundle() && *playback->bhs_bundle() == bundle,
            "BHS replay metadata did not preserve source bytes, execution order or options");
    playback = admit(archive_path, session, {}, {}, {}, ReadPurpose::playback, {}, {},
        {&bundle, +[](void* context, const Playback& admitted, const BhsBundle& checked) {
            return admitted.bhs_bundle() == &checked && checked == *static_cast<const BhsBundle*>(context);
        }});
    require(playback.has_value(), "BHS replay did not admit its verified source bundle");
    {
        const auto pinned = playback->stage(stage_path);
        std::ifstream staged(stage_path, std::ios::binary);
        const std::string staged_bytes((std::istreambuf_iterator<char>(staged)), {});
        require(staged_bytes == native_bytes, "The BHS bundle leaked into the staged native replay");
    }
    const auto source_directory = folder / (stem + L"-sources");
    {
        const StagedBhsBundle staged(source_directory, *playback->bhs_bundle());
        std::ifstream input(staged.path(2), std::ios::binary);
        require(std::string((std::istreambuf_iterator<char>(input)), {}) == "lib",
                "A staged BHS Include was missing or contained different bytes");
        const rf::Handle writable(CreateFileW(staged.path(2).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        require(!writable, "Another writer could modify pinned replay sources");
        bool collision_rejected = false;
        try {
            const StagedBhsBundle collision(source_directory, *playback->bhs_bundle());
        } catch (const std::runtime_error&) {
            collision_rejected = true;
        }
        require(collision_rejected && std::filesystem::exists(staged.path(2)),
                "Staging reused or damaged an existing source directory");
    }
    require(!std::filesystem::exists(source_directory), "Private BHS sources were not cleaned up");
    {
        namespace session = rf::automatic_script_session;
        const auto logical_library = folder / L"installed-scenario-library" / L"helpers.bhs";
        const std::array aliases{session::SourceAlias{logical_library, 2}};
        const session::PreparedBundle staged(source_directory, *playback->bhs_bundle(), aliases);
        const auto order = staged.order();
        require(order.size() == 2 && order.front().source.empty() && order.back().source.filename() == L"bonus.bhs",
                "A staged BHS bundle moved the original game script's place in the order");
        const auto& resolver = order.back().resolver;
        const auto* mapped = resolver.resolve(resolver.owner, logical_library.native());
        require(mapped && std::filesystem::path(mapped) == source_directory / L"profile" / L"lib" / L"helpers.bhs" &&
                !resolver.resolve(resolver.owner, (folder / L"unrecorded.bhs").native()),
                "Archived BHS resolution did not pin the recorded Include or fell back to an unrecorded file");
    }
    playback = std::unexpected(Rejection::file_error); // Release the archive before changing the fixture.
    {
        std::fstream archive(archive_path, std::ios::binary | std::ios::in | std::ios::out);
        const std::string data((std::istreambuf_iterator<char>(archive)), {});
        const auto offset = data.find("profile/bonus.bhs");
        require(offset != data.npos, "Could not locate BHS archive data for the tamper check");
        archive.seekp(static_cast<std::streamoff>(offset));
        archive.put('X');
        require(static_cast<bool>(archive), "Could not mutate BHS archive fixture");
    }
    playback = admit(archive_path, session, {}, {}, {}, ReadPurpose::metadata);
    require(!playback && playback.error() == Rejection::invalid_archive, "A modified BHS bundle passed integrity checks");

    const auto rejects = [&] {
        try {
            save(session);
            return false;
        } catch (const std::invalid_argument&) {
            return true;
        }
    };
    bundle.files[2].relative_path = "../escape.bhs";
    require(rejects(), "A BHS bundle accepted a traversal path");
    bundle.files[2].relative_path = "profile/NUL.bhs";
    require(rejects(), "A BHS bundle accepted a device path");
    bundle.files[2].relative_path = "profile/BONUS.bhs";
    require(rejects(), "A BHS bundle accepted case-insensitively duplicate paths");
    bundle.files[2].relative_path = "profile/lib/helpers.bhs";
    bundle.roots[1] = {3, false, false};
    require(rejects(), "A BHS bundle accepted an XML file as a script root");

    bundle.roots = {{0, false, false}, {BhsRoot::native_slot, true, true}};
    require(rejects(), "A portable native BHS slot cannot override the game's pause policy");
    bundle.roots[1] = {BhsRoot::native_slot, false, false};
    require(rejects(), "A portable native BHS slot cannot stand in for an additional script source");
    bundle.roots[1] = {BhsRoot::native_slot, true, false};
    bundle.roots.push_back({1, true, false});
    require(rejects(), "A BHS archive cannot contain two native game-script slots");

    auto legacy = session;
    legacy.bhs_bundle = nullptr;
    legacy.object_layout = rf::object_capacity::Layout{15000, 3000};
    save(legacy);
    playback = admit(archive_path, legacy, {}, {}, {}, ReadPurpose::metadata);
    require(playback && !playback->bhs_bundle() && playback->object_layout() == legacy.object_layout,
            "The BHS replay codec rejected an existing archive format");
}

void verify_replay_header_selection() {
    using rf::replay_header::read_selection;
    auto header = replay_selection_prefix();
    constexpr auto settings = 6 + std::wstring_view(L"(Version: 00.2024.06.2000)").size() * sizeof(wchar_t) + 24;
    header[settings + 1] = 16;
    header[settings + 2] = 6;
    const auto expected = read_selection(header);
    require(expected && expected->scenario_script == L"Fixture Script.bhs" &&
            expected->scenario_path == L"Fixture World.scx" &&
            expected->scenario.id == 10987654321 && expected->scenario.directory == L"Workshop path" &&
            expected->game.id == rf::replay_header::PackageSelection::local_id &&
            expected->game.directory == L"Fixture Local Game Mod" &&
            expected->map_style == 16 && expected->map_size_slot == 6,
            "The native replay header did not identify both selected packages and the scenario inputs");
    for (std::size_t n = 0; n < header.size(); ++n)
        require(!read_selection(std::span{header}.first(n)), "The replay selection reader accepted a truncated prefix");
    const auto game_block = header.size();
    constexpr std::size_t game_block_size = 404;
    const auto save_name = game_block + game_block_size + 8 + 32 + 4;
    auto world_header = header;
    world_header.resize(save_name + 4);
    store(world_header.data(), game_block + game_block_size, std::uint32_t{256});
    store(world_header.data(), game_block + game_block_size + 4, std::uint32_t{32});
    const auto fresh = rf::replay_header::read_world_start(world_header);
    require(fresh && fresh->object_count == 0 && !fresh->starts_from_save &&
            fresh->map_style == 16 && fresh->map_size_slot == 6,
            "The native fresh-start header carries the same style and slot even before object initialization");
    store(world_header.data(), game_block + 0x170, std::uint32_t{18000});
    constexpr std::wstring_view name{L"Fixture.sav"};
    store(world_header.data(), save_name, static_cast<std::uint32_t>(name.size()));
    world_header.resize(save_name + 4 + name.size() * sizeof(wchar_t));
    std::memcpy(world_header.data() + save_name + 4, name.data(), name.size() * sizeof(wchar_t));
    for (std::size_t n = game_block; n < world_header.size(); ++n)
        require(!rf::replay_header::read_world_start(std::span{world_header}.first(n)),
                "The replay world reader accepted truncated game data or a partial save name");
    world_header.push_back(0xf0);
    const auto resumed = rf::replay_header::read_world_start(world_header);
    require(resumed && resumed->object_count == 18000 && resumed->starts_from_save,
            "Read a widened recorded object count and an embedded save without requiring its bytes");
    store(world_header.data(), game_block + game_block_size + 4, std::uint32_t{31});
    require(!rf::replay_header::read_world_start(world_header) && read_selection(world_header),
            "An invalid semaphore must reject world metadata without changing the existing selection reader");

    const auto title_length = header[2];
    store(header.data(), 2, std::uint32_t{0x10000});
    require(!read_selection(header), "The replay selection reader accepted an impossible string size");
    store(header.data(), 2, std::uint32_t{title_length});
    header[6 + title_length * 2 + 54] = 0x51;
    require(!read_selection(header), "The replay selection reader accepted a foreign seat marker");
}

std::uintptr_t approved_recording_game{};
std::string approved_recording_simulation;

std::uint32_t __stdcall read_recording_simulation(std::uintptr_t game, char* output, std::uint32_t size) noexcept {
    if (game != approved_recording_game || size != approved_recording_simulation.size()) return 0;
    std::memcpy(output, approved_recording_simulation.data(), size);
    return 1;
}

__declspec(naked) int __cdecl choose_recorded_map_size(const void*, const void*) {
    __asm {
        push edi
        push ebx
        mov edi, [esp + 10h]
        call dword ptr [esp + 0ch]
        pop ebx
        pop edi
        ret
    }
}

__declspec(naked) int __cdecl initialize_recorded_world(const void*, void*, int, int) {
    __asm {
        mov eax, [esp + 4]
        mov ecx, [esp + 8]
        push dword ptr [esp + 10h]
        push dword ptr [esp + 10h]
        jmp eax
    }
}

__declspec(naked) void __cdecl invoke_replay_half_reset(const void*, void*) {
    __asm {
        push esi
        mov esi, [esp + 0ch]
        call dword ptr [esp + 8]
        pop esi
        ret
    }
}

int __fastcall accept_recorded_world(void* world, void*, int width, int height) {
    store(world, 0, width);
    store(world, 4, height);
    return 0;
}

void verify_recording_capture(std::uint8_t* image, std::size_t image_size) {
    namespace recording = rf::replay_recording;
    using rf::command_framing::Encoding;
    using rf::command_framing::Padding;
    constexpr unsigned header = 0x553941;
    constexpr unsigned finalize = 0x553994;
    constexpr unsigned record_rva = 0xa8f7a8;
    constexpr unsigned compression = 0x552ce9;
    constexpr unsigned solo = 0x53f170;
    constexpr unsigned incoming = 0x53fa3f;
    constexpr unsigned diagnostic = 0x53fbb3;
    constexpr unsigned drop = 0x559a38;
    constexpr unsigned streams = 0xa8f7e8;
    constexpr std::uint32_t seed = 0x123400;
    const auto session = +[]() noexcept -> rf::replay_archive::Session {
        return {fixture_executable, fixture_simulation};
    };
    const auto validate = +[](std::span<const std::uint8_t> body) noexcept {
        return body.size() == 1 && body.front() == 42;
    };
    const std::array registrations{Registration{kind, version, record, validate},
                                   Registration{kind + 1, version, record, validate}};

    auto probes = std::array{
        jump_probe(0x552a50, {0x55, 0x8b, 0xec, 0x6a, 0xff}, reinterpret_cast<std::uintptr_t>(count_native_header)),
        jump_probe(0x552fb0, {0x55, 0x8b, 0xec, 0x8b, 0x15, 0xec, 0x61, 0xc0, 0}, reinterpret_cast<std::uintptr_t>(count_native_package)),
        jump_probe(header + 5, {0xa1, 0xec, 0x61, 0xc0, 0}, reinterpret_cast<std::uintptr_t>(return_from_probe)),
        jump_probe(solo + 5, {0xb9, 0x88, 0xff, 0xe8, 0}, reinterpret_cast<std::uintptr_t>(return_from_probe)),
        jump_probe(incoming + 5, {0x8b, 0xce, 0xe8, 0xb5, 0xca, 0, 0}, reinterpret_cast<std::uintptr_t>(return_from_probe)),
        jump_probe(diagnostic + 5, {0xa1, 0xec, 0x61, 0xc0, 0}, reinterpret_cast<std::uintptr_t>(return_from_probe)),
        jump_probe(drop + 5, {0xc7, 0x45, 0xfc, 2, 0, 0, 0}, reinterpret_cast<std::uintptr_t>(return_from_probe)),
        jump_probe(0x62cc10, {0x55, 0x8b, 0xec, 0x8b, 0x41, 0x04}, reinterpret_cast<std::uintptr_t>(count_native_compression)),
        jump_probe(0x61dc68, {0x8b, 0xf1, 0x85, 0xff, 0x74, 0x3f}, reinterpret_cast<std::uintptr_t>(assign_recording_name_probe)),
        jump_probe(0x552b40, {0x55, 0x8b, 0xec, 0x6a, 0xff}, reinterpret_cast<std::uintptr_t>(count_native_finalization)),
        jump_probe(finalize + 5, {0x8b, 0x46, 0x68, 0x83, 0xc0, 0x07}, reinterpret_cast<std::uintptr_t>(return_from_probe)),
        jump_probe(compression + 5, {0x3b, 0xf8, 0x75, 0x47, 0x8d, 0x4d, 0xa4},
                   reinterpret_cast<std::uintptr_t>(return_from_probe)),
        jump_probe(0x189600, {0x55,0x8b,0xec,0xa1,0,0,0,0}, reinterpret_cast<std::uintptr_t>(game_header_walk_probe)),
        jump_probe(0x3d730, {0x55,0x8b,0xec,0x64,0xa1,0,0,0,0}, reinterpret_cast<std::uintptr_t>(save_walk_bytes_probe)),
        jump_probe(0x3d840, {0x55,0x8b,0xec,0x56,0x8b,0x75,0x08}, reinterpret_cast<std::uintptr_t>(save_walk_tag_probe)),
        jump_probe(0x552af9, {0x8b,0x0d,0,0,0,0}, reinterpret_cast<std::uintptr_t>(return_from_probe)),
    };
    // These probe instructions carry absolute operands rebased by SEC_IMAGE.
    std::memcpy(probes[1].expected.data() + 5, image + 0x552fb5, sizeof(std::uintptr_t));
    std::memcpy(probes[2].expected.data() + 1, image + header + 6, sizeof(std::uintptr_t));
    std::memcpy(probes[3].expected.data() + 1, image + solo + 6, sizeof(std::uintptr_t));
    std::memcpy(probes[5].expected.data() + 1, image + diagnostic + 6, sizeof(std::uintptr_t));
    std::memcpy(probes[12].expected.data() + 4, image + 0x189604, sizeof(std::uintptr_t));
    std::memcpy(probes[15].expected.data() + 2, image + 0x552afb, sizeof(std::uintptr_t));
    const auto original_save_walk = load<std::array<std::uintptr_t, 2>>(base + 0x735ac4, 0);
    write_mapped(image, 0x735ac4, std::array{base + 0x3d730, base + 0x3d840});
    rf::HookManager manager(image, image_size);
    manager.install("replay recorder probes", probes);
    const auto inventory = std::make_shared<const rf::mods::GameplayInventory>(
        rf::mods::GameplayInventory{std::string(fixture_simulation), "fixture settings", {}});
    const auto game_root = std::filesystem::temp_directory_path();
    const rf::replay_playback::PackageEnvironment environment{game_root / L"Rise.exe", false, false, inventory};
    const rf::mods::ActiveXmlLoader loader{game_root, "en", false};
    constexpr std::string_view registration = "resolver-v2\nregistration\n";
    const auto solo_simulation = rf::mods::effective_gameplay_fingerprint(
        *inventory, registration, rf::mods::active_packages_fingerprint({}, nullptr, &loader));
    const auto current_registry = 0xad6760;
    const auto saved_registry = load<std::array<std::uintptr_t, 2>>(base + current_registry, 0);
    std::array<std::uintptr_t, 3> empty_registry{};
    empty_registry[0] = empty_registry[1] = reinterpret_cast<std::uintptr_t>(empty_registry.data());
    write_mapped(image, current_registry, std::array{empty_registry[0], std::uintptr_t{}});
    manager.install_additional("replay recorder", recording::plans(base, session, registrations, environment));
    require(manager.recheck() == 0, "Replay recording capture guard failed");
    std::array<std::uint8_t, 0x830> game{};
    std::array<std::uint8_t, 0x218> packet{};
    const auto native_record = image + record_rva;
    const auto original_path = std::filesystem::temp_directory_path() /
        (L"RONModBase-recording-fixture-" + std::to_wstring(GetCurrentProcessId()) + L".rcx");
    write_mapped(image, current_game, reinterpret_cast<std::uintptr_t>(game.data()));
    approved_recording_game = reinterpret_cast<std::uintptr_t>(game.data());
    approved_recording_simulation.assign(64, 'e');
    recording::bind_network_simulation(read_recording_simulation);
    std::vector<std::uint8_t> raw;
    const auto start = [&](bool workshop = false, bool world_header = false,
                           std::uint8_t style = 0, std::uint8_t slot = 0, bool from_save = false) {
        raw = replay_selection_prefix(workshop, false);
        constexpr auto settings = 6 + std::wstring_view(L"(Version: 00.2024.06.2000)").size() * sizeof(wchar_t) + 24;
        raw[settings + 1] = style;
        raw[settings + 2] = slot;
        std::size_t save_name_bytes{};
        if (world_header) {
            const auto semaphore = raw.size() + 404;
            raw.resize(semaphore + 8 + 32 + 4 + 4);
            store(raw.data(), semaphore, std::uint32_t{256});
            store(raw.data(), semaphore + 4, std::uint32_t{32});
            save_name_bytes = 4;
            if (from_save) {
                constexpr wchar_t name[] = L"x.sav";
                const auto offset = raw.size();
                store(raw.data(), offset - 4, std::uint32_t{std::size(name) - 1});
                raw.resize(offset + sizeof(name) - sizeof(wchar_t));
                std::memcpy(raw.data() + offset, name, sizeof(name) - sizeof(wchar_t));
                save_name_bytes += sizeof(name) - sizeof(wchar_t);
            }
        }
        fixture_written_header = std::span{raw}.first(raw.size() - save_name_bytes);
        const auto actual_name = record_rva + 0x18;
        write_mapped(image, actual_name, original_path.c_str());
        write_mapped(image, actual_name + 8, static_cast<std::uint16_t>(original_path.native().size()));
        write_mapped(image, actual_name + 10, std::uint8_t{1});
        DWORD protection{};
        require(VirtualProtect(image + actual_name, 12, PAGE_READWRITE, &protection) != FALSE,
                "Could not allow the recording String fixture to assign its name");
        using NativeHeader = void (__thiscall *)(void*);
        reinterpret_cast<NativeHeader>(base + header)(native_record);
        fixture_written_header = {};
        DWORD unused{};
        require(VirtualProtect(image + actual_name, 12, protection, &unused) != FALSE,
                "Could not restore the String fixture page protection");
    };
    const auto write_packet = [&](unsigned site, std::span<const std::uint8_t> data) {
        store(packet.data(), 0x10, static_cast<std::uint16_t>(data.size()));
        std::ranges::copy(data, packet.begin() + 0x12);
        invoke_record_package(base + site, native_record, packet.data());
        const auto frame = std::span{game}.subspan(0x550, 4);
        raw.insert(raw.end(), frame.begin(), frame.end());
        raw.insert(raw.end(), packet.begin() + 4, packet.begin() + 12);
        raw.insert(raw.end(), packet.begin(), packet.begin() + 4);
        raw.insert(raw.end(), packet.begin() + 0x10, packet.begin() + 0x12 + data.size());
    };
    const auto take = [&](bool wrong_footer = false) {
        const auto size = static_cast<std::uint32_t>(raw.size());
        require(invoke_record_compression(base + compression, native_record, raw.data(), size) ==
                    (short_native_compression ? size - 1 : size),
                "Replay capture changed the native compressor result");
        return recording::take_verified_capture(reinterpret_cast<std::uintptr_t>(native_record),
                                                size + (wrong_footer ? 1 : 0));
    };
    constexpr std::array<std::uint8_t, 6> command{rf::host_commands::opcode, 6, 0, version, kind, 42};
    constexpr std::array<std::uint8_t, 1> stock{1};
    const auto before_handlers = record_calls;

    write_mapped(image, streams, std::array<std::uintptr_t, 2>{0, 0});
    start();
    write_packet(solo, command);
    require(!take(), "Captured a replay whose native writer did not open");

    write_mapped(image, streams, std::array<std::uintptr_t, 2>{0, 0x1000});
    start();
    std::array<std::uint8_t, 3> scenario_bytes{0x44, 0x09, 0};
    const auto scenario_sha256 = rf::sha256(scenario_bytes);
    const std::array<std::uint8_t, 3> script_bytes{'b', 'h', 's'};
    recording::observe_gameplay_input(RF_MOD_SCENARIO_READ, scenario_bytes.data(), scenario_bytes.size());
    scenario_bytes.fill(0);
    write_mapped(image, current_game, std::uintptr_t{});
    recording::observe_gameplay_input(RF_MOD_BHS_READ, script_bytes.data(), script_bytes.size());
    write_mapped(image, current_game, reinterpret_cast<std::uintptr_t>(game.data()));
    write_packet(solo, stock);
    recording::observe_gameplay_input(RF_MOD_BHS_READ, script_bytes.data(), script_bytes.size());
    write_packet(solo, command);
    write_packet(solo, command);
    const auto offline = take();
    require(offline && offline->format == rf::command_framing::PacketFormat{Encoding::plaintext, Padding::none, 0} &&
            offline->schemas.size() == 1 && offline->schemas.front().kind == kind &&
            offline->session().simulation_sha256 == solo_simulation && offline->original_path == original_path &&
            offline->private_path.extension() == L".ronraw" && offline->private_path.parent_path() != original_path.parent_path() &&
            offline->observed_inputs.size() == 2 &&
            offline->observed_inputs[0].source == RF_MOD_SCENARIO_READ &&
            offline->observed_inputs[0].size == scenario_bytes.size() && offline->observed_inputs[0].after_packets == 0 &&
            offline->observed_inputs[0].sha256 == scenario_sha256 &&
            offline->observed_inputs[1].source == RF_MOD_BHS_READ && offline->observed_inputs[1].after_packets == 1 &&
            offline->observed_inputs[1].sha256 == rf::sha256(script_bytes) && !take(),
            "Solo capture did not report only the version actually written");

    start();
    write_packet(solo, command);
    start();
    write_packet(solo, stock);
    const auto ordinary = take();
    require(ordinary && ordinary->schemas.empty() && ordinary->observed_inputs.empty(),
            "A new native writer inherited an earlier session's schemas or input reads");

    game[0x820] = 4;
    store(game.data(), 0x10, seed);
    constexpr std::array<std::uint8_t, 4> native_drop{0x50, 0, 1, 0};
    std::array<std::uint8_t, 7> encoded{};
    std::ranges::copy(command, encoded.begin());
    for (std::size_t i = 0; i + 1 < encoded.size(); i += 2) {
        encoded[i] ^= 0x34;
        encoded[i + 1] ^= 0x12;
    }
    start();
    write_packet(drop, native_drop);
    write_packet(incoming, encoded);
    const auto network = take();
    require(network && network->format == rf::command_framing::PacketFormat{Encoding::network_recording,
                                                                          Padding::vanilla, seed} &&
            network->schemas.size() == 1 && network->schemas.front().version == version &&
            network->session().simulation_sha256 == approved_recording_simulation,
            "The network capture did not use the approved simulation and packet profile");

    start();
    write_packet(incoming, encoded);
    write_packet(diagnostic, stock);
    require(!take(), "An invalid diagnostic package was admitted for archive construction");
    start();
    write_packet(incoming, encoded);
    store(game.data(), 0x10, seed + 1);
    write_packet(incoming, encoded);
    require(!take(), "A changed seed was attributed to the old replay profile");

    game[0x820] = 0;
    start();
    write_packet(solo, command);
    raw.back() ^= 1;
    require(!take(), "Changed raw bytes were accepted by the compressor handoff");
    start();
    write_packet(solo, command);
    short_native_compression = true;
    require(!take(), "A short native compressor write was accepted");
    short_native_compression = false;
    start();
    write_packet(solo, command);
    require(!take(true), "A different gzip uncompressed size admitted this capture");

    const auto last_spool = std::filesystem::path(fixture_recording_name).parent_path();
    invoke_record_package(base + finalize, native_record, native_record);
    require(native_finalizations == 1 && !std::filesystem::exists(last_spool),
            "Native finalization did not retire an empty private spool");
    refuse_recording_name = true;
    start();
    invoke_record_package(base + finalize, native_record, native_record);
    refuse_recording_name = false;
    require(record_calls == before_handlers && native_header_writes == 10 && native_package_writes == 15 &&
            fixture_walk_tags == 2 * native_header_writes && fixture_walk_data == native_header_writes &&
            native_finalizations == 1 && recorded_native_package == reinterpret_cast<std::uintptr_t>(packet.data()) &&
            recorded_native_instance == reinterpret_cast<std::uintptr_t>(native_record),
            "Capture changed the native writer ABI or used the public path after assignment failure");

    game[0x820] = 4;
    store(game.data(), 0x10, seed);
    approved_recording_game = 0;
    start();
    write_packet(incoming, encoded);
    require(!take(), "A network recording used the Solo fingerprint for a nonapproved game");
    start();
    write_packet(drop, native_drop);
    const auto stock_network = take();
    require(stock_network && stock_network->schemas.empty() && stock_network->simulation_sha256.empty(),
            "A stock-only network recording required or fabricated a simulation fingerprint");
    approved_recording_game = reinterpret_cast<std::uintptr_t>(game.data());
    start();
    write_packet(incoming, encoded);
    approved_recording_simulation.assign(64, 'd');
    write_packet(incoming, encoded);
    require(!take(), "A changing multiplayer fingerprint was accepted in one capture");
    recording::bind_network_simulation(nullptr);
    game[0x820] = 0;
    start();
    recording::observe_gameplay_input(RF_MOD_BHS_READ, nullptr, 0);
    write_packet(solo, command);
    require(!take(), "A partial script read was accepted as an extended replay capture");
    start();
    recording::observe_gameplay_input(RF_MOD_SCENARIO_READ, nullptr, 0);
    write_packet(solo, stock);
    const auto stock_only = take();
    require(stock_only && stock_only->schemas.empty(), "A partial read blocked the ordinary replay format");

    {
        const auto directory = original_path.parent_path() / (original_path.stem().wstring() + L"-selected-package");
        const auto rules = directory / L"fixture.scx";
        struct RemovePackage {
            std::filesystem::path file;
            ~RemovePackage() {
                std::error_code error;
                std::filesystem::remove(file, error);
                std::filesystem::remove(file.parent_path(), error);
            }
        };
        require(std::filesystem::create_directory(directory), "Could not create the recording package fixture");
        const RemovePackage cleanup{rules};
        const auto root = directory.wstring();
        std::ofstream(rules, std::ios::binary) << "scenario initial bytes";
        struct NativeLink {
            NativeLink* next;
            NativeLink* prev;
            const void* package;
        };
        std::array<std::uint8_t, 0x154> registered{};
        store(registered.data(), 0x08, std::uint64_t{10987654321});
        store(registered.data(), 0x124, root.c_str());
        store(registered.data(), 0x12c, static_cast<std::uint32_t>(root.size()));
        store(registered.data(), 0x150, std::uint8_t{1});
        NativeLink head{}, entry{};
        head = {&entry, &entry, nullptr};
        entry = {&head, &head, registered.data()};
        constexpr unsigned registry_rva = 0xad6760;
        const auto original_registry = load<std::array<std::uintptr_t, 2>>(base + registry_rva, 0);
        write_mapped(image, registry_rva, &head);
        write_mapped(image, registry_rva + 4, std::uint32_t{1});
        start(true);
        write_packet(solo, command);
        const auto stable = take();
        const std::array active{rf::mods::ActivePackage{directory, 10987654321}};
        const auto active_simulation = rf::mods::effective_gameplay_fingerprint(
            *inventory, registration, rf::mods::active_packages_fingerprint(active, nullptr, &loader));
        require(stable && stable->selected_packages_sha256.size() == 64 &&
                stable->simulation_sha256 == active_simulation && active_simulation != solo_simulation,
                "The recorder did not capture the selected Workshop package and live gameplay inventory");
        start(true);
        std::ofstream(rules, std::ios::binary) << "scenario changed during recording";
        write_packet(solo, command);
        require(!take(), "The recorder bound the archive to package bytes changed since opening");
        start();
        write_packet(solo, command);
        std::ofstream(rules, std::ios::binary) << "overlay changed after the first packet";
        require(!take(), "A changed gameplay overlay outside the saved dropdown selection was accepted");
        write_mapped(image, registry_rva, original_registry);
    }

    start();
    raw[1] = 0;
    write_packet(solo, command);
    require(!take(), "A verified packet suffix admitted an extended recording with an invalid native header");
    start();
    recording::observe_gameplay_input(RF_MOD_BHS_READ, script_bytes.data(), script_bytes.size());
    write_packet(solo, command);
    const auto output = reinterpret_cast<std::uintptr_t>(native_record);
    const auto raw_size = static_cast<std::uint32_t>(raw.size());
    require(invoke_record_compression(base + compression, native_record, raw.data(), raw_size) == raw_size,
            "The promotion fixture could not capture native compression input");
    const auto private_path = std::filesystem::path(fixture_recording_name);
    auto archive_path = original_path;
    archive_path.replace_extension(L".ronreplay");
    // The native compression probe does not write an actual gzip stream.
    // These bytes supply its shape and trailer for the publication callback.
    std::array<std::uint8_t, 20> gzip{0x1f, 0x8b, 8};
    const rf::mods::ArtifactGzipTrailer trailer{0x12345678, raw_size};
    store(gzip.data(), 12, trailer.crc32);
    store(gzip.data(), 16, trailer.uncompressed_bytes);
    {
        std::ofstream file(private_path, std::ios::binary);
        file.write(reinterpret_cast<const char*>(gzip.data()), gzip.size());
        require(static_cast<bool>(file), "Could not write promotion fixture");
    }
    const auto revision = rf::mods::artifact_revision(private_path);
    require(revision.has_value(), "The closed recording did not have a revision");
    const auto digest = rf::stable_file_sha256(private_path);
    const rf::mods::WantsReplayArtifact wants = recording::wants_promotion;
    const rf::mods::ReplayArtifactFinished finish = recording::finish_promotion;
    auto closed_revision = *revision;
    --closed_revision.created; // A native rename may inherit the deleted destination's creation time.
    rf::mods::ReplayArtifactCompletion completion{output + 1, private_path.c_str(), &closed_revision, &trailer, digest.c_str()};
    finish(&completion);
    require(wants(output) && !wants(completion.output) && !std::filesystem::exists(archive_path),
            "An unrelated native output consumed the verified recording");
    completion.output = output;
    finish(&completion);
    {
        using namespace rf::replay_archive;
        const ObservedInput observed{RF_MOD_BHS_READ, static_cast<std::uint32_t>(script_bytes.size()), 0, rf::sha256(script_bytes)};
        const auto check_inputs = [](void* context, std::span<const ObservedInput> entries) {
            return entries.size() == 1 && entries.front() == *static_cast<const ObservedInput*>(context);
        };
        auto expected_input = observed;
        const auto local_session = Session{fixture_executable, solo_simulation};
        require(admit(archive_path, local_session, registrations) == std::unexpected(Rejection::unchecked_gameplay_inputs),
                "The archive published by the recorder dropped its observed input requirements");
        const auto published = admit(archive_path, local_session, registrations, {}, {&expected_input, check_inputs});
        require(published && published->required_schemas().size() == 1 &&
                published->required_schemas().front().kind == kind &&
                published->selected_packages_sha256() ==
                    rf::multiplayer_fingerprint::replay_packages_fingerprint({}, {{}, "en", false}) && !wants(output) &&
                !std::filesystem::exists(private_path),
                "The artifact handoff did not publish the exact verified capture and retire its spool file");
    }
    std::filesystem::remove(archive_path);
    invoke_record_package(base + finalize, native_record, native_record);
    require(!std::filesystem::exists(private_path.parent_path()), "The promoted recording left its private directory");

    {
        using namespace rf::object_capacity;
        constexpr unsigned object_slot = 0x80618c, ends_slot = 0x806190, starts_slot = 0x806198;
        constexpr unsigned starts_rva = 0x8ab2fc, ends_rva = 0x8ab2f0;
        constexpr Layout initial{15000, 3000}, changed{14000, 4000};
        constexpr char group[] = "replay object layout fixture";
        const auto allocator_plans = [](Layout from, Layout to) {
            auto plans = operand_plan(from, to);
            std::erase_if(plans, [](const auto& plan) {
                return plan.rva != 0x25d1a3 && plan.rva != 0x25d1a8 && plan.rva != 0x25e12d;
            });
            return plans;
        };
        manager.install_additional(group, allocator_plans({}, initial));
        FreshInitialization owner;
        require(owner.attach(base, manager, group, initial), "Attach the replay fixture to a managed image");
        std::array<std::uint8_t, 0x1f8> objects{};
        const auto old_object = load<std::uintptr_t>(base + object_slot, 0);
        const auto old_starts = load<std::uintptr_t>(base + starts_slot, 0);
        const auto old_ends = load<std::uintptr_t>(base + ends_slot, 0);
        const auto old_ranges = load<std::array<int, 6>>(base + ends_rva, 0);
        store(objects.data(), 0x1f4, 1);
        write_mapped(image, object_slot, objects.data());
        write_mapped(image, starts_slot, base + starts_rva);
        write_mapped(image, ends_slot, base + ends_rva);
        const auto publish_layout = [&](Layout layout) {
            write_mapped(image, starts_rva, std::array{0, layout.units, layout.total()});
            write_mapped(image, ends_rva, std::array{layout.units, layout.total(), layout.total()});
            store(game.data(), 0x6c0, layout.total());
        };
        start(false, true);
        publish_layout(initial);
        write_packet(solo, stock);
        const auto expanded = take();
        require(expanded && expanded->schemas.empty() && expanded->session().object_layout == initial,
                "A stock command still records the actual expanded object layout after the replay header");

        start(false, true);
        write_packet(solo, stock);
        require(manager.rewrite_byte_group(group, "object_capacity_operands", allocator_plans(initial, changed)),
                "Prepare a second valid partition with the same total");
        publish_layout(changed);
        write_packet(solo, stock);
        require(!take(), "Changing the unit boundary must invalidate the entire recording");
        const auto blocked_spool = std::filesystem::path(fixture_recording_name).parent_path();
        invoke_record_package(base + finalize, native_record, native_record);
        require(!std::filesystem::exists(blocked_spool), "An unverified expanded replay left its test spool directory");
        start(false, true);
        {
            LoadTransition incomplete;
            require(incomplete.begin(owner, game.data(), {SaveLayoutStatus::ready, {}, 3000}),
                "Reserve the replay fixture load");
            require(incomplete.start_reconstruction(), "Start reconstruction before recording can inspect the world");
            write_packet(solo, stock);
        }
        require(!owner.live_layout(game.data()) && read_live_layout(base, game.data()) == changed && !take(),
            "Raw limits from an uncommitted load cannot be promoted into a replay");
        invoke_record_package(base + finalize, native_record, native_record);
        write_mapped(image, object_slot, old_object);
        write_mapped(image, starts_slot, old_starts);
        write_mapped(image, ends_slot, old_ends);
        write_mapped(image, ends_rva, old_ranges);
        require(manager.remove(group), "Restore the replay fixture's allocator instructions");
    }
    {
        namespace profiles = rf::map_size_profiles;
        const auto size_plans = profiles::Dispatch::plans(base);
        manager.validate(size_plans);
        const std::array size_probes{
            rf::HookRequest{"recorded map size return", 0x18ce0b, {0x85,0xf6,0x75,0x2e}, rf::HookKind::bytes,
                            nullptr, nullptr, {}, {}, {0x8b,0xc3,0xc3,0x90}},
            rf::HookRequest{"recorded world init return", 0x18d001, {0x85,0xc0}, rf::HookKind::bytes,
                            nullptr, nullptr, {}, {}, {0xc3,0x90}},
            jump_probe(0x2b76f0, {0x55,0x8b,0xec,0x6a,0xff}, reinterpret_cast<std::uintptr_t>(accept_recorded_world)),
        };
        manager.install_additional("replay map size probes", size_probes);
        manager.install_additional("replay map size profile", std::span(size_plans).first<2>());
        constexpr unsigned world_slot = 0x806188, sizes_count = 0xa7fc9c, sizes_data = 0xa7fca8;
        constexpr unsigned coord_start = 0x8ab3ac, coord_mid = 0x8ae5fc;
        const auto old_world = load<std::uintptr_t>(base + world_slot, 0);
        const auto old_size_count = load<unsigned>(base + sizes_count, 0);
        const auto old_size_data = load<std::uintptr_t>(base + sizes_data, 0);
        const auto old_coord_start = load<std::uintptr_t>(base + coord_start, 0);
        const auto old_coord_mid = load<std::uintptr_t>(base + coord_mid, 0);
        std::array<std::uint8_t, 0x138> world{};
        std::array<std::uint8_t, 7 * 0x58> sizes{};
        int tile_storage{};
        write_mapped(image, world_slot, world.data());
        write_mapped(image, sizes_count, 7u);
        write_mapped(image, sizes_data, sizes.data());
        write_mapped(image, coord_start, base + coord_start);
        write_mapped(image, coord_mid, base + coord_start + 49152 * sizeof(std::int32_t));
        game[0x25] = 16;
        game[0x26] = 6;
        game[0x820] = 0;
        game[0x821] = 0;
        store(world.data(), 0x134, &tile_storage);
        profiles::Dispatch owner;
        constexpr std::array configured{profiles::Profile{16, 6, 495, 495}};
        constexpr profiles::RecordedStart expected{16, 6, 495};
        require(owner.attach(base, configured), "Attach the real map size profile for the recording fixture");
        const auto generate = [&] {
            profiles::FreshStartScope scope{game.data()};
            const auto side = choose_recorded_map_size(image + 0x18cdb4, game.data());
            require(side == expected.side &&
                    initialize_recorded_world(image + 0x18cffc, world.data(), side, side) == 0,
                    "Generate the mapped fixture with the validated profile");
            scope.finish(base, true);
        };
        start(false, true, 16, 6);
        generate();
        write_packet(solo, stock);
        write_packet(solo, stock);
        const auto generated = take();
        require(generated && generated->schemas.empty() && generated->session().map_start == expected,
                "A size-only archive must capture the generated side after the replay header");

        start(false, true, 16, 5);
        generate();
        write_packet(solo, stock);
        require(!take(), "A different slot in the native header must block archive publication");
        start(false, true, 16, 6, true);
        generate();
        write_packet(solo, stock);
        require(!take(), "A profile for fresh generation must not be attached to a replay with an embedded save");

        start(false, true, 16, 6);
        generate();
        write_packet(solo, stock);
        generate();
        write_packet(solo, stock);
        require(!take(), "A reconstructed world must be rejected even when its address, size and slot are reused");

        start(false, true, 16, 6);
        generate();
        write_packet(solo, stock);
        store(world.data(), 4, 494);
        write_packet(solo, stock);
        require(!take(), "A map size measured at the first packet must still match later packets");
        invoke_record_package(base + finalize, native_record, native_record);
        write_mapped(image, world_slot, old_world);
        write_mapped(image, sizes_count, old_size_count);
        write_mapped(image, sizes_data, old_size_data);
        write_mapped(image, coord_start, old_coord_start);
        write_mapped(image, coord_mid, old_coord_mid);
        require(manager.remove("replay map size profile") && manager.remove("replay map size probes"),
                "Restore the recording fixture's map size adapter and native probes");
    }
    write_mapped(image, streams, std::array<std::uintptr_t, 2>{});
    write_mapped(image, current_game, std::uintptr_t{});
    require(manager.remove("replay recorder") && manager.remove("replay recorder probes"),
            "Replay recording capture rollback failed");
    write_mapped(image, 0x735ac4, original_save_walk);
    write_mapped(image, current_registry, saved_registry);
}

__declspec(naked) int invoke_two_args(std::uintptr_t, void*, const void*, int) {
    __asm {
        mov eax, [esp + 4]
        mov ecx, [esp + 8]
        push dword ptr [esp + 16]
        push dword ptr [esp + 16]
        jmp eax
    }
}

__declspec(naked) void* invoke_chooser(std::uintptr_t, void*, void*, const void*, const void*, const void*, int, int) {
    __asm {
        mov eax, [esp + 4]
        mov ecx, [esp + 8]
        push dword ptr [esp + 32]
        push dword ptr [esp + 32]
        push dword ptr [esp + 32]
        push dword ptr [esp + 32]
        push dword ptr [esp + 32]
        push dword ptr [esp + 32]
        jmp eax
    }
}

struct FixtureString {
    const wchar_t* text;
    std::uint16_t constant_length;
    std::uint16_t offset;
    std::uint16_t length;
    std::uint8_t flags;
    std::uint8_t module;
    std::uint32_t hash;
    std::uint32_t insensitive_hash;

    explicit FixtureString(std::wstring_view value)
        : text(value.data()), constant_length(static_cast<std::uint16_t>(value.size())), offset(0),
          length(constant_length), flags(1), module(0), hash(0), insensitive_hash(0) {}
    std::wstring_view view() const { return {text + offset, length}; }
};

bool __fastcall native_compare_extension(const FixtureString* extension, void*, const FixtureString* filter) {
    return extension->view() == filter->view();
}

bool match_list_extension(const FixtureString& extension, const FixtureString& filter) {
    return static_cast<std::uint8_t>(invoke_record_package(base + 0x43c7df,
        const_cast<FixtureString*>(&extension), const_cast<FixtureString*>(&filter))) != 0;
}
int __fastcall native_check_ext_probe(FixtureString*, void*, const FixtureString*, int) {
    return 17;
}
int __fastcall native_label_probe(FixtureString* name, void*, int length, int) {
    name->length = static_cast<std::uint16_t>(length);
    return 0;
}
FixtureString* __fastcall native_remove_ext_probe(FixtureString* name, void*) {
    name->length = static_cast<std::uint16_t>(name->view().rfind(L'.'));
    return name;
}

FixtureString* __fastcall chooser_probe(void*, void*, FixtureString* result, const FixtureString*,
                                       const FixtureString*, const FixtureString* extensions, int first, int second) {
    require(extensions->view() == L"rcx" && first == 1 && second == 1, "The replay chooser changed its native entry arguments");
    const FixtureString archive_extension(L"RONREPLAY");
    const FixtureString other_extension(L"txt");
    require(match_list_extension(archive_extension, *extensions) && match_list_extension(*extensions, *extensions) &&
            !match_list_extension(other_extension, *extensions),
            "The replay list must admit archive and stock extensions with the stock filter intact");

    FixtureString archive_name(L"Same.RONREPLAY");
    FixtureString stock_name(L"Same.rcx");
    invoke_two_args(base + 0x43c8af, &archive_name, reinterpret_cast<void*>(4), -1);
    invoke_two_args(base + 0x43c8af, &stock_name, reinterpret_cast<void*>(4), -1);
    require(archive_name.view() == L"Same.RONREPLAY" && stock_name.view() == L"Same",
            "The chooser did not distinguish an archive from a stock replay with the same stem");
    require(invoke_two_args(base + 0x43e4ba, &archive_name, extensions, 1) == 1 &&
            invoke_two_args(base + 0x43e4ba, &stock_name, extensions, 1) == 17,
            "The native three-letter extension check received an archive");
    using Remove = void* (__thiscall *)(void*);
    reinterpret_cast<Remove>(base + 0x43e363)(&archive_name);
    require(archive_name.view() == L"Same.RONREPLAY", "The archive label was shortened before lookup");
    *result = archive_name;
    require(invoke_two_args(base + 0x43e4ba, result, extensions, 1) == 1 &&
            result->view() == L"Same.RONREPLAY", "The selected archive path was rewritten at acceptance");
    return result;
}

void verify_replay_chooser(std::uint8_t* image, std::size_t image_size) {
    const auto finish = reinterpret_cast<std::uintptr_t>(return_from_probe);
    auto probes = std::array{
        jump_probe(0x5de00, {0x55, 0x8b, 0xec, 0x6a, 0xff}, reinterpret_cast<std::uintptr_t>(chooser_probe)),
        jump_probe(0x61f140, {0x55, 0x8b, 0xec, 0x8b, 0x55, 0x08}, reinterpret_cast<std::uintptr_t>(native_compare_extension)),
        jump_probe(0x616120, {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf8}, reinterpret_cast<std::uintptr_t>(native_label_probe)),
        jump_probe(0x61bce0, {0x55, 0x8b, 0xec, 0x6a, 0xff}, reinterpret_cast<std::uintptr_t>(native_check_ext_probe)),
        jump_probe(0x61ce50, {0x56, 0x51, 0x6a, 0x01, 0x6a, 0x2e}, reinterpret_cast<std::uintptr_t>(native_remove_ext_probe)),
        jump_probe(0x55296a, {0xc7, 0x45, 0xfc, 0, 0, 0, 0}, finish),
        jump_probe(0x43c7e4, {0x8a, 0xd8, 0xc6, 0x45, 0xfc, 0x03}, finish),
        jump_probe(0x43c8b4, {0x8b, 0x5d, 0xc0, 0x8b, 0x4d, 0xb8}, finish),
        jump_probe(0x43e368, {0x6a, 0x20, 0x8d, 0x4d, 0xe0}, finish),
        jump_probe(0x43e4bf, {0x8b, 0xcf, 0xe8, 0xfa, 0x6d, 0x21, 0}, finish),
    };
    rf::HookManager manager(image, image_size);
    manager.install("replay chooser probes", probes);
    manager.install_additional("replay chooser", rf::replay_selection::plans(base));
    require(manager.recheck() == 0, "Replay chooser guard failed");
    FixtureString result(L"");
    const FixtureString stock(L"rcx");
    const FixtureString title(L"Play Recording");
    const FixtureString directory(L"Recorded Games");
    require(invoke_chooser(base + 0x552965, nullptr, &result, &title, &directory, &stock, 1, 1) == &result &&
            result.view() == L"Same.RONREPLAY", "The native replay chooser did not return the archive path");

    const FixtureString archive_extension(L"ronreplay");
    require(!match_list_extension(archive_extension, stock) && match_list_extension(stock, stock) &&
            invoke_two_args(base + 0x43e4ba, &result, &stock, 1) == 17,
            "The replay chooser scope affected an unrelated native file dialog");
    require(manager.remove("replay chooser") && manager.remove("replay chooser probes"), "Replay chooser rollback failed");
}

int __fastcall metadata_open_probe(void* file, void*, const void*, int flags) {
    require(flags == 1, "Replay metadata did not use the original read mode");
    const auto stream = invoke_replay_stream(file, requested_replay.c_str(), L"rb", "rb");
    return stream ? 0 : 1;
}

std::wstring fixture_network_preference;
rf::multiplayer_fingerprint::ReadReplayOffer bound_replay_provider;
std::string fixture_start_manifest;
int fixture_preference_reads;

void __cdecl replay_preference_probe(FixtureString* result, const FixtureString* key, int write) {
    require(key->view() == L"MP Playback File" && write == 0, "The lobby read used the wrong native playback preference ABI");
    *result = FixtureString(fixture_network_preference);
    ++fixture_preference_reads;
}

__declspec(naked) void read_replay_preference_probe() {
    __asm {
        push dword ptr [esp + 8]
        push edx
        push ecx
        call replay_preference_probe
        add esp, 12
        ret
    }
}

std::wstring setup_script_resolved_path;
std::wstring setup_script_assigned_path;
constexpr std::wstring_view loose_setup_script_path = LR"(scenario\scripts\Fixture Script.bhs)";
std::wstring_view setup_script_relative_path = loose_setup_script_path;
constexpr std::array<std::uint8_t, 4> startup_script_bytes{'b', 'h', 's', '\n'};
unsigned setup_script_compiles{};
bool setup_script_consumes_input{};
std::uintptr_t startup_script_cache_gate{};

__declspec(naked) int __cdecl check_startup_script_cache(std::uintptr_t, void*, const FixtureString*, int) {
    __asm {
        push ebp
        mov ebp, esp
        push ebx
        mov ebx, [ebp + 12]
        mov eax, [ebp + 20]
        push dword ptr [ebp + 16]
        push 0
        push ebp
        mov ecx, [ebp + 8]
        mov ebp, esp
        call ecx
        pop ebp
        add esp, 8
        pop ebx
        pop ebp
        ret
    }
}

int __fastcall native_setup_compile_probe(void* compiler, void*, const FixtureString* name, int reload) {
    require(reload == 1 && name->view() == setup_script_relative_path,
            "The compiler must receive the native category-relative path and its original reload type");
    ++setup_script_compiles;
    const FixtureString other_name(L"another script");
    require(compiler == reinterpret_cast<void*>(0x1234) &&
            check_startup_script_cache(startup_script_cache_gate, compiler, &other_name, 0) == 0 &&
            check_startup_script_cache(startup_script_cache_gate, reinterpret_cast<void*>(0x4321), name, 0) == 0 &&
            check_startup_script_cache(startup_script_cache_gate, compiler, name, 0) == 1 &&
            check_startup_script_cache(startup_script_cache_gate, compiler, name, 0) == 0,
            "The verified setup script must take the native reload branch once, within its exact compiler scope");
    if (setup_script_consumes_input) {
        rf::replay_playback::observe_gameplay_input(RF_MOD_BHS_READ, startup_script_bytes.data(),
                                                   startup_script_bytes.size());
    }
    return 0;
}

__declspec(naked) int __cdecl invoke_setup_script_gate(const void*, int) {
    __asm {
        push edi
        mov edi, [esp + 12]
        call dword ptr [esp + 8]
        pop edi
        ret
    }
}

__declspec(naked) int __cdecl invoke_setup_script_compiler(const void*, const FixtureString*) {
    __asm {
        mov eax, [esp + 4]
        mov edx, [esp + 8]
        push offset return_setup_compiler
        push 1
        push edx
        mov ecx, 1234h
        jmp eax
    return_setup_compiler:
        ret
    }
}

FixtureString* __fastcall assign_setup_path_probe(FixtureString* name, void*, const wchar_t* text) {
    setup_script_assigned_path = text;
    *name = FixtureString(setup_script_assigned_path);
    return name;
}

__declspec(naked) void native_setup_path_assignment_tail() {
    __asm {
        pop edi
        pop esi
        pop ebp
        jmp assign_setup_path_probe
    }
}

FixtureString* __fastcall resolve_replay_preference_probe(const FixtureString* name, void*, FixtureString* result,
                                                          int mode, const char*, int line) {
    require(mode == 0 && (line == 0xb7 || line == 100), "Replay used a different native content resolution mode");
    *result = line == 100 && name->view() == setup_script_relative_path ? FixtureString(setup_script_resolved_path) : *name;
    return result;
}

void verify_offline_replay_handoff(std::uint8_t* image, std::size_t image_size) {
    namespace archive = rf::replay_archive;
    struct Scratch {
        std::filesystem::path path = std::filesystem::temp_directory_path() /
            (L"ron-replay-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        Scratch() { require(std::filesystem::create_directory(path), "Could not create replay handoff fixture"); }
        ~Scratch() {
            std::error_code error;
            std::filesystem::remove(path / L"legacy.rcx", error);
            std::filesystem::remove(path / L"renamed.rcx", error);
            std::filesystem::remove(path / L"archive-source.rcx", error);
            std::filesystem::remove(path / L"missing-mod.ronreplay", error);
            std::filesystem::remove(path / L"bound-mods.ronreplay", error);
            std::filesystem::remove(path / L"current-workshop-dir" / L"fixture.scx", error);
            std::filesystem::remove(path / L"current-workshop-dir", error);
            const auto mod = path / L"mods" / L"Fixture Local Game Mod";
            std::filesystem::remove(mod / L"scenario" / L"scripts" / L"Fixture Script.bhs", error);
            std::filesystem::remove(mod / L"scenario" / L"scripts", error);
            std::filesystem::remove(mod / L"scenario", error);
            std::filesystem::remove(mod / L"rules.xml", error);
            std::filesystem::remove(path / L"mods" / L"Fixture Local Game Mod", error);
            std::filesystem::remove(path / L"mods", error);
            std::filesystem::remove(path / L"packet-fixture.rcx", error);
            std::filesystem::remove(path / L"packet-archive.ronreplay", error);
            const auto scripts = path / L"scenario" / L"scripts";
            std::filesystem::remove(scripts / L"No_Nukes" / L"no_nukes.bhs", error);
            std::filesystem::remove(scripts / L"Auto_Pause" / L"auto_pause.bhs", error);
            std::filesystem::remove(scripts / L"Auto_Pause" / L"other.bhs", error);
            std::filesystem::remove(scripts / L"No_Nukes", error);
            std::filesystem::remove(scripts / L"Auto_Pause", error);
            std::filesystem::remove(scripts, error);
            std::filesystem::remove(path / L"scenario", error);
            std::filesystem::remove(path, error);
        }
    } scratch;
    const auto stock = scratch.path / L"legacy.rcx";
    const auto archive_file = scratch.path / L"renamed.rcx";
    const auto archive_source = scratch.path / L"archive-source.rcx";
    const auto missing_package = scratch.path / L"missing-mod.ronreplay";
    std::ofstream(stock, std::ios::binary).write("sample replay", 13);
    const auto prefix = replay_selection_prefix(false);
    std::ofstream(archive_source, std::ios::binary).write(reinterpret_cast<const char*>(prefix.data()), prefix.size());
    constexpr std::array schema{archive::Schema{kind, version}};
    const auto validates = +[](std::span<const std::uint8_t> body) noexcept {
        return body.size() == 1 && body.front() == 42;
    };
    const std::array registrations{Registration{kind, version, record, validates}};
    const auto session = +[]() noexcept -> archive::Session { return {fixture_executable, fixture_simulation}; };
    const auto agreement = +[](std::string_view digest, std::span<const rf::host_commands::Schema> schemas) noexcept {
        return agree_network_playback && digest == expected_network_manifest && schemas.size() == 1 &&
            schemas.front().kind == kind && schemas.front().version == version;
    };
    {
        const rf::Handle out(CreateFileW(archive_file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        require(static_cast<bool>(out), "Could not create replay archive fixture");
        archive::write(archive_source, out.get(), session(), schema,
                       {rf::command_framing::Encoding::plaintext, rf::command_framing::Padding::none, 0});
    }

    read_replay_site = base + 0x186edb;
    open_replay_site = base + 0x62de76;
    close_replay_site = base + 0x552f13;
    check_network_site = base + 0x184725;
    select_network_site = base + 0x5432b2;
    read_network_site = base + 0x53eee1;
    network_mode_flag = image + 0xaa51c4;
    DWORD flag_protection{};
    require(VirtualProtect(network_mode_flag, 1, PAGE_READWRITE, &flag_protection) != FALSE,
            "Could not make native network replay flag writable in the fixture");
    write_mapped(image, 0x53eecc, base + 0xaa51c4);
    write_mapped(image, 0x5432b8, base + current_game);
    write_mapped(image, 0x552e16, base + 0xae12e4);
    std::array probes{
        jump_probe(0x186ee0, {0x85, 0xc0, 0x0f, 0x85, 0x88, 0, 0, 0}, reinterpret_cast<std::uintptr_t>(return_from_probe)),
        jump_probe(0x553710, {0x53, 0x56, 0x57, 0x8b, 0xf9}, reinterpret_cast<std::uintptr_t>(native_header_probe)),
        jump_probe(0x61eeb8, {0x8b, 0xf1, 0x3b, 0xf7, 0x0f, 0x84, 0xc8, 0x01, 0, 0},
                   reinterpret_cast<std::uintptr_t>(clear_rejected_replay_name_probe)),
        jump_probe(0x62dcd0, {0x55, 0x8b, 0xec, 0x6a, 0xff}, reinterpret_cast<std::uintptr_t>(metadata_open_probe)),
        jump_probe(0x553171, {0xb9, 0, 0, 0, 0}, reinterpret_cast<std::uintptr_t>(return_from_probe)),
        jump_probe(0x62b0d0, {0x55, 0x8b, 0xec, 0x6a, 0xff}, reinterpret_cast<std::uintptr_t>(read_replay_preference_probe)),
        jump_probe(0x61d690, {0x55, 0x8b, 0xec, 0x6a, 0xff}, reinterpret_cast<std::uintptr_t>(resolve_replay_preference_probe)),
        jump_probe(0x61cf40, {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf8}, reinterpret_cast<std::uintptr_t>(return_from_probe)),
        jump_probe(0x108b00, {0x55, 0x8b, 0xec, 0x83, 0xec, 0x60}, reinterpret_cast<std::uintptr_t>(gzip_probe)),
        jump_probe(0x109140, {0x55, 0x8b, 0xec, 0x83, 0xec, 0x08}, reinterpret_cast<std::uintptr_t>(gzip_read_probe)),
        jump_probe(0x62de80, {0x85, 0xc0, 0x75, 0x72, 0x8d, 0x70, 0x06}, reinterpret_cast<std::uintptr_t>(return_replay_stream)),
        jump_probe(0x552f18, {0xa1, 0, 0, 0, 0}, reinterpret_cast<std::uintptr_t>(finish_packet_eof)),
        jump_probe(0x5539c6, {0x68, 0, 0, 0, 0}, reinterpret_cast<std::uintptr_t>(return_from_probe)),
        jump_probe(0x62dc70, {0x56, 0x57, 0x8b, 0xf9, 0x8b, 0x47, 0x04}, reinterpret_cast<std::uintptr_t>(native_close_probe)),
        jump_probe(0x184731, {0xc7, 0x45, 0xe8, 0, 0, 0, 0}, reinterpret_cast<std::uintptr_t>(resume_game_start)),
        jump_probe(0x185c83, {0xc7, 0x45, 0xfc, 0xff, 0xff, 0xff, 0xff}, reinterpret_cast<std::uintptr_t>(finish_aborted_start)),
        jump_probe(0x194b80, {0x53, 0x8b, 0xdc, 0x83, 0xec, 0x08}, reinterpret_cast<std::uintptr_t>(observe_game_close)),
        jump_probe(0x5432bc, {0x80, 0x88, 0x20, 0x08, 0, 0, 0x10}, reinterpret_cast<std::uintptr_t>(observe_network_ui)),
        jump_probe(0x5432e5, {0xc7, 0x45, 0xfc, 0xff, 0xff, 0xff, 0xff}, reinterpret_cast<std::uintptr_t>(return_from_probe)),
        jump_probe(0x543220, {0x55, 0x8b, 0xec, 0x6a, 0xff}, reinterpret_cast<std::uintptr_t>(native_check_network)),
        jump_probe(0x53eee6, {0xc7, 0x45, 0xfc, 0xff, 0xff, 0xff, 0xff}, reinterpret_cast<std::uintptr_t>(return_from_probe)),
        jump_probe(0x53ee70, {0x55, 0x8b, 0xec, 0x6a, 0xff}, reinterpret_cast<std::uintptr_t>(native_select_network)),
        jump_probe(0x63a650, {0x55, 0x8b, 0xec, 0x8b, 0x41, 0x04}, reinterpret_cast<std::uintptr_t>(read_replay_field)),
        jump_probe(0x63a560, {0x55, 0x8b, 0xec, 0x8b, 0x41, 0x04}, reinterpret_cast<std::uintptr_t>(seek_replay_field)),
        jump_probe(0x63a5a0, {0x51, 0x8b, 0x41, 0x04, 0x85, 0xc0}, reinterpret_cast<std::uintptr_t>(tell_replay_field)),
    };
    for (auto& probe : probes)
        if (probe.rva == 0x552f18 || probe.rva == 0x5539c6 || probe.rva == 0x553171)
            std::memcpy(probe.expected.data() + 1, image + probe.rva + 1, sizeof(std::uintptr_t));
    rf::HookManager manager(image, image_size);
    manager.install("offline replay probes", probes);
    manager.install_additional("replay admission", rf::replay_playback::plans(
        base, session, registrations, agreement, {scratch.path / L"riseofnations.exe"}));
    require(manager.recheck() == 0, "Offline replay handoff guard failed");

    std::array<std::uint8_t, 0x50> record_game{};
    requested_replay = stock;
    require(invoke_replay_header(record_game.data()) == 1 && opened_replay == stock,
            "A legacy native replay did not use the unmodified reader");
    invoke_replay_close(record_game.data() + 0x40);
    require(!opened_stream && std::filesystem::exists(stock), "EOF changed the caller's recording");

    requested_replay = archive_file;
    const auto file = record_game.data() + 0x40;
    require(invoke_two_args(base + 0x55316c, file, nullptr, 1) == 0 && opened_replay != requested_replay &&
            opened_stream && std::fgetc(opened_stream) == 0x16, "The metadata reader did not restart from byte zero of the stage");
    close_replay_site = base + 0x5531ce;
    invoke_replay_close(file);
    require(!opened_stream && !std::filesystem::exists(opened_replay), "The metadata reader leaked its native stage");
    require(invoke_replay_header(record_game.data()) == 1 && opened_replay != requested_replay &&
            opened_stream && std::fgetc(opened_stream) == 0x16, "Offline reader did not restart from byte zero of the stage");
    close_replay_site = base + 0x5539c1;
    invoke_replay_close(record_game.data() + 0x40);
    require(!opened_stream && !std::filesystem::exists(opened_replay) && std::filesystem::exists(archive_file),
            "Closing a replay did not retire only its private copy");

    // A correctly hashed archive can still name a missing package. Only the
    // isolated probe may open the bytes before refusal.
    const auto selected_prefix = replay_selection_prefix();
    {
        const auto source = scratch.path / L"packet-fixture.rcx";
        std::ofstream(source, std::ios::binary).write(reinterpret_cast<const char*>(selected_prefix.data()), selected_prefix.size());
        const rf::Handle out(CreateFileW(missing_package.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                         FILE_ATTRIBUTE_NORMAL, nullptr));
        require(static_cast<bool>(out), "Could not create missing-package archive fixture");
        archive::write(source, out.get(), session(), schema,
                       {rf::command_framing::Encoding::plaintext, rf::command_framing::Padding::none, 0});
    }
    const auto before_missing = stream_opens;
    constexpr unsigned registry_rva = 0xad6760;
    constexpr unsigned install_compare_rva = 0x6c566c;
    const auto old_registry = load<std::array<std::uintptr_t, 2>>(base + registry_rva, 0);
    const auto old_compare = load<std::uintptr_t>(base + install_compare_rva, 0);
    struct Link {
        const Link* next;
        const Link* prev;
        const void* package;
    };
    struct InstallName {
        const wchar_t* name;
        const void* narrow{};
        std::uint32_t length;
        std::uint32_t capacity{};
    };
    std::array<Link, 3> registrations_list{};
    const auto empty_registry = [&] {
        registrations_list[0] = {&registrations_list[0], &registrations_list[0], nullptr};
        write_mapped(image, registry_rva + 4, std::uint32_t{0});
    };
    write_mapped(image, registry_rva, registrations_list.data());
    write_mapped(image, install_compare_rva, &_wcsnicoll);
    empty_registry();
    requested_replay = missing_package;
    require(invoke_replay_header(record_game.data()) == 0 && !opened_stream && stream_opens == before_missing + 1 &&
            !std::filesystem::exists(opened_replay), "A replay with a missing package reached the real native header reader");
    require(invoke_two_args(base + 0x55316c, file, nullptr, 1) != 0 && !opened_stream &&
            stream_opens == before_missing + 2 && !std::filesystem::exists(opened_replay),
            "A replay with a missing package reached the native metadata reader");

    std::array<std::uint8_t, 0x154> workshop_package{}, local_package{};
    const auto workshop_directory = (scratch.path / L"current-workshop-dir").native();
    const auto make_name = [](std::wstring_view value) {
        return InstallName{value.data(), nullptr, static_cast<std::uint32_t>(value.size()), 0};
    };
    const auto info = make_name(L"info.xml");
    store(workshop_package.data(), 0x08, std::uint64_t{10987654321});
    store(workshop_package.data(), 0x124, make_name(workshop_directory));
    store(workshop_package.data(), 0x150, std::uint8_t{1});
    store(local_package.data(), 0x10, &info);
    store(local_package.data(), 0x18, std::uint32_t{1});
    store(local_package.data(), 0x1c, std::uint32_t{1});
    store(local_package.data(), 0x124, make_name(L"Fixture Local Game Mod"));
    store(local_package.data(), 0x140, std::uint32_t{7});
    store(local_package.data(), 0x150, std::uint8_t{1});
    registrations_list[1] = {&registrations_list[2], &registrations_list[0], workshop_package.data()};
    registrations_list[2] = {&registrations_list[0], &registrations_list[1], local_package.data()};
    const auto installed_registry = [&] {
        registrations_list[0] = {&registrations_list[1], &registrations_list[2], nullptr};
        write_mapped(image, registry_rva + 4, std::uint32_t{2});
    };
    installed_registry();
    require(invoke_replay_header(record_game.data()) == 1 && opened_stream &&
            std::fgetc(opened_stream) == 0x16 && local_package[0x151] == 0,
            "The same replay did not pass after its packages became available");
    invoke_replay_close(file);

    const auto local_root = scratch.path / L"mods" / L"Fixture Local Game Mod";
    const auto scenario_root = std::filesystem::path(workshop_directory);
    std::filesystem::create_directories(local_root);
    std::filesystem::create_directories(scenario_root);
    const auto local_rules = local_root / L"rules.xml";
    std::ofstream(local_rules, std::ios::binary) << "original game rules";
    std::ofstream(scenario_root / L"fixture.scx", std::ios::binary) << "original scenario";
    const rf::multiplayer_fingerprint::ReplayPackages selected{
        rf::mods::ActivePackage{local_root, 0}, rf::mods::ActivePackage{scenario_root, 10987654321}};
    const auto selected_digest = rf::multiplayer_fingerprint::replay_packages_fingerprint(
        selected, {scratch.path, "en", false});
    const auto bound_archive = scratch.path / L"bound-mods.ronreplay";
    {
        const rf::Handle out(CreateFileW(bound_archive.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                         FILE_ATTRIBUTE_NORMAL, nullptr));
        require(static_cast<bool>(out), "Could not create package-bound archive fixture");
        archive::write(scratch.path / L"packet-fixture.rcx", out.get(),
                       {fixture_executable, fixture_simulation, selected_digest}, schema,
                       {rf::command_framing::Encoding::plaintext, rf::command_framing::Padding::none, 0});
    }
    requested_replay = bound_archive;
    require(invoke_replay_header(record_game.data()) == 1 && opened_stream,
            "The original package bytes did not pass replay admission");
    invoke_replay_close(file);
    std::ofstream(local_rules, std::ios::binary) << "changed rules under the same registered name";
    require(invoke_replay_header(record_game.data()) == 0 && !opened_stream,
            "The replay opener accepted changed game-package bytes");
    std::ofstream(local_rules, std::ios::binary) << "original game rules";
    std::ofstream(scenario_root / L"fixture.scx", std::ios::binary) << "changed scenario package";
    require(invoke_two_args(base + 0x55316c, file, nullptr, 1) != 0 && !opened_stream,
            "The metadata opener accepted changed scenario-package bytes");
    std::ofstream(scenario_root / L"fixture.scx", std::ios::binary) << "original scenario";
    const auto preview_source = scratch.path / L"preview-source.rcx";
    {
        std::ofstream native(preview_source, std::ios::binary);
        native.write(reinterpret_cast<const char*>(selected_prefix.data()), selected_prefix.size());
        native << "bytes past GameInfo";
    }
    const auto preview_archive = scratch.path / L"preview-v4.ronreplay";
    {
        const rf::Handle out(CreateFileW(preview_archive.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                         FILE_ATTRIBUTE_NORMAL, nullptr));
        require(static_cast<bool>(out), "Could not create the format-4 metadata fixture");
        const std::array inputs{archive::ObservedInput{RF_MOD_BHS_READ, 3, 0, std::string(64, 'e')}};
        archive::write(preview_source, out.get(), {fixture_executable, fixture_simulation, selected_digest, inputs}, schema,
                       {rf::command_framing::Encoding::plaintext, rf::command_framing::Padding::none, 0});
    }
    requested_replay = preview_archive;
    const auto before_metadata = stream_opens;
    require(invoke_two_args(base + 0x55316c, file, nullptr, 1) == 0 && opened_stream &&
            stream_opens == before_metadata + 2 && opened_replay.filename() == L"metadata.rcx",
            "Format 4 could not open a bounded metadata copy without the gameplay observer");
    std::vector<std::uint8_t> metadata_bytes(selected_prefix.size());
    require(std::fread(metadata_bytes.data(), 1, metadata_bytes.size(), opened_stream) == metadata_bytes.size() &&
            metadata_bytes == selected_prefix && std::fgetc(opened_stream) == EOF,
            "The metadata reader could access replay bytes after the verified GameInfo prefix");
    require(invoke_replay_header(record_game.data()) == 0 && opened_stream && stream_opens == before_metadata + 2,
            "Playback entered the native reader while the metadata stream was open");
    close_replay_site = base + 0x5531ce;
    invoke_replay_close(file);
    close_replay_site = base + 0x5539c1;
    require(!opened_stream && !std::filesystem::exists(opened_replay) &&
            invoke_replay_header(record_game.data()) == 0 && stream_opens == before_metadata + 2,
            "The metadata read left a stage or granted playback without gameplay input checks");
    std::ofstream(preview_archive, std::ios::binary | std::ios::app).put('x');
    require(invoke_two_args(base + 0x55316c, file, nullptr, 1) != 0 && stream_opens == before_metadata + 2,
            "The preview exposed a changed format-4 archive to the native reader");
    requested_replay = archive_file;

    abort_opened_header = true;
    require(invoke_replay_header(record_game.data()) == 0 && !opened_stream &&
            !std::filesystem::exists(opened_replay), "An interrupted header left a native file or private copy open");
    abort_opened_header = false;

    std::array<std::uint8_t, 0x830> game{};
    network_game = reinterpret_cast<std::uintptr_t>(game.data());
    write_mapped(image, current_game, network_game);
    // Record a loose setup selection whose package and first BHS bytes can be checked independently.
    const auto script = local_root / L"scenario" / L"scripts" / L"Fixture Script.bhs";
    std::filesystem::create_directories(script.parent_path());
    std::ofstream(script, std::ios::binary).write(reinterpret_cast<const char*>(startup_script_bytes.data()),
                                                startup_script_bytes.size());
    const auto setup_source = scratch.path / L"packet-fixture.rcx";
    const auto setup_archive = scratch.path / L"packet-archive.ronreplay";
    const rf::replay_playback::PackageEnvironment loose_environment{
        scratch.path / L"riseofnations.exe", false, false, std::make_shared<rf::mods::GameplayInventory>()};
    local_package[0x151] = 1;
    rf::replay_playback::configure(registrations, loose_environment);
    const auto loose_simulation = rf::replay_playback::current_gameplay_fingerprint(base, loose_environment);
    const auto loose_selected = rf::multiplayer_fingerprint::replay_packages_fingerprint(
        {rf::mods::ActivePackage{local_root, 0}, {}}, {scratch.path, "en", false});
    const auto write_setup_archive = [&](std::vector<std::uint8_t> bytes, std::string_view simulation,
                                         std::string_view selections, std::string script_digest,
                                         bool alternate = false, bool saved = false,
                                         const archive::BhsBundle* bundle = nullptr) {
        const auto semaphore_header = bytes.size() + 404;
        bytes.resize(semaphore_header + 8 + 32 + 4 + 4);
        store(bytes.data(), semaphore_header, std::uint32_t{256});
        store(bytes.data(), semaphore_header + 4, std::uint32_t{32});
        if (alternate) bytes[semaphore_header + 10] = 2;
        if (saved) {
            store(bytes.data(), bytes.size() - 4, std::uint32_t{1});
            bytes.push_back('s');
            bytes.push_back(0);
        }
        std::ofstream(setup_source, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        const rf::Handle out(CreateFileW(setup_archive.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                         FILE_ATTRIBUTE_NORMAL, nullptr));
        require(static_cast<bool>(out), "Could not create the setup script replay fixture");
        const std::array inputs{archive::ObservedInput{RF_MOD_BHS_READ, startup_script_bytes.size(), 0,
                                                       std::move(script_digest)}};
        archive::write(setup_source, out.get(), {fixture_executable, simulation, selections, inputs, {}, {}, bundle},
                       schema,
                       {rf::command_framing::Encoding::plaintext, rf::command_framing::Padding::none, 0});
    };
    const auto write_loose_archive = [&](std::string digest, bool alternate = false, bool saved = false) {
        write_setup_archive(replay_selection_prefix(false, true, true), loose_simulation, loose_selected,
                            std::move(digest), alternate, saved);
    };
    write_loose_archive(rf::sha256(startup_script_bytes));
    constexpr unsigned native_script_flags = 0x8c21b0;
    write_mapped(image, 0x1ad7bc, base + native_script_flags);
    write_mapped(image, 0x5bf2d9, base + 0x88cbb0);
    startup_script_cache_gate = base + 0x5bf2d3;
    auto* const flags = reinterpret_cast<std::uint32_t*>(image + native_script_flags);
    const auto previous_flags = *flags;
    *flags = 0;
    const std::array setup_probes{
        rf::HookRequest{"setup flags after native comparison", 0x1ad7c1, {image + 0x1ad7c1, image + 0x1ad7c9},
                        rf::HookKind::bytes, nullptr, nullptr, {}, {}, {0x0f,0x95,0xc0,0x0f,0xb6,0xc0,0xc3,0x90}},
        jump_probe(0x5bf160, {0x55,0x8b,0xec,0x6a,0xff}, reinterpret_cast<std::uintptr_t>(native_setup_compile_probe)),
        jump_probe(0x1ad83f, {0x85,0xc0,0x0f,0x84,0xe1,0,0,0}, reinterpret_cast<std::uintptr_t>(return_from_probe)),
        jump_probe(0x61dc68, {0x8b,0xf1,0x85,0xff,0x74,0x3f}, reinterpret_cast<std::uintptr_t>(native_setup_path_assignment_tail)),
        rf::HookRequest{"setup compiler cache result", 0x5bf2dd, {0x8b,0x0c,0x81,0xe8,0x8b,0x57,0,0},
                        rf::HookKind::bytes, nullptr, nullptr, {}, {}, {0xb8,0,0,0,0,0xc3,0x90,0x90}},
        rf::HookRequest{"setup compiler reload result", 0x5bf30d, {0x8b,0x45,0x0c,0x89,0x43,0x10},
                        rf::HookKind::bytes, nullptr, nullptr, {}, {}, {0xb8,1,0,0,0,0xc3}},
    };
    manager.install_additional("setup replay fixture continuations", setup_probes);
    const auto setup_plans = rf::replay_playback::setup_script_plans(base);
    auto earlier_cache_patch = setup_plans.back();
    earlier_cache_patch.owner = "earlier compiler fixture";
    manager.install_additional("earlier compiler fixture", std::span(&earlier_cache_patch, 1));
    bool conflicted = false;
    try { manager.install_additional("verified replay setup script", setup_plans); }
    catch (const std::runtime_error&) { conflicted = true; }
    require(conflicted &&
            std::ranges::all_of(std::span(setup_plans).first<2>(), [image](const auto& plan) {
                return std::equal(plan.expected.begin(), plan.expected.end(), image + plan.rva);
            }) && manager.remove("earlier compiler fixture"),
            "A conflict at the cache selector must leave the replay activation and compiler call unclaimed");
    manager.install_additional("verified replay setup script", setup_plans);
    rf::replay_playback::enable_gameplay_input_observation(true);
    rf::replay_playback::enable_setup_script_restore(true);
    store(game.data(), 0x500, FixtureString(L"fixture script"));
    game[0x820] = 0x10;
    requested_replay = setup_archive;
    const FixtureString original_script(LR"(\Fixture Script.bhs)");
    require(check_startup_script_cache(startup_script_cache_gate, nullptr, &original_script, 0) == 0 &&
            check_startup_script_cache(startup_script_cache_gate, nullptr, &original_script, -1) == 1,
            "Regular compiles must keep the original compiler cache decision");
    const auto native_gate = [&] (int show_splash) { return invoke_setup_script_gate(image + 0x1ad7ba, show_splash); };
    const auto native_compile = [&] { return invoke_setup_script_compiler(image + 0x1ad83a, &original_script); };
    require(invoke_replay_header(record_game.data()) == 1, "The loose-script archive must open");
    store(game.data(), 0x53c, FixtureString(L"fixture.svx"));
    require(native_gate(1) == 0 && native_gate(0) == 0 && !*flags,
            "The live save name prevents loose BHS activation with or without a splash screen");
    store(game.data(), 0x53c, FixtureString(L""));
    store(game.data(), 0x500, FixtureString(L""));
    require(native_gate(0) == 0 && !*flags, "A missing live setup name must not activate the pinned BHS");
    store(game.data(), 0x500, FixtureString(L"fixture script"));
    store(game.data(), 0x528, FixtureString(L"scenario"));
    require(native_gate(0) == 0 && !*flags, "A live scenario directory is outside the loose-setup contract");
    store(game.data(), 0x528, FixtureString(L""));
    require(native_gate(1) == 1 && *flags == 0x80,
            "The normal fresh replay uses the splash screen and must activate the verified BHS");
    setup_script_resolved_path = (local_root / L"Fixture Script.bhs").native();
    require(native_compile() == 1 && !setup_script_compiles && !*flags,
            "A different native resolution must fail before invoking the compiler");
    require(original_script.view() == LR"(\Fixture Script.bhs)", "The native GameInfo-derived string stays intact");
    invoke_replay_close(file);

    setup_script_resolved_path = script.native();
    const FixtureString wrong_script(LR"(\Other Script.bhs)");
    setup_script_assigned_path.clear();
    require(invoke_replay_header(record_game.data()) == 1 && native_gate(1) == 1 &&
            invoke_setup_script_compiler(image + 0x1ad83a, &wrong_script) == 1 && !*flags &&
            !setup_script_compiles && setup_script_assigned_path.empty(),
            "An unrelated root-only native name must not be rewritten into the pinned setup script");
    invoke_replay_close(file);

    require(invoke_replay_header(record_game.data()) == 1 && native_gate(0) == 1 && native_compile() == 1 &&
            setup_script_compiles == 1 && !*flags,
            "A forced native recompile without observed BHS bytes must not activate the replay script");
    invoke_replay_close(file);

    setup_script_consumes_input = true;
    require(invoke_replay_header(record_game.data()) == 1 && native_gate(0) == 1 && native_compile() == 0 &&
            setup_script_compiles == 2 && *flags == 0x80,
            "Verified native compile and observed initial BHS must keep the solo replay script active");
    invoke_replay_close(file);
    require(!*flags && native_gate(0) == 0, "Replay close must release the native setup activation");
    for (const auto& [digest, alternate, saved] : std::array{
            std::tuple{std::string(64, '0'), false, false},
            std::tuple{rf::sha256(startup_script_bytes), true, false},
            std::tuple{rf::sha256(startup_script_bytes), false, true}}) {
        write_loose_archive(digest, alternate, saved);
        require(invoke_replay_header(record_game.data()) == 1 && native_gate(0) == 0 && !*flags,
                "Unverified bytes, alternate starts and saves must leave the native setup activation alone");
        invoke_replay_close(file);
    }

    local_package[0x151] = 0;
    const auto unselected_simulation = rf::replay_playback::current_gameplay_fingerprint(base, loose_environment);
    const auto unselected_digest = rf::multiplayer_fingerprint::replay_packages_fingerprint(
        {}, {scratch.path, "en", false});
    const auto script_digest = rf::sha256(startup_script_bytes);
    const auto write_builtin_archive = [&](const rf::replay_header::Selection& selection, bool alternate = false,
                                           bool saved = false) {
        write_setup_archive(replay_selection_prefix(selection), unselected_simulation, unselected_digest,
                            script_digest, alternate, saved);
    };
    const auto write_fixture_script = [](const std::filesystem::path& path) {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(startup_script_bytes.data()),
                                                  startup_script_bytes.size());
    };
    rf::replay_header::Selection builtin{};
    const auto compiles_before_builtin = setup_script_compiles;
    for (const auto& [name, relative, bare_name] : std::array{
            std::tuple{L"no_nukes", LR"(scenario\scripts\No_Nukes\no_nukes.bhs)", LR"(\no_nukes.bhs)"},
            std::tuple{L"auto_pause", LR"(scenario\scripts\Auto_Pause\auto_pause.bhs)", LR"(\auto_pause.bhs)"}}) {
        setup_script_relative_path = relative;
        const auto builtin_file = scratch.path / relative;
        write_fixture_script(builtin_file);
        builtin.scenario_script = name;
        store(game.data(), 0x500, FixtureString(name));
        write_builtin_archive(builtin);
        setup_script_resolved_path = builtin_file.native();
        setup_script_assigned_path.clear();
        const FixtureString original_basename(bare_name);
        require(invoke_replay_header(record_game.data()) == 1 && native_gate(1) == 1 &&
                invoke_setup_script_compiler(image + 0x1ad83a, &original_basename) == 0 && *flags == 0x80 &&
                setup_script_assigned_path == relative && original_basename.view() == bare_name,
                "A fresh replay must resolve and compile the exact native built-in at its nested category path");
        invoke_replay_close(file);
        require(!*flags, "Closing a built-in replay must release its native setup flag");
    }
    require(setup_script_compiles == compiles_before_builtin + 2, "Each audited native built-in must compile once");

    const auto refuses_builtin_setup = [&](bool admits_archive, const char* message) {
        require(invoke_replay_header(record_game.data()) == static_cast<int>(admits_archive) &&
                native_gate(1) == 0 && !*flags && setup_script_compiles == compiles_before_builtin + 2, message);
        if (admits_archive) invoke_replay_close(file);
    };
    auto invalid_selection = builtin;
    invalid_selection.scenario_script = L"other";
    store(game.data(), 0x500, FixtureString(L"other"));
    write_fixture_script(scratch.path / LR"(scenario\scripts\Auto_Pause\other.bhs)");
    write_builtin_archive(invalid_selection);
    refuses_builtin_setup(true, "A different script name is not a native built-in even with matching bytes");
    store(game.data(), 0x500, FixtureString(L"auto_pause"));

    invalid_selection = builtin;
    invalid_selection.game.id = 42;
    write_builtin_archive(invalid_selection);
    refuses_builtin_setup(false, "An archived but unresolvable game package must not fall through to a built-in");
    invalid_selection = builtin;
    invalid_selection.scenario.id = 42;
    write_builtin_archive(invalid_selection);
    refuses_builtin_setup(false, "An archived but unresolvable scenario package must not fall through to a built-in");
    invalid_selection = builtin;
    invalid_selection.game.directory = L"unexpected";
    write_builtin_archive(invalid_selection);
    refuses_builtin_setup(true, "A game directory without a package ID must not select a built-in");
    invalid_selection = builtin;
    invalid_selection.scenario.directory = L"unexpected";
    write_builtin_archive(invalid_selection);
    refuses_builtin_setup(true, "A recorded scenario directory must not select a built-in");
    invalid_selection = builtin;
    invalid_selection.scenario_path = L"unexpected.scx";
    write_builtin_archive(invalid_selection);
    refuses_builtin_setup(true, "A recorded scenario path must not select a built-in");

    bool unbound_input_refused{};
    try { write_setup_archive(replay_selection_prefix(builtin), unselected_simulation, {}, script_digest); }
    catch (const std::invalid_argument&) { unbound_input_refused = true; }
    require(unbound_input_refused, "The writer must reject observed inputs without a verified selection digest");
    write_setup_archive(replay_selection_prefix(builtin), unselected_simulation, unselected_digest, std::string(64, '0'));
    refuses_builtin_setup(true, "A built-in with different BHS bytes must not activate");
    write_builtin_archive(builtin, true);
    refuses_builtin_setup(true, "An alternate start must not restore a built-in");
    write_builtin_archive(builtin, false, true);
    refuses_builtin_setup(true, "A save start must not restore a built-in");

    write_builtin_archive(builtin);
    const FixtureString builtin_basename(LR"(\auto_pause.bhs)");
    setup_script_resolved_path = script.native();
    require(invoke_replay_header(record_game.data()) == 1 && native_gate(1) == 1 &&
            invoke_setup_script_compiler(image + 0x1ad83a, &builtin_basename) == 1 && !*flags &&
            setup_script_compiles == compiles_before_builtin + 2,
            "Native resolution to another physical file with the same bytes must not compile a pinned built-in");
    invoke_replay_close(file);
    std::filesystem::remove(scratch.path / setup_script_relative_path);
    refuses_builtin_setup(true, "A missing built-in must not activate and fall through to another file");
    setup_script_relative_path = loose_setup_script_path;

    const auto fresh_bundle = archive::BhsBundle{
        {{"profile/extra.bhs", {'a', 'd', 'd'}}},
        {{0, false, true}, {archive::BhsRoot::native_slot, true, false}}};
    const auto write_bhs_archive = [&](bool saved = false) {
        write_setup_archive(replay_selection_prefix(false), unselected_simulation, unselected_digest,
                            script_digest, false, saved, &fresh_bundle);
    };
    write_bhs_archive();
    require(invoke_replay_header(record_game.data()) == 0 && !opened_stream,
            "BHS playback must wait for the execution owner");
    rf::replay_playback::enable_bhs_restore(true);
    require(invoke_replay_header(record_game.data()) == 1, "Fresh BHS archive did not reach the native reader");
    const auto bhs_start = rf::replay_playback::bhs_start_for_game(base, game.data());
    require(bhs_start && !bhs_start->starts_from_save && bhs_start->bundle && *bhs_start->bundle == fresh_bundle &&
            !rf::replay_playback::bhs_start_for_game(base, record_game.data()),
            "Only the replay's live game may use its verified source bundle");
    invoke_replay_close(file);
    require(!rf::replay_playback::bhs_start_for_game(base, game.data()) && *bhs_start->bundle == fresh_bundle,
            "Closing the replay must retire the live binding without invalidating a held bundle");
    write_bhs_archive(true);
    require(invoke_replay_header(record_game.data()) == 0 && !opened_stream,
            "Embedded saves must use their restored registry instead of fresh script sources");
    requested_replay = stock;
    store(game.data(), 0x53c, FixtureString(L"fixture.svx"));
    require(invoke_replay_header(record_game.data()) == 1, "A stock embedded replay must still open");
    const auto stock_start = rf::replay_playback::bhs_start_for_game(base, game.data());
    require(stock_start && stock_start->starts_from_save && !stock_start->bundle,
            "A stock embedded replay has no fresh BHS sources");
    invoke_replay_close(file);
    store(game.data(), 0x53c, FixtureString(L""));
    rf::replay_playback::enable_bhs_restore(false);

    require(manager.remove("verified replay setup script") && manager.remove("setup replay fixture continuations"),
            "Restore both original setup script sites");
    *flags = previous_flags;
    std::filesystem::remove(script);
    std::filesystem::remove(script.parent_path());
    std::filesystem::remove(script.parent_path().parent_path());
    setup_script_consumes_input = false;
    startup_script_cache_gate = 0;
    rf::replay_playback::enable_setup_script_restore(false);
    rf::replay_playback::enable_gameplay_input_observation(false);
    rf::replay_playback::configure(registrations, {scratch.path / L"riseofnations.exe"});
    local_package[0x151] = 0;
    game[0x820] = 0;
    requested_replay = archive_file;

    require(invoke_network_start(game.data(), record_game.data()) == 0 && network_ui_starts == 0 &&
            network_start_cleanup == 0, "Ordinary game startup changed without a replay request");
    request_network_playback = true;
    require(invoke_network_start(game.data(), record_game.data()) == -1 && *network_mode_flag == 0 &&
            !opened_stream && network_ui_starts == 0 && network_start_cleanup == 1,
            "Network replay without archive agreement neither aborted nor cleared its playback flag");
    agree_network_playback = true;
    expected_network_manifest = std::string(64, 'c');
    require(invoke_network_start(game.data(), record_game.data()) == -1 && *network_mode_flag == 0 &&
            !opened_stream && network_ui_starts == 0 && network_start_cleanup == 2,
            "An agreement for another recording allowed this one into the network start path");
    {
        const auto playback = archive::admit(archive_file, session(), registrations);
        require(playback.has_value(), "Could not read the replay manifest for agreement");
        expected_network_manifest = playback->manifest_sha256();
    }
    require(invoke_network_start(game.data(), record_game.data()) == 1 && *network_mode_flag == 1 && opened_stream &&
            network_ui_starts == 1 && network_start_cleanup == 2,
            "An agreed archive did not reach the native network replay activation branch");
    invoke_replay_close(record_game.data() + 0x40);
    require(!opened_stream && !std::filesystem::exists(opened_replay), "Network playback did not use shared close handling");

    const auto before = stream_opens;
    std::ofstream(archive_file, std::ios::binary | std::ios::app).put('x');
    require(invoke_replay_header(record_game.data()) == 0 &&
            invoke_two_args(base + 0x55316c, file, nullptr, 1) != 0 && stream_opens == before,
            "Rejected archive reached the native gzip opener");
    verify_native_package_reads(image, scratch.path / L"packet-fixture.rcx", record_game.data(), session(), registrations);

    const std::string effective_lobby_simulation(64, 'e');
    std::ofstream(archive_source, std::ios::binary).write(reinterpret_cast<const char*>(selected_prefix.data()), selected_prefix.size());
    {
        const rf::Handle out(CreateFileW(archive_file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                         FILE_ATTRIBUTE_NORMAL, nullptr));
        require(static_cast<bool>(out), "Could not create the lobby archive fixture");
        archive::write(archive_source, out.get(), {fixture_executable, effective_lobby_simulation}, schema,
                       {rf::command_framing::Encoding::network_recording, rf::command_framing::Padding::vanilla, 0x5100});
    }
    std::array<std::uint8_t, 0x2e7c + sizeof(FixtureString)> preference_names{};
    store(preference_names.data(), 0x2e7c, FixtureString(L"MP Playback File"));
    std::array<std::uintptr_t, 5> preference_table{};
    preference_table[4] = reinterpret_cast<std::uintptr_t>(preference_names.data());
    write_mapped(image, 0x806378, reinterpret_cast<std::uintptr_t>(preference_table.data()));
    using rf::multiplayer_fingerprint::ReadReplayOffer;
    using rf::multiplayer_fingerprint::ReplayOffer;
    const rf::multiplayer_fingerprint::BindReplayLobby bind = [](ReadReplayOffer provider) noexcept -> std::uint32_t {
        bound_replay_provider = provider;
        return 0;
    };
    const rf::multiplayer_fingerprint::ConsumeReplayLobby consume = [](const char* digest, std::uint32_t length) noexcept -> std::uint32_t {
        const bool match = fixture_start_manifest == std::string_view(digest, length);
        fixture_start_manifest.clear();
        return match ? 1u : 0u;
    };
    require(rf::replay_playback::bind_network_lobby(bind, consume) && bound_replay_provider,
            "The replay opener did not bind its local archive provider");
    std::array<char, 64> manifest{};
    const auto poll_offer = [&] {
        auto result = ReplayOffer::pending;
        const auto until = GetTickCount64() + 2000;
        while (result == ReplayOffer::pending && GetTickCount64() < until) {
            result = bound_replay_provider(effective_lobby_simulation.c_str(), manifest.data());
            if (result == ReplayOffer::pending) Sleep(1);
        }
        return result;
    };
    require(poll_offer() == ReplayOffer::ordinary, "No selected replay no longer permits an ordinary lobby");
    fixture_network_preference = archive_file.native();
    require(poll_offer() == ReplayOffer::verified && fixture_preference_reads > 1,
            "The native preference did not supply the admitted local archive to the lobby");
    const std::string offered(manifest.data(), manifest.size());

    requested_replay = archive_file;
    fixture_start_manifest = offered;
    const auto before_package_removal = stream_opens;
    empty_registry();
    require(invoke_network_start(game.data(), record_game.data()) == -1 && !opened_stream &&
            stream_opens == before_package_removal + 1 && fixture_start_manifest == offered,
            "Removing a selected package consumed the multiplayer replay permit");
    installed_registry();

    const auto z38 = rf::random_ranges::mixed_multiply_high_plans();
    manager.install_additional("replay padding conflict fixture", z38);
    requested_replay = archive_file;
    fixture_start_manifest = offered;
    require(invoke_network_start(game.data(), record_game.data()) == -1 && !opened_stream &&
            fixture_start_manifest == offered,
            "The native opener consumed its permit for incompatible live network padding");
    require(poll_offer() == ReplayOffer::refused, "A cached lobby offer survived a conflicting padding rule");
    require(manager.remove("replay padding conflict fixture") && poll_offer() == ReplayOffer::verified,
            "The lobby could not re-offer a recording after restoring its live padding rule");
    fixture_start_manifest.clear();

    requested_replay = archive_file;
    require(invoke_network_start(game.data(), record_game.data()) == -1 && !opened_stream,
            "Local admission opened an archive without a lobby permit");
    require(poll_offer() == ReplayOffer::verified, "The checked lobby archive disappeared");
    fixture_start_manifest = offered;
    requested_replay = stock;
    require(invoke_network_start(game.data(), record_game.data()) == -1 && !opened_stream,
            "A stock file substituted for the current lobby's extended archive");
    require(poll_offer() == ReplayOffer::verified, "Could not recheck the selected archive");
    request_network_playback = false;
    require(invoke_network_start(game.data(), record_game.data()) == -1 && !opened_stream,
            "The game started normally after the lobby's requested replay disappeared");
    request_network_playback = true;

    require(poll_offer() == ReplayOffer::verified, "Could not recheck the admitted manifest");
    requested_replay = archive_file;
    fixture_start_manifest = offered;
    require(invoke_network_start(game.data(), record_game.data()) == 1 && opened_stream &&
            fixture_start_manifest.empty(), "The real replay opener did not consume the exact lobby manifest");
    invoke_replay_close(file);
    std::ofstream(archive_file, std::ios::binary | std::ios::app).put('x');
    require(poll_offer() == ReplayOffer::refused, "A changed replay revision retained its cached lobby offer");
    require(manager.remove("replay admission"), "Could not switch the fixture to host-backed solo admission");
    const auto inventory = std::make_shared<const rf::mods::GameplayInventory>(
        rf::mods::GameplayInventory{std::string(64, 'b'), "effective settings", {}});
    manager.install_additional("replay admission", rf::replay_playback::plans(
        base, session, registrations, agreement, {scratch.path / L"riseofnations.exe", false, false, inventory}));
    std::ofstream(scenario_root / L"fixture.scx", std::ios::binary) << "original scenario";
    store(workshop_package.data(), 0x10, &info);
    store(workshop_package.data(), 0x18, std::uint32_t{1});
    store(workshop_package.data(), 0x1c, std::uint32_t{1});
    workshop_package[0x151] = 1;
    constexpr auto xml_mod_length = 0xab4aac + 8;
    const auto previous_length = load<std::uint16_t>(base + xml_mod_length, 0);
    write_mapped(image, xml_mod_length, std::uint16_t{5});
    const rf::mods::ActiveXmlLoader solo_loader{scratch.path, "en", false};
    const std::array expected_active{*selected.game};
    const auto expected_simulation = rf::mods::effective_gameplay_fingerprint(
        *inventory, "resolver-v2\nregistration\n",
        rf::mods::active_packages_fingerprint(expected_active, nullptr, &solo_loader));
    const auto solo_archive = scratch.path / L"forecast.ronreplay";
    {
        const rf::Handle out(CreateFileW(solo_archive.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                         FILE_ATTRIBUTE_NORMAL, nullptr));
        require(static_cast<bool>(out), "Could not create the projected gameplay archive");
        archive::write(archive_source, out.get(), {fixture_executable, expected_simulation, selected_digest}, schema,
                       {rf::command_framing::Encoding::plaintext, rf::command_framing::Padding::none, 0});
    }
    requested_replay = solo_archive;
    const auto before_forecast = stream_opens;
    const auto apply_switch = [&] {
        require(workshop_package[0x151] == 1 && local_package[0x151] == 0,
                "Preflight changed the registry before the native header");
        workshop_package[0x151] = 0;
        local_package[0x151] = 1;
    };
    const auto restore_previous = [&] {
        workshop_package[0x151] = 1;
        local_package[0x151] = 0;
    };
    apply_native_replay_selection = apply_switch;
    require(invoke_replay_header(record_game.data()) == 1 && opened_stream && stream_opens == before_forecast + 2 &&
            workshop_package[0x151] == 0 && local_package[0x151] == 1,
            "The live opener did not check both the projected and applied solo package state");
    invoke_replay_close(file);
    restore_previous();
    game[0x823] = 0x10;
    require(invoke_replay_header(record_game.data()) == 0 && !opened_stream && stream_opens == before_forecast + 3 &&
            !std::filesystem::exists(opened_replay), "A retained old dropdown reached the native solo replay reader");
    game[0x823] = 0;

    apply_native_replay_selection = [&] { local_package[0x151] = 1; };
    require(invoke_replay_header(record_game.data()) == 0 && !opened_stream && stream_opens == before_forecast + 5 &&
            !std::filesystem::exists(opened_replay) && load<std::uint16_t>(reinterpret_cast<std::uintptr_t>(record_game.data()), 0x34) == 0,
            "Divergence during the native header left a solo replay active");
    restore_previous();
    apply_native_replay_selection = [&] {
        apply_switch();
        std::ofstream(scenario_root / L"fixture.scx", std::ios::binary) << "changed while loading";
    };
    require(invoke_replay_header(record_game.data()) == 0 && !opened_stream && stream_opens == before_forecast + 7 &&
            !std::filesystem::exists(opened_replay),
            "An explicitly selected scenario changed during loading but the active package list matched");
    restore_previous();
    std::ofstream(scenario_root / L"fixture.scx", std::ios::binary) << "original scenario";
    apply_native_replay_selection = apply_switch;
    require(invoke_replay_header(record_game.data()) == 1 && opened_stream && stream_opens == before_forecast + 9,
            "A rejected solo replay prevented opening a subsequent valid one");
    invoke_replay_close(file);
    restore_previous();
    const auto layout_archive = scratch.path / L"expanded-layout.ronreplay";
    constexpr rf::object_capacity::Layout expanded{15000, 3000};
    {
        const rf::Handle out(CreateFileW(layout_archive.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                         FILE_ATTRIBUTE_NORMAL, nullptr));
        require(static_cast<bool>(out), "Could not create the expanded gameplay archive");
        archive::write(archive_source, out.get(), {fixture_executable, expected_simulation, selected_digest, {}, expanded}, {},
                       {rf::command_framing::Encoding::plaintext, rf::command_framing::Padding::none, 0});
    }
    requested_replay = layout_archive;
    require(invoke_replay_header(record_game.data()) == 0 && !opened_stream,
            "An expanded replay reached native playback without an object layout owner");
    {
        rf::object_capacity::FreshInitialization owner;
        require(owner.attach(base, manager, "replay admission", {17000, 5000}), "Attach the mapped playback fixture");
        require(invoke_replay_header(record_game.data()) == 1 && opened_stream &&
                rf::replay_playback::object_layout_for_world(base, game.data()) == expanded &&
                !rf::replay_playback::object_layout_for_world(base, game.data() + 4) &&
                rf::replay_playback::object_layout_for_load(base, reinterpret_cast<void*>(file)) == expanded &&
                !rf::replay_playback::object_layout_for_load(base, reinterpret_cast<void*>(file + 4)),
                "Bind the recorded limits to exactly the native playback game and its native file");
        invoke_replay_close(file);
        require(!rf::replay_playback::object_layout_for_world(base, game.data()) &&
                !rf::replay_playback::object_layout_for_load(base, reinterpret_cast<void*>(file)),
                "Closing playback must discard archived limits before another game can use them");
    }
    std::filesystem::remove(layout_archive);
    restore_previous();
    {
        namespace profiles = rf::map_size_profiles;
        const auto generated_archive = scratch.path / L"generated-map.ronreplay";
        const auto generated_source = scratch.path / L"generated-map.rcx";
        const auto write_generated = [&](const std::filesystem::path& path, profiles::RecordedStart map,
                                         std::uint8_t header_slot, bool alternate, bool from_save) {
            auto bytes = selected_prefix;
            constexpr auto settings = 6 + std::wstring_view(L"(Version: 00.2024.06.2000)").size() * sizeof(wchar_t) + 24;
            bytes[settings + 1] = 16;
            bytes[settings + 2] = header_slot;
            const auto semaphore = bytes.size() + 404;
            bytes.resize(semaphore + 8 + 32 + 4 + 4);
            store(bytes.data(), semaphore, std::uint32_t{256});
            store(bytes.data(), semaphore + 4, std::uint32_t{32});
            bytes[semaphore + 8 + 1] = 2;
            if (alternate) bytes[semaphore + 8 + 2] = 2;
            if (from_save) {
                store(bytes.data(), bytes.size() - 4, std::uint32_t{1});
                bytes.push_back('x');
                bytes.push_back(0);
            }
            const auto payload = bytes.size();
            for (int i = 0; i < 2; ++i) {
                const auto offset = bytes.size();
                bytes.resize(offset + 19);
                store(bytes.data(), offset, 42 + i);
                store(bytes.data(), offset + 4, seat);
                store(bytes.data(), offset + 8, 1);
                store(bytes.data(), offset + 12, stamp);
                store(bytes.data(), offset + 16, std::uint16_t{1});
                bytes[offset + 18] = 1;
            }
            std::ofstream(generated_source, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            const rf::Handle out(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                             FILE_ATTRIBUTE_NORMAL, nullptr));
            require(static_cast<bool>(out), "Create the generated map replay fixture");
            archive::write(generated_source, out.get(), {fixture_executable, expected_simulation, selected_digest, {}, {}, map},
                           {}, {rf::command_framing::Encoding::plaintext, rf::command_framing::Padding::none, 0});
            return payload;
        };
        constexpr profiles::RecordedStart archived{16, 6, 248};
        const auto payload = write_generated(generated_archive, archived, 6, false, false);
        requested_replay = generated_archive;
        apply_native_replay_selection = apply_switch;
        require(invoke_replay_header(record_game.data()) == 0 && !opened_stream,
                "A generated map archive cannot start without the registered size adapter");

        const auto size_plans = profiles::Dispatch::plans(base);
        manager.validate(size_plans);
        const std::array map_probes{
            rf::HookRequest{"replay computed size fixture", 0x18ce0b, {0x85,0xf6,0x75,0x2e}, rf::HookKind::bytes,
                            nullptr, nullptr, {}, {}, {0x8b,0xc3,0xc3,0x90}},
            rf::HookRequest{"replay world init fixture", 0x18d001, {0x85,0xc0}, rf::HookKind::bytes,
                            nullptr, nullptr, {}, {}, {0xc3,0x90}},
            rf::HookRequest{"replay half reset continuation fixture", 0x186f88, {0x83,0xbe,0x1c,0x08,0,0,0},
                            rf::HookKind::bytes, nullptr, nullptr, {}, {}, {0xc3,0x90,0x90,0x90,0x90,0x90,0x90}},
            jump_probe(0x2b76f0, {0x55,0x8b,0xec,0x6a,0xff}, reinterpret_cast<std::uintptr_t>(accept_recorded_world)),
        };
        manager.install_additional("playback size probes", map_probes);
        const std::array active_size_plans{size_plans[0], size_plans[1], size_plans[6]};
        manager.install_additional("playback size policy", active_size_plans);
        profiles::Dispatch owner;
        constexpr std::array configured{profiles::Profile{16, 6, 495, 495}};
        require(owner.attach(base, configured), "Attach the mapped replay size policy");
        for (const auto& [map, slot, alternate, from_save, name] : std::array{
                 std::tuple{archived, std::uint8_t{5}, false, false, L"wrong-slot.ronreplay"},
                 std::tuple{archived, std::uint8_t{6}, true, false, L"alternate-start.ronreplay"},
                 std::tuple{archived, std::uint8_t{6}, false, true, L"embedded-save.ronreplay"},
                 std::tuple{profiles::RecordedStart{16, 6, 495}, std::uint8_t{6}, false, false, L"wrong-side.ronreplay"}}) {
            requested_replay = scratch.path / name;
            write_generated(requested_replay, map, slot, alternate, from_save);
            require(invoke_replay_header(record_game.data()) == 0 && !opened_stream,
                    "An inconsistent native start must not reach the replay reader");
        }
        requested_replay = generated_archive;
        apply_native_replay_selection = [&] {
            apply_switch();
            game[0x25] = 16;
            game[0x26] = 5;
            game[0x821] = 2;
            game[0x822] = 0;
        };
        require(invoke_replay_header(record_game.data()) == 0 && !opened_stream,
                "The archive must not bind if the loaded game differs from the verified native start");
        restore_previous();

        apply_native_replay_selection = [&] {
            apply_switch();
            game[0x26] = 6;
        };
        require(invoke_replay_header(record_game.data()) == 1 && opened_stream,
                "Admit the checked generated map replay");
        const auto bound = rf::replay_playback::map_start_for_world(base, game.data());
        require(bound && bound->start == archived && bound->half_world &&
                !rf::replay_playback::map_start_for_world(base, game.data() + 4),
                "Bind the checked map size to the exact game after the real replay admission hook");
        game[0x820] = 0x10;
        invoke_replay_half_reset(image + 0x186f81, game.data());
        require(game[0x821] == 2, "The approved archive must preserve the native half-world state");

        constexpr unsigned world_slot = 0x806188, sizes_count = 0xa7fc9c, sizes_data = 0xa7fca8;
        constexpr unsigned coord_start = 0x8ab3ac, coord_mid = 0x8ae5fc;
        const auto old_world = load<std::uintptr_t>(base + world_slot, 0);
        const auto old_count = load<unsigned>(base + sizes_count, 0);
        const auto old_sizes = load<std::uintptr_t>(base + sizes_data, 0);
        const auto old_start = load<std::uintptr_t>(base + coord_start, 0);
        const auto old_mid = load<std::uintptr_t>(base + coord_mid, 0);
        std::array<std::uint8_t, 0x138> live_world{};
        std::array<std::uint8_t, 7 * 0x58> sizes{};
        int tile_storage{};
        write_mapped(image, world_slot, live_world.data());
        write_mapped(image, sizes_count, 7u);
        write_mapped(image, sizes_data, sizes.data());
        write_mapped(image, coord_start, base + coord_start);
        write_mapped(image, coord_mid, base + coord_start + 49152 * sizeof(std::int32_t));
        store(live_world.data(), 0x134, &tile_storage);
        {
            profiles::FreshStartScope scope{game.data()};
            const auto side = choose_recorded_map_size(image + 0x18cdb4, game.data());
            require(side == archived.side && initialize_recorded_world(image + 0x18cffc, live_world.data(), side, side) == 0,
                    "The native world start must receive the checked archived size");
            scope.finish(base, true);
        }
        require(std::fseek(opened_stream, static_cast<long>(payload), SEEK_SET) == 0, "Skip the checked native replay header");
        store(file, 0, std::uintptr_t{});
        store(file, 4, opened_stream);
        using NativeRead = int (__thiscall *)(void*, void*, int, int, int);
        const auto read = reinterpret_cast<NativeRead>(base + 0x552d90);
        std::array<std::uint8_t, 0x218> packet{};
        actual_packet_frame = true;
        require(read(record_game.data(), packet.data(), 42, seat, 0) == 1,
                "The checked replay must release the first packet only after its world matches");
        store(live_world.data(), 4, 247);
        require(read(record_game.data(), packet.data(), 43, seat, 1) == -1 && !opened_stream &&
                !rf::replay_playback::map_start_for_world(base, game.data()),
                "A changed replay world must refuse the next packet and release the size binding");
        actual_packet_frame = false;
        invoke_replay_half_reset(image + 0x186f81, game.data());
        require(!game[0x821], "Without the verified archive the native half-world reset must run");
        game[0x820] = 0;
        restore_previous();
        write_mapped(image, world_slot, old_world);
        write_mapped(image, sizes_count, old_count);
        write_mapped(image, sizes_data, old_sizes);
        write_mapped(image, coord_start, old_start);
        write_mapped(image, coord_mid, old_mid);
        require(manager.remove("playback size policy") && manager.remove("playback size probes"),
                "Restore the generated map replay fixture sites");
    }
    apply_native_replay_selection = {};
    write_mapped(image, xml_mod_length, previous_length);

    write_mapped(image, 0x806378, std::uintptr_t{});
    fixture_network_preference.clear();
    write_mapped(image, registry_rva, old_registry);
    write_mapped(image, install_compare_rva, old_compare);
    require(manager.remove("replay admission") && manager.remove("offline replay probes"),
            "Replay handoff rollback failed");
    DWORD unused{};
    require(VirtualProtect(network_mode_flag, 1, flag_protection, &unused) != FALSE,
            "Could not restore native network flag fixture protection");
}

}

int wmain(int argc, wchar_t** argv) {
    try {
        require(argc == 2, "Expected the original Steam EE 2024 executable");
        const auto identity = rf::inspect_binary(argv[1]);
        require(rf::is_ee2024(identity), "Fixture executable identity rejected");
        const rf::Handle file(CreateFileW(argv[1], GENERIC_READ, FILE_SHARE_READ, nullptr,
                                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        require(file.get() && file.get() != INVALID_HANDLE_VALUE, "Could not open fixture executable");
        const rf::Handle mapped(CreateFileMappingW(file.get(), nullptr, PAGE_READONLY | SEC_IMAGE, 0, 0, nullptr));
        require(static_cast<bool>(mapped), "Could not create fixture mapping");
        const auto unmap = [](std::uint8_t* ptr) { UnmapViewOfFile(ptr); };
        const std::unique_ptr<std::uint8_t, decltype(unmap)> image(
            static_cast<std::uint8_t*>(MapViewOfFile(mapped.get(), FILE_MAP_READ, 0, 0, 0)), unmap);
        require(static_cast<bool>(image), "Could not map fixture executable");
        verify_automatic_script_plans(image.get(), identity.image_size);
        verify_shared_replay_plans(image.get(), identity);
        verify_address_space_measurement();
        verify_solo_checksum_shortcut(image.get(), identity.image_size);
        verify_forwarded_order_feedback(image.get(), identity.image_size);
        verify(image.get(), identity.image_size);
        verify_native_lifetime_observer(image.get(), identity.image_size);
        verify_native_world_start(image.get(), identity.image_size);
        verify_native_scenario_filter(image.get(), identity.image_size);
        verify_lifetime_save_stream(image.get(), identity.image_size);
        // SEC_IMAGE mappings in the fixture may still carry preferred-base operands.
        write_mapped(image.get(), 0x639d76, reinterpret_cast<std::uintptr_t>(image.get()) + 0x6b22d0);
        write_mapped(image.get(), 0x639d88, reinterpret_cast<std::uintptr_t>(image.get()) + 0x8060a4);
        verify_replay_bhs_bundle();
        verify_replay_header_selection();
        verify_recording_capture(image.get(), identity.image_size);
        verify_replay_chooser(image.get(), identity.image_size);
        verify_offline_replay_handoff(image.get(), identity.image_size);
        std::cout << "PASS mapped command framing, native decoder, object lifetimes and named caster scenario filter\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
