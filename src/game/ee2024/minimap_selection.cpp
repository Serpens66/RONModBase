#include "game/ee2024/minimap_selection.hpp"
#include "game/ee2024/minimap_selection_candidates.hpp"

#include <windows.h>
#include <algorithm>
#include <cstring>

namespace rf::minimap_selection {
namespace {
constexpr std::uintptr_t current_map_rva = 0xa399ac;
constexpr std::uintptr_t world_rva = 0x8061d0;
constexpr std::uintptr_t capture_rva = 0xa334f4;
constexpr std::uintptr_t nonclient_capture_rva = 0xa334f0;
constexpr std::uintptr_t native_release_capture_rva = 0x59dc0;
constexpr std::size_t moving_camera = 0x1320;
constexpr std::size_t enabled = 0x135c;

enum class Mode { none, box, camera };

struct Gesture {
    std::uintptr_t map{}, world{};
    Point start{}, end{};
    Mode mode{};
};

std::uintptr_t image;
Gesture gesture;

template <class T = std::uintptr_t>
T read(std::uintptr_t address, std::size_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof value);
    return value;
}

template <class T>
void write(std::uintptr_t address, std::size_t offset, T value) noexcept {
    std::memcpy(reinterpret_cast<void*>(address + offset), &value, sizeof value);
}

bool current_map(std::uintptr_t map) noexcept {
    return map && map == read(image + current_map_rva);
}

bool selection_allowed() noexcept {
    const auto options = read(image + 0x806204);
    return !read<std::uint8_t>(image + 0x8b7dfb) && (!options || !read<int>(options, 0x24));
}

void release_capture(std::uintptr_t map) noexcept {
    if (read(image + capture_rva) != map) return;
    if (current_map(map)) {
        using Release = void (__thiscall *)(void*);
        reinterpret_cast<Release>(image + native_release_capture_rva)(reinterpret_cast<void*>(map));
    } else {
        // The global still points to our former map. Its virtual methods may no longer be live.
        write(image, capture_rva, std::uintptr_t{0});
    }
}

void cancel_if_stale() noexcept {
    if (gesture.mode == Mode::none) return;
    const auto map = gesture.map;
    if (!current_map(map) || gesture.world != read(image + world_rva) || read(image + capture_rva) != map ||
        !read<std::uint8_t>(map, enabled) || (gesture.mode == Mode::box && !selection_allowed())) cancel(map);
}

using NativeMouse = void (__thiscall *)(void*, int, int);
using NativeWindow = void (__thiscall *)(void*);

bool begin_box(std::uintptr_t map, Point point) noexcept {
    if (!current_map(map) || !read<std::uint8_t>(map, enabled) || read<int>(map, moving_camera) ||
        read(image + capture_rva) || read(image + nonclient_capture_rva) || !selection_allowed()) return false;
    const auto world = read(image + world_rva);
    using KeyState = SHORT (WINAPI *)(int);
    const auto key_state = read<KeyState>(image + 0x6c53e8);
    if (!world || !key_state || !(key_state(VK_SHIFT) & 0x8000)) return false;
    if (read(map, 0x184)) {
        // Stock mouse projection can leave these dimensions unset until the first click.
        reinterpret_cast<NativeWindow>(image + 0x4cbad0)(reinterpret_cast<void*>(map + 0x270));
    }
    if (read<int>(map, 0x274) <= 0 || read<int>(map, 0x278) <= 0) return false;
    gesture = {map, world, point, point, Mode::box};
    write(image, capture_rva, map);
    return true;
}

void __fastcall left_down(void* window, void*, int x, int y) noexcept {
    const auto map = reinterpret_cast<std::uintptr_t>(window);
    cancel_if_stale();
    if (gesture.map == map) cancel(map);
    if (begin_box(map, {x, y})) return;

    const bool could_start = current_map(map) && read<std::uint8_t>(map, enabled) && !read<int>(map, moving_camera);
    reinterpret_cast<NativeMouse>(image + 0x4c79b0)(window, x, y);
    if (could_start && current_map(map) && read<int>(map, moving_camera) && read(image + capture_rva) == map) {
        const auto world = read(image + world_rva);
        if (world) {
            gesture = {map, world, {}, {}, Mode::camera};
            ShowCursor(FALSE);
        }
    }
}

void __fastcall move(void* window, void*, int x, int y) noexcept {
    const auto map = reinterpret_cast<std::uintptr_t>(window);
    cancel_if_stale();
    if (gesture.mode == Mode::box && gesture.map == map) gesture.end = {x, y};
    reinterpret_cast<NativeMouse>(image + 0x4c6f00)(window, x, y);
}

void __fastcall left_up(void* window, void*, int x, int y) noexcept {
    const auto map = reinterpret_cast<std::uintptr_t>(window);
    cancel_if_stale();
    if (gesture.map == map) {
        const auto completed = gesture;
        gesture = {};
        if (completed.mode == Mode::box) {
            release_capture(map);
            if (current_map(map) && read(image + world_rva) == completed.world) {
                try { select_units(image, map, completed.start, {x, y}); }
                catch (...) {} // Never unwind through the native input dispatcher.
            }
            return;
        }
        if (completed.mode == Mode::camera) ShowCursor(TRUE);
    }
    reinterpret_cast<NativeMouse>(image + 0x4c7b40)(window, x, y);
}

void __fastcall draw_view(void* window, void*) noexcept {
    reinterpret_cast<NativeWindow>(image + 0x4c7f70)(window);
    cancel_if_stale();
    const auto map = reinterpret_cast<std::uintptr_t>(window);
    if (gesture.mode != Mode::box || gesture.map != map) return;
    const auto width = read<int>(map, 0x274), height = read<int>(map, 0x278);
    if (width <= 0 || height <= 0) return;
    const auto [left, right] = std::minmax(gesture.start.x, gesture.end.x);
    const auto [top, bottom] = std::minmax(gesture.start.y, gesture.end.y);
    if (right < 0 || bottom < 0 || left >= width || top >= height) return;
    const auto white = reinterpret_cast<const void*>(image + 0x88d26c);
    using DrawBox = void (__thiscall *)(void*, int, int, int, int, const void*, const void*);
    // Stock draw_view_rect passes the embedded Buffer, not the WorldMap window.
    auto* const buffer = reinterpret_cast<void*>(map + 0x154);
    reinterpret_cast<DrawBox>(image + 0x111190)(buffer, std::max(left, 0), std::max(top, 0),
                                                std::min(right, width - 1), std::min(bottom, height - 1), white, white);
}

void __fastcall close(void* window, void*) noexcept {
    cancel(reinterpret_cast<std::uintptr_t>(window));
    reinterpret_cast<NativeWindow>(image + 0x4cb980)(window);
}

void __fastcall activate(void* handler, void*, unsigned active, int minimized) noexcept {
    if (!active || minimized) cancel(gesture.map);
    using Activate = void (__thiscall *)(void*, unsigned, int);
    reinterpret_cast<Activate>(image + 0x149b30)(handler, active, minimized);
}
}

void cancel(std::uintptr_t map) noexcept {
    if (!map || gesture.map != map) return;
    const auto mode = gesture.mode;
    gesture = {};
    if (mode == Mode::camera) {
        if (current_map(map)) write(map, moving_camera, 0);
        ShowCursor(TRUE);
    }
    release_capture(map);
}

bool box_active(std::uintptr_t map) noexcept {
    return gesture.mode == Mode::box && gesture.map == map && current_map(map) &&
        gesture.world == read(image + world_rva) && read(image + capture_rva) == map;
}

std::array<HookRequest, 6> plans(std::uintptr_t base) {
    image = base;
    const auto bytes = [](std::uintptr_t pointer) {
        const auto address = static_cast<std::uint32_t>(pointer);
        std::vector<std::uint8_t> result(sizeof address);
        std::memcpy(result.data(), &address, sizeof address);
        return result;
    };
    const auto slot = [&](const char* name, unsigned rva, unsigned native_rva, auto callback) {
        return HookRequest{name, rva, bytes(base + native_rva), HookKind::bytes, nullptr, nullptr,
                           feature, "ronmodbase", bytes(reinterpret_cast<std::uintptr_t>(callback))};
    };
    return {{
        slot("minimap_left_down", 0x754b1c, 0x4c79b0, left_down),
        slot("minimap_mouse_move", 0x754b10, 0x4c6f00, move),
        slot("minimap_left_up", 0x754b20, 0x4c7b40, left_up),
        slot("minimap_view_rect", 0x754e8c, 0x4c7f70, draw_view),
        slot("minimap_close", 0x754a54, 0x4cb980, close),
        slot("ui_activate", 0x764d50, 0x149b30, activate),
    }};
}
}
