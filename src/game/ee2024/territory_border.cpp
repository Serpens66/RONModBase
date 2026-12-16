#include "game/ee2024/territory_border.hpp"

#include <cstring>

namespace rf::territory_border {
namespace {
__declspec(naked) void load_regular_breadth() {
    __asm {
        movss xmm2, dword ptr [edx + 0x144]
        pushfd
        push eax
        movd eax, xmm2
        test eax, eax
        jle native_value
        cmp eax, 0x7f800000
        jae native_value
        mulss xmm2, dword ptr [width_multiplier]
    native_value:
        pop eax
        popfd
        ret
    }
}

__declspec(naked) void load_morph_breadth() {
    __asm {
        movss xmm0, dword ptr [ebx + 0x144]
        pushfd
        push eax
        movd eax, xmm0
        test eax, eax
        jle native_value
        cmp eax, 0x7f800000
        jae native_value
        mulss xmm0, dword ptr [width_multiplier]
    native_value:
        pop eax
        popfd
        ret
    }
}

void redirect_load(HookRequest& plan, std::uintptr_t image, std::uintptr_t stub) {
    // CALL returns into the padding, then execution continues after the original MOVSS.
    plan.kind = HookKind::bytes;
    plan.replacement = {0xe8, 0, 0, 0, 0, 0x90, 0x90, 0x90};
    const auto displacement = stub - (image + plan.rva + 5);
    std::memcpy(plan.replacement.data() + 1, &displacement, sizeof(displacement));
}
}

std::array<HookRequest, 2> width_plans(std::uintptr_t image, bool enable) {
    // Read the current engine parameter at both render paths, including after a world reload.
    constexpr auto feature = "territory_border_width";
    std::array<HookRequest, 2> plans{{
        {"regular border breadth", 0x47fb2a, {0xf3, 0x0f, 0x10, 0x92, 0x44, 0x01, 0, 0},
            HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"morph border breadth", 0x48104b, {0xf3, 0x0f, 0x10, 0x83, 0x44, 0x01, 0, 0},
            HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
    if (enable) {
        redirect_load(plans[0], image, reinterpret_cast<std::uintptr_t>(load_regular_breadth));
        redirect_load(plans[1], image, reinterpret_cast<std::uintptr_t>(load_morph_breadth));
    }
    return plans;
}
}
