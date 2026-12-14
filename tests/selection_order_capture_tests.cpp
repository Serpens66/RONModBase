#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/selection_order_capture.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
struct Call {
    std::uintptr_t package{}, payload{}, group{};
    int size{};
    std::uint32_t resume{};
    bool operator==(const Call&) const = default;
};

Call captured, forwarded;
unsigned captures, forwards;
int native_result;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

int capture(rf::selection_order_capture::Append original, void* package, const std::uint8_t* payload,
            std::int16_t size, std::uintptr_t group, std::uint32_t resume) noexcept {
    ++captures;
    captured = {reinterpret_cast<std::uintptr_t>(package), reinterpret_cast<std::uintptr_t>(payload), group, size, resume};
    return original(package, payload, size);
}

__declspec(naked) void native_return() { __asm ret 8 }

void observe_native(safetyhook::Context& context) {
    ++forwards;
    const auto* const stack = reinterpret_cast<const std::uintptr_t*>(context.esp);
    forwarded = {context.ecx, stack[1], 0, static_cast<std::int16_t>(stack[2]), 0};
    context.eax = static_cast<std::uintptr_t>(native_result);
    context.eip = reinterpret_cast<std::uintptr_t>(native_return);
}

enum GroupSource { argument = 0, esi_group, ebx_group, local_group, edi_group };

__declspec(naked) int invoke(void*, const void*, void*, const std::uint8_t*, int, GroupSource) {
    __asm {
        push ebp
        mov ebp, esp
        push 0
        push esi
        push ebx
        push edi
        xor esi, esi
        xor ebx, ebx
        xor edi, edi
        mov eax, [ebp + 8]
        mov edx, [ebp + 28]
        test edx, edx
        jz setup_native_call
        mov dword ptr [ebp + 8], 0
        cmp edx, esi_group
        jne try_ebx
        mov esi, eax
        jmp setup_native_call
    try_ebx:
        cmp edx, ebx_group
        jne try_local
        mov ebx, eax
        jmp setup_native_call
    try_local:
        cmp edx, local_group
        jne use_edi
        mov [ebp - 4], eax
        jmp setup_native_call
    use_edi:
        mov edi, eax
    setup_native_call:
        mov ecx, [ebp + 16]
        push dword ptr [ebp + 24]
        push dword ptr [ebp + 20]
        jmp dword ptr [ebp + 12]
    }
}

__declspec(naked) void resume_invocation() {
    __asm {
        // The native callee must already have removed both stack arguments.
        lea ecx, [ebp - 16]
        cmp esp, ecx
        je correct_stack
        mov eax, -1234
        mov esp, ecx
    correct_stack:
        pop edi
        pop ebx
        pop esi
        mov esp, ebp
        pop ebp
        ret
    }
}

void verify(std::uint8_t* image, std::size_t image_size) {
    const std::array<std::vector<std::uint8_t>, 31> resume_bytes{{
        {0x8b, 0xe5, 0x5d, 0xc2, 0x28, 0},             // Manager MoveTo
        {0x8b, 0xe5, 0x5d, 0xc2, 0x10, 0},             // Manager Patrol
        {0x8b, 0xe5, 0x5d, 0xc2, 4, 0},                // Manager Halt
        {0x8b, 0xe5, 0x5d, 0xc2, 8, 0},                // Manager Stance
        {0x5f, 0x5e, 0x8b, 0xe5, 0x5d, 0xc2, 0x14, 0}, // Manager Attack
        {0x5f, 0x5e, 0x8b, 0xe5, 0x5d, 0xc2, 0x14, 0}, // Manager SwarmAround
        {0x8b, 0xe5, 0x5d, 0xc2, 0x1c, 0},             // Manager LaunchPatrol
        {0x5f, 0x5e, 0x8b, 0xe5, 0x5d, 0xc2, 0x18, 0}, // Manager Trade
        {0x5e, 0x8b, 0xe5, 0x5d, 0xc3},                // GroupOut Halt
        {0x5f, 0x5e, 0x5b, 0x8b, 0xe5},                // GroupOut Patrol
        {0x5e, 0x8b, 0xe5, 0x5d, 0xc3},                // GroupOut StopSpell
        {0x5f, 0x5e, 0x5b, 0x8b, 0xe5},                // GroupOut AttackGround
        {0x5e, 0x8b, 0xe5, 0x5d, 0xc2, 4, 0},          // GroupOut SetTransport
        {0x8b, 0x0d, 0x10, 0x62, 0xc0, 0},             // Options Stance (rebased below)
        {0x5f, 0x5e, 0x5b, 0x8b, 0xe5},                // GroupOut SiegeAttack
        {0x5f, 0x5e, 0x5b, 0x8b, 0xe5},                // GroupOut Guard
        {0x5f, 0x5e, 0x5b, 0x8b, 0xe5},                // GroupOut Follow
        {0x5e, 0x8b, 0xe5, 0x5d, 0xc2, 0x0c, 0},       // GroupOut Garrison
        {0x8b, 0x4d, 0xf4, 0x5f, 0x5e},               // GroupOut Gather
        {0x8b, 0xe5, 0x5d, 0xc2, 8, 0},                // Manager Disband
        {0x5f, 0x5e, 0x8b, 0xe5, 0x5d},                // GroupOut EjectAll
        {0x5e, 0x8b, 0xe5, 0x5d, 0xc3},                // Options Alarm
        {0x68, 0xa1, 0, 0, 0},                        // Options Scramble
        {0xa1, 0x10, 0x62, 0xc0, 0},                  // Options Recall (rebased below)
        {0xeb, 0x03, 0x8b, 0x75, 0xf0},               // Options Transfer
        {0x8b, 0xe5, 0x5d, 0xc2, 0x1c, 0},             // Manager Flight
        {0x5e, 0x8b, 0xe5, 0x5d, 0xc2, 8, 0},          // GroupOut UnitMask
        {0x8b, 0xcf, 0xe8, 0x91, 0xf7, 0, 0},          // Options AirRepeat
        {0x5e, 0x8b, 0xe5, 0x5d, 0xc2, 0x0c, 0},       // GroupOut Form
        {0x8b, 0xe5, 0x5d, 0xc2, 0x1c, 0},             // Manager Build
        {0x8b, 0xe5, 0x5d, 0xc2, 0x18, 0},             // Manager Spell
    }};
    constexpr std::array<GroupSource, 31> group_sources{
        argument, argument, argument, argument, argument, argument, argument, argument,
        esi_group, ebx_group, esi_group, local_group, esi_group, edi_group, ebx_group,
        local_group, local_group, esi_group, ebx_group, argument, esi_group,
        esi_group, esi_group, esi_group, ebx_group, argument,
        esi_group, esi_group, esi_group, argument, argument,
    };
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto orders = rf::selection_order_capture::plans(base, capture);
    std::vector<rf::HookRequest> probes{{"native append probe", 0x54bae0, {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf8},
        rf::HookKind::mid_hook, reinterpret_cast<void*>(observe_native)}};
    for (std::size_t i = 0; i < orders.size(); ++i) {
        const auto resume = orders[i].rva + 5;
        auto expected = resume_bytes[i];
        const unsigned operand = orders[i].rva == 0x321568 ? 2 : orders[i].rva == 0x31c6ed ? 1 : 0;
        if (operand) {
            // SEC_IMAGE maps absolute operands at the system's chosen image address.
            std::memcpy(expected.data() + operand, image + resume + operand, 4);
        }
        auto code = std::vector<std::uint8_t>(expected.size(), 0x90);
        code.front() = 0xe9;
        const auto displacement = reinterpret_cast<std::uintptr_t>(resume_invocation) - (base + resume + 5);
        std::memcpy(code.data() + 1, &displacement, 4);
        probes.push_back({"typed issuer epilogue probe", resume, std::move(expected),
            rf::HookKind::bytes, nullptr, nullptr, {}, {}, std::move(code)});
    }
    rf::HookManager manager(image, image_size);
    manager.install("typed issuer probes", probes);
    manager.install_additional("typed issuer calls", orders);
    require(manager.recheck() == 0, "Typed issuer hooks failed live recheck");
    std::array<std::uint8_t, 25> payload{};
    int group{}, package{};
    for (std::size_t i = 0; i < orders.size(); ++i) {
        const auto& plan = orders[i];
        for (const int result : {0, 1}) {
            captured = forwarded = {};
            captures = forwards = 0;
            native_result = result;
            const auto payload_size = result ? 25 : -7;
            require(invoke(&group, image + plan.rva, &package, payload.data(), payload_size, group_sources[i]) == result,
                    "Wrapped native return or stack cleanup changed");
            const Call expected{reinterpret_cast<std::uintptr_t>(&package), reinterpret_cast<std::uintptr_t>(payload.data()),
                reinterpret_cast<std::uintptr_t>(&group), payload_size, plan.rva + 5};
            require(captures == 1 && captured == expected, "Typed capture lost the exact caller group or native arguments");
            require(forwards == 1 && forwarded == Call{expected.package, expected.payload, 0, payload_size, 0},
                    "Native append did not see the original arguments exactly once");
        }
    }
    require(manager.remove("typed issuer calls") && manager.remove("typed issuer probes"), "Typed issuer rollback failed");
    for (const auto& plan : orders)
        require(std::equal(plan.expected.begin(), plan.expected.end(), image + plan.rva), "Original issuer call changed");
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
        std::cout << "PASS mapped typed selection commands, caller context, native return and rollback\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
