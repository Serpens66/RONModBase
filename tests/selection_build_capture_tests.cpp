#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/selection_build_capture.hpp"
#include "game/ee2024/selection_call.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {

constexpr std::uintptr_t solo_site = 0x53f17a;
constexpr std::uintptr_t send_site = 0x540360;
constexpr std::uintptr_t multiplayer_site = 0x53fa46;
constexpr std::uintptr_t decode_site = 0x54acd9;
constexpr std::uintptr_t assign_site = 0x30793b;
constexpr std::uintptr_t local_package = 0x227100;
constexpr std::uintptr_t fifo_package = 0x227200;
constexpr std::uintptr_t simulation_group = 0x227300;
constexpr std::uint64_t outer_ticket = 0x1234567887654321;
constexpr std::uint64_t nested_ticket = 0xabcdef0123456789;
constexpr std::uint64_t failed_ticket = 0x1234567700000001;

const std::array<std::uint8_t, 4> commands{0x19, 0x19, 0x19, 0x19};
const auto* const outer = commands.data();
const auto* const unmatched = outer + 1;
const auto* const nested = outer + 2;
const auto* const failed = outer + 3;

enum class Step { seal, process, send, begin, decode, success, assign, end, finish };

struct Event {
    Step step;
    std::uint64_t subject;
    std::array<std::uintptr_t, 5> args{};
    bool operator==(const Event&) const = default;
};

std::vector<Event> events;
std::uintptr_t base;
unsigned stack_errors;
bool nested_receivers_ok = true;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

std::uintptr_t address(const void* ptr) { return reinterpret_cast<std::uintptr_t>(ptr); }

__declspec(naked) int invoke(std::uintptr_t, std::uintptr_t, const std::uintptr_t*, unsigned) {
    __asm {
        push ebp
        mov ebp, esp
        mov ecx, [ebp + 12]
        mov edx, [ebp + 16]
        mov eax, [ebp + 20]
        test eax, eax
        jz enter_site
    push_argument:
        dec eax
        push dword ptr [edx + eax * 4]
        jnz push_argument
    enter_site:
        jmp dword ptr [ebp + 8]
    }
}

__declspec(naked) void resume_invocation() {
    __asm {
        cmp esp, ebp
        je correct_stack
        inc dword ptr [stack_errors]
        mov esp, ebp
    correct_stack:
        pop ebp
        ret
    }
}

template<class... Args>
int run(std::uintptr_t site, std::uintptr_t self, Args... args) {
    const std::array<std::uintptr_t, sizeof...(Args)> parameters{static_cast<std::uintptr_t>(args)...};
    return invoke(base + site, self, parameters.data(), static_cast<unsigned>(parameters.size()));
}

void seal(std::uintptr_t package) noexcept { events.push_back({Step::seal, package}); }

std::uint64_t begin(std::uintptr_t package, const std::uint8_t* payload) noexcept {
    events.push_back({Step::begin, package, {address(payload)}});
    if (payload == outer) return outer_ticket;
    if (payload == nested) return nested_ticket;
    return payload == failed ? failed_ticket : 0;
}

void success(std::uint64_t ticket, int slot, int owner, int queue) noexcept {
    events.push_back({Step::success, ticket, {static_cast<std::uintptr_t>(slot),
        static_cast<std::uintptr_t>(owner), static_cast<std::uintptr_t>(queue)}});
}

void end(std::uint64_t ticket) noexcept { events.push_back({Step::end, ticket}); }
void finish(std::uintptr_t package) noexcept { events.push_back({Step::finish, package}); }

void __fastcall original_process_all(std::uintptr_t package, void*) {
    events.push_back({Step::process, package});
}

void __fastcall original_send(std::uintptr_t package, void*, std::uintptr_t peer, std::uintptr_t transport) {
    events.push_back({Step::send, package, {peer, transport}});
}

int __fastcall original_decode(std::uintptr_t package, void*, const std::uint8_t* payload) {
    events.push_back({Step::decode, package, {address(payload)}});
    if (payload == failed) return 25;
    if (payload == outer) {
        const auto untracked_result = run(decode_site, fifo_package, address(unmatched));
        const auto tracked_result = run(decode_site, fifo_package, address(nested));
        nested_receivers_ok = untracked_result == 11 && tracked_result == 12;
        run(assign_site, simulation_group, 0, 3, 5, 6, 1);
        run(assign_site, simulation_group, -1, 3, 5, 6, 1);
        run(assign_site, simulation_group, 9, 3, 5, 6, 0);
        return 37;
    }
    run(assign_site, simulation_group, 9, 3, 5, 6, 1);
    return payload == unmatched ? 11 : 12;
}

void __fastcall original_assign(std::uintptr_t group, void*, std::uintptr_t slot, std::uintptr_t owner,
                                std::uintptr_t queue, std::uintptr_t order, std::uintptr_t flag) {
    events.push_back({Step::assign, group, {slot, owner, queue, order, flag}});
}

rf::HookRequest jump_probe(unsigned rva, std::vector<std::uint8_t> expected, std::uintptr_t target) {
    auto code = rf::selection_call::bytes(base + rva, target);
    code.front() = 0xe9;
    code.resize(expected.size(), 0x90);
    return {"build capture fixture probe", rva, std::move(expected), rf::HookKind::bytes,
            nullptr, nullptr, {}, {}, std::move(code)};
}

void verify(std::uint8_t* image, std::size_t image_size) {
    using rf::selection_build_capture::plans;
    base = reinterpret_cast<std::uintptr_t>(image);
    events.reserve(40);
    const auto bridges = plans(base, {seal, begin, success, end, finish});
    std::vector<std::uint8_t> mp_resume{0x8b, 0x35, 0, 0, 0, 0};
    // The absolute operand is relocated when SEC_IMAGE is mapped.
    std::memcpy(mp_resume.data() + 2, image + multiplayer_site + 7, 4);
    const auto resume = reinterpret_cast<std::uintptr_t>(resume_invocation);
    const std::array probes{
        jump_probe(0x54c500, {0x53, 0x8b, 0xdc, 0x83, 0xec, 0x08},
                   reinterpret_cast<std::uintptr_t>(original_process_all)),
        jump_probe(0x54c1e0, {0x55, 0x8b, 0xec, 0x83, 0xec, 0x14},
                   reinterpret_cast<std::uintptr_t>(original_send)),
        jump_probe(0x548110, {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf8},
                   reinterpret_cast<std::uintptr_t>(original_decode)),
        jump_probe(0x30fbe0, {0x55, 0x8b, 0xec, 0x6a, 0xff},
                   reinterpret_cast<std::uintptr_t>(original_assign)),
        jump_probe(solo_site + 5, {0xe9, 0xdf, 0x09, 0, 0}, resume),
        jump_probe(send_site + 5, {0x33, 0xc0, 0x66, 0x89, 0x43, 0x38}, resume),
        jump_probe(multiplayer_site + 5, std::move(mp_resume), resume),
        jump_probe(decode_site + 5, {0x8b, 0x4d, 0xf4, 0x64, 0x89, 0x0d, 0, 0, 0, 0}, resume),
        jump_probe(assign_site + 5, {0x8b, 0x7d, 0xf0, 0xe9, 0xa6, 0xfe, 0xff, 0xff}, resume),
    };
    rf::HookManager manager(image, image_size);
    manager.install("build probes", probes);
    manager.install_additional("build capture", bridges);
    require(manager.recheck() == 0, "Mapped build bridge guards did not survive recheck");

    run(solo_site, local_package);
    run(send_site, local_package, 0, 0x35);
    run(multiplayer_site, fifo_package);
    require(events == std::vector<Event>{{Step::seal, local_package}, {Step::process, local_package},
        {Step::finish, local_package}, {Step::seal, local_package}, {Step::send, local_package, {0, 0x35}},
        {Step::process, fifo_package}, {Step::finish, fifo_package}}, "Normal package seal/finish order or native send arguments changed");

    events.clear();
    require(run(decode_site, local_package, address(outer)) == 37 && nested_receivers_ok,
            "Native receiver result changed");
    require(events == std::vector<Event>{
        {Step::begin, local_package, {address(outer)}}, {Step::decode, local_package, {address(outer)}},
        {Step::begin, fifo_package, {address(unmatched)}}, {Step::decode, fifo_package, {address(unmatched)}},
        {Step::assign, simulation_group, {9, 3, 5, 6, 1}},
        {Step::begin, fifo_package, {address(nested)}}, {Step::decode, fifo_package, {address(nested)}},
        {Step::success, nested_ticket, {9, 3, 5}}, {Step::assign, simulation_group, {9, 3, 5, 6, 1}},
        {Step::end, nested_ticket}, {Step::success, outer_ticket, {0, 3, 5}},
        {Step::assign, simulation_group, {0, 3, 5, 6, 1}},
        {Step::assign, simulation_group, {static_cast<std::uintptr_t>(-1), 3, 5, 6, 1}},
        {Step::assign, simulation_group, {9, 3, 5, 6, 0}}, {Step::end, outer_ticket}},
        "Nested build tickets, slot zero, or original assignment ABI changed");

    events.clear();
    require(run(decode_site, fifo_package, address(failed)) == 25, "Rejected build did not return native command length");
    run(assign_site, simulation_group, 9, 3, 5, 6, 1);
    require(events == std::vector<Event>{{Step::begin, fifo_package, {address(failed)}},
        {Step::decode, fifo_package, {address(failed)}}, {Step::end, failed_ticket},
        {Step::assign, simulation_group, {9, 3, 5, 6, 1}}}, "A failed receive or unrelated call published success");
    require(stack_errors == 0, "A build bridge changed native stack cleanup");

    require(manager.remove("build capture") && manager.remove("build probes"), "Build bridge rollback failed");
    for (const auto& bridge : bridges)
        require(std::equal(bridge.expected.begin(), bridge.expected.end(), image + bridge.rva),
                "Rollback failed to restore a native build call");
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
        const auto unmap = [](std::uint8_t* pointer) { UnmapViewOfFile(pointer); };
        const std::unique_ptr<std::uint8_t, decltype(unmap)> image(
            static_cast<std::uint8_t*>(MapViewOfFile(mapped.get(), FILE_MAP_READ, 0, 0, 0)), unmap);
        require(static_cast<bool>(image), "Could not map fixture image");
        verify(image.get(), identity.image_size);
        std::cout << "PASS mapped build seal, scoped receive, assignment, native ABI and rollback\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
