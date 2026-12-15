#include "game/ee2024/nuke_screen_effects.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <cmath>
#include <cstring>
#include <limits>

namespace rf::nuke_screen_effects {
namespace {
constexpr unsigned world_rva = 0x8061d0;
constexpr unsigned console_rva = 0x806210;
constexpr unsigned active_camera_rva = 0xa335a8;
constexpr unsigned visibility_rva = 0x4642e0;
constexpr unsigned stock_null_path = 0x52b632;
constexpr int coord_per_cell = 768;
constexpr std::uint8_t visibility_entry[]{0x55,0x8b,0xec,0x83,0xec,0x1c};
std::uintptr_t image{};

template<class T>
T read(std::uintptr_t address) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof value);
    return value;
}

// Takes the native entry and two cells. TerrainOut expects ECX/EDX and caller-cleaned dimensions.
__declspec(naked) int __cdecl check_visibility(std::uintptr_t, int, int) {
    __asm {
        mov eax, dword ptr [esp + 4]
        mov ecx, dword ptr [esp + 8]
        mov edx, dword ptr [esp + 12]
        push 12
        push 12
        call eax
        add esp, 8
        ret
    }
}

void restrict_flash(safetyhook::Context& context) noexcept {
    const PreserveThreadState preserve;
    const auto world = read<std::uintptr_t>(image + world_rva);
    if (!world || !context.ecx || !read<std::uintptr_t>(image + console_rva) ||
        !read<std::uintptr_t>(image + active_camera_rva)) return;

    const auto width = read<int>(world);
    const auto height = read<int>(world + 4);
    const auto x = read<float>(context.ebp - 8);
    const auto y = read<float>(context.ebp - 4);
    constexpr auto coord_bound = static_cast<float>(std::numeric_limits<int>::max());
    if (!std::isfinite(x) || !std::isfinite(y) || x < 0 || y < 0 || x >= coord_bound || y >= coord_bound) return;
    const auto cell_x = static_cast<int>(x) / coord_per_cell;
    const auto cell_y = static_cast<int>(y) / coord_per_cell;
    if (cell_x >= width || cell_y >= height) return;

    const auto visibility = image + visibility_rva;
    if (std::memcmp(reinterpret_cast<const void*>(visibility), visibility_entry, sizeof visibility_entry)) return;
    if (check_visibility(visibility, cell_x - 6, cell_y - 6)) return;

    context.eax = 0;
    context.eip = image + stock_null_path;
}
}

std::array<HookRequest, 3> plans(std::uintptr_t base, bool visible_only) {
    if (visible_only) image = base;
    constexpr auto feature = "nuke_screen_effects";
    return {{
        {"nuke_screen_effects_getter", 0x52b409, {0x8b,0x01,0x8b,0x80,0xbc,0,0,0},
         visible_only ? HookKind::mid_hook : HookKind::guard,
         visible_only ? reinterpret_cast<void*>(restrict_flash) : nullptr, nullptr, feature, "ronmodbase"},
        {"nuke_screen_effects_null_check", 0x52b411, {0xff,0xd0,0x85,0xc0,0x0f,0x84,0x17,0x02,0,0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"nuke_screen_effects_continue", stock_null_path, {0xf3,0x0f,0x10,0x7d,0xe8,0xf3,0x0f,0x10,0x75,0xf0,
             0xf3,0x0f,0x10,0x6d,0xfc,0xf3,0x0f,0x10,0x65,0xf8,0xf3,0x0f,0x10,0x4d,0xf4},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}
}
