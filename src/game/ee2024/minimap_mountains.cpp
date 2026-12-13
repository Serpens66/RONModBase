#include "game/ee2024/minimap_mountains.hpp"

#include <cstring>

namespace rf::minimap_mountains {
namespace {
std::uintptr_t render_feature{};

__declspec(naked) void draw_feature() {
    __asm {
        mov ecx, ebx
        jmp dword ptr [render_feature]
    }
}
}

HookRequest flat_plan(std::uintptr_t base) {
    constexpr std::uint32_t site = 0x4d05b6;
    render_feature = base + 0x4cf710;
    // Keep the caller's native return address and pass MOUNTAIN_FEATURE to the flat renderer.
    std::vector<std::uint8_t> replacement{0x6a, 0x00, 0xe8, 0, 0, 0, 0};
    const auto rel32 = reinterpret_cast<std::uintptr_t>(draw_feature) - (base + site + replacement.size());
    std::memcpy(replacement.data() + 3, &rel32, sizeof(rel32));
    return {"minimap_mountain_style", site, {0x6a, 0x01, 0xe8, 0x33, 0x4c, 0xf8, 0xff},
        HookKind::bytes, nullptr, nullptr, "minimap_mountain_style", "ronmodbase", std::move(replacement)};
}
}
