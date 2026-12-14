#include "game/ee2024/selection_order_capture.hpp"

#include "game/ee2024/selection_call.hpp"

namespace rf::selection_order_capture {
namespace {
constexpr std::uintptr_t append_rva = 0x54bae0;
std::uintptr_t image;
Handler typed_handler;

int __stdcall append_typed(void* package, const std::uint8_t* payload, int size,
                           std::uintptr_t group, std::uintptr_t resume) noexcept {
    const auto original = reinterpret_cast<Append>(image + append_rva);
    const auto native_size = static_cast<std::int16_t>(size);
    if (!typed_handler) return original(package, payload, native_size);
    return typed_handler(original, package, payload, native_size, group,
                         static_cast<std::uint32_t>(resume - image));
}

__declspec(naked) void capture_group() {
    __asm {
        // EAX carries the audited group's address. All native arguments are still on entry.
        push dword ptr [esp]
        push eax
        push dword ptr [esp + 16]
        push dword ptr [esp + 16]
        push ecx
        call append_typed
        ret 8
    }
}

__declspec(naked) void group_from_argument() {
    __asm {
        mov eax, [ebp + 8]
        jmp capture_group
    }
}

__declspec(naked) void group_from_esi() {
    __asm {
        mov eax, esi
        jmp capture_group
    }
}

__declspec(naked) void group_from_ebx() {
    __asm {
        mov eax, ebx
        jmp capture_group
    }
}

__declspec(naked) void group_from_local() {
    __asm {
        mov eax, [ebp - 4]
        jmp capture_group
    }
}

__declspec(naked) void group_from_edi() {
    __asm {
        mov eax, edi
        jmp capture_group
    }
}

}

std::array<HookRequest, 31> plans(std::uintptr_t base, Handler handler) {
    image = base;
    typed_handler = handler;
    const auto plan = [base](const char* name, unsigned rva, void (*bridge)() = group_from_argument) {
        return HookRequest{name, rva, selection_call::bytes(base + rva, base + append_rva), HookKind::bytes, nullptr, nullptr,
            "selection_orders", "ronmodbase", selection_call::bytes(base + rva, reinterpret_cast<std::uintptr_t>(bridge))};
    };
    return {{plan("selection_order_move", 0x54178a), plan("selection_order_patrol", 0x541846),
             plan("selection_order_halt", 0x541902), plan("selection_order_stance", 0x54156a),
             plan("selection_order_attack", 0x541636), plan("selection_order_swarm", 0x541706),
             plan("selection_order_launch_patrol", 0x5418b8), plan("selection_order_trade", 0x5419bc),
             plan("selection_group_halt", 0x30adb1, group_from_esi),
             plan("selection_group_patrol", 0x30ae47, group_from_ebx),
             plan("selection_group_stop_spell", 0x308a61, group_from_esi),
             plan("selection_group_attack_ground", 0x30af31, group_from_local),
             plan("selection_group_transport", 0x30ad59, group_from_esi),
             plan("selection_options_stance", 0x321568, group_from_edi),
             plan("selection_group_siege_attack", 0x30b04f, group_from_ebx),
             plan("selection_group_guard", 0x30896d, group_from_local),
             plan("selection_group_follow", 0x308a0d, group_from_local),
             plan("selection_group_garrison", 0x30aa05, group_from_esi),
             plan("selection_group_gather", 0x30ac4a, group_from_ebx),
             plan("selection_order_disband", 0x541b0a),
             plan("selection_group_eject", 0x308c4b, group_from_esi),
             plan("selection_options_alarm", 0x31c466, group_from_esi),
             plan("selection_options_scramble", 0x31c649, group_from_esi),
             plan("selection_options_recall", 0x31c6ed, group_from_esi),
             plan("selection_options_transfer", 0x32355a, group_from_ebx),
             plan("selection_order_flight", 0x541d98),
             plan("selection_group_unit_mask", 0x3088cf, group_from_esi),
             plan("selection_options_air_repeat", 0x31c8a3, group_from_esi),
             plan("selection_group_form", 0x30b0e5, group_from_esi),
             plan("selection_order_build", 0x541c88),
             plan("selection_order_spell", 0x541bd2)}};
}
}
