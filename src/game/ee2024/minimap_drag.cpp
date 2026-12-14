#include "game/ee2024/minimap_drag.hpp"
#include "game/ee2024/minimap_selection.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace rf::minimap_drag {
namespace {
constexpr std::uintptr_t world_rva = 0x8061d0;
constexpr std::uintptr_t main_camera_rva = 0x806200;
constexpr std::uintptr_t projection_rva = 0x4d26a0;
constexpr std::uintptr_t set_location_rva = 0x444a60;
constexpr std::uintptr_t resume = 0x191c0d;
constexpr int coord_per_cell = 768;
constexpr float max_recent_offset = 20000.0f;
std::uintptr_t image;

template <class T = std::uintptr_t>
T read(std::uintptr_t address, std::size_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof value);
    return value;
}

float midpoint(std::uintptr_t map, std::size_t first) noexcept {
    return (static_cast<float>(read<int>(map, first)) + static_cast<float>(read<int>(map, first + 4))) * 0.5f;
}

void center_view(safetyhook::Context& context) noexcept {
    const auto map = context.ecx;
    if (!map || !read<int>(map, 0x1320)) return;

    // W46 replaces the periodic update. The original button-down move remains
    // separate and can run before the first rendered view rectangle is ready.
    context.eip = image + resume;
    if (minimap_selection::box_active(map)) return;
    const auto camera = read(image + main_camera_rva);
    const auto world = read(image + world_rva);
    if (!camera || !world || (read<std::uint8_t>(camera, 0x35c) & 4)) return;
    const auto width = read<int>(world);
    const auto height = read<int>(world, 4);
    constexpr int max_axis = std::numeric_limits<std::uint16_t>::max();
    if (width <= 0 || height <= 0 || width > max_axis || height > max_axis) return;

    const auto current_x = read<float>(camera, 0x304);
    const auto current_y = read<float>(camera, 0x308);
    const auto offset_x = midpoint(map, 0x10d0) - current_x;
    const auto offset_y = midpoint(map, 0x10d8) - current_y;
    if (!(std::abs(offset_x) <= max_recent_offset && std::abs(offset_y) <= max_recent_offset)) return;

    using Project = int (__thiscall *)(void*, int*, int*);
    int x{}, y{};
    reinterpret_cast<Project>(image + projection_rva)(reinterpret_cast<void*>(map), &x, &y);
    // Clamp the point selected on the minimap before applying the view-center
    // offset. The resulting camera look-at can legitimately cross a map edge.
    const auto target_x = static_cast<int>(static_cast<float>(std::clamp(x, 0, width * coord_per_cell)) - offset_x);
    const auto target_y = static_cast<int>(static_cast<float>(std::clamp(y, 0, height * coord_per_cell)) - offset_y);
    if (std::trunc(current_x) == static_cast<float>(target_x) &&
        std::trunc(current_y) == static_cast<float>(target_y)) return;

    using SetLocation = void (__thiscall *)(void*, int, int);
    reinterpret_cast<SetLocation>(image + set_location_rva)(reinterpret_cast<void*>(camera), target_x, target_y);
    constexpr int changed = 1;
    std::memcpy(reinterpret_cast<void*>(camera + 0x28c), &changed, sizeof changed);
}
}

std::array<HookRequest, 1> plans(std::uintptr_t base) {
    image = base;
    return {{
        {"minimap_periodic_drag", 0x191c08, {0xe8,0x93,0x0f,0x34,0}, HookKind::mid_hook,
         reinterpret_cast<void*>(center_view), nullptr, feature, "ronmodbase"},
    }};
}
}
