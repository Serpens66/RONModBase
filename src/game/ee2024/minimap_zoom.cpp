#include "game/ee2024/minimap_zoom.hpp"
#include "game/ee2024/minimap_lifecycle.hpp"
#include "game/ee2024/minimap_zoom_uv.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace rf::minimap_zoom {
namespace {
constexpr std::uintptr_t current_map_rva = 0xa399ac;
constexpr std::uintptr_t current_world_rva = 0x8061d0;
constexpr std::uintptr_t main_camera_rva = 0x806200;
constexpr std::uintptr_t scene_rva = 0x80620c;
constexpr std::uintptr_t active_camera_rva = 0xa335a8;
constexpr std::size_t camera_offset = 0x808;
constexpr std::size_t dragging_offset = 0x1320;
constexpr int coord_per_cell = 768;
constexpr float limit_offset = 20000;

struct Point {
    float x{}, y{};
    bool operator==(const Point&) const = default;
};

struct ZoomState {
    std::uintptr_t map{}, world{};
    unsigned requested{1}, applied{1};
    int width{}, height{};
    Point center{}, wheel_center{};
    bool ready{}, anchored{};
};

std::uintptr_t image;
unsigned maximum;
std::uintptr_t blip_image;
unsigned blip_budget;
ZoomState zoom;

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

void rebuild_blips() noexcept {
    const auto scene = read(image + scene_rva);
    if (scene) write(scene, 0x22e, std::uint8_t{1});
}

void invalidate(std::uintptr_t camera) noexcept {
    write(camera, 0x28c, 1);
    write(camera, 0xb1, std::uint8_t{0});
}

float stock_distance(std::uintptr_t camera) noexcept {
    const auto level = read<unsigned>(camera, 0x294);
    return level < 7 ? read<float>(camera, 0x320 + level * sizeof(float)) : 0;
}

bool valid_quad(std::uintptr_t map) noexcept {
    return read<int>(map, 0xba0) == 4 && read(map, 0xbac) &&
           read<int>(map, 0xbe0) == 6 && read(map, 0xbec);
}

bool ready_viewport(std::uintptr_t map) noexcept {
    if (!zoom.ready && read(map, 0x184)) {
        // Stock mouse projection populates these lazily. Wheel and drawing can arrive first.
        using Setup = void (__thiscall *)(void*);
        reinterpret_cast<Setup>(image + 0x4cbad0)(reinterpret_cast<void*>(map + 0x270));
    }
    return read<int>(map, 0x274) > 0 && read<int>(map, 0x278) > 0;
}

Point view_center(std::uintptr_t map, std::uintptr_t camera) noexcept {
    const Point look_at{read<float>(camera, 0x304), read<float>(camera, 0x308)};
    const Point view{
        (static_cast<float>(read<int>(map, 0x10d0)) + read<int>(map, 0x10d4)) * 0.5f,
        (static_cast<float>(read<int>(map, 0x10d8)) + read<int>(map, 0x10dc)) * 0.5f,
    };
    return std::abs(view.x - look_at.x) < limit_offset && std::abs(view.y - look_at.y) < limit_offset ? view : look_at;
}

float fit_axis(float center, int cells) noexcept {
    const float extent = static_cast<float>(cells * coord_per_cell);
    const float half_view = extent / (2 * zoom.requested);
    return std::clamp(center, half_view, extent - half_view);
}

void restore(std::uintptr_t camera, float distance) noexcept {
    if (zoom.applied == 1) return;
    if (distance > 0 && std::isfinite(distance)) write(camera, 0x2f0, distance);
    invalidate(camera);
    rebuild_blips();
    zoom.applied = 1;
}

void before_camera_update(safetyhook::Context& context) noexcept {
    const auto map = context.edi;
    const auto camera = context.ecx;
    if (!map || map != read(image + current_map_rva) || camera != map + camera_offset ||
        camera != read(image + active_camera_rva)) return;
    const auto world = read(image + current_world_rva);
    if (map != zoom.map || world != zoom.world) zoom = {map, world};

    const auto distance = stock_distance(camera);
    const auto main = read(image + main_camera_rva);
    if (world) {
        zoom.width = read<int>(world);
        zoom.height = read<int>(world, 4);
    }
    constexpr int max_axis = std::numeric_limits<std::uint16_t>::max();
    zoom.ready = world && main && read<int>(camera, 0x280) && distance > 0 && std::isfinite(distance) &&
        zoom.width > 0 && zoom.width <= max_axis && zoom.height > 0 && zoom.height <= max_axis &&
        valid_quad(map) && ready_viewport(map);
    if (!zoom.ready || zoom.requested == 1) {
        zoom.anchored = false;
        restore(camera, distance);
        return;
    }

    const bool held = read<int>(map, dragging_offset) && zoom.applied > 1;
    auto center = held ? zoom.center : view_center(map, main);
    if (held && zoom.anchored) center = zoom.wheel_center;
    zoom.anchored = false;
    if (!std::isfinite(center.x) || !std::isfinite(center.y)) {
        restore(camera, distance);
        return;
    }
    center = {fit_axis(center.x, zoom.width), fit_axis(center.y, zoom.height)};
    const auto new_distance = distance / zoom.requested;
    if (center != zoom.center || zoom.applied != zoom.requested || new_distance != read<float>(camera, 0x2f0))
        rebuild_blips();
    zoom.center = center;
    zoom.applied = zoom.requested;
    // Both stock center writes already ran. Leave the existing transform call in place.
    write(camera, 0x304, center.x);
    write(camera, 0x308, center.y);
    write(camera, 0x2f0, new_distance);
    invalidate(camera);
}

void anchor_during_drag(std::uintptr_t map, unsigned next, int x, int y) noexcept {
    if (zoom.applied == 1 || next == 1 || !read<int>(map, dragging_offset) ||
        !std::in_range<short>(x) || !std::in_range<short>(y)) return;
    const auto saved_x = read<short>(map, 0x150);
    const auto saved_y = read<short>(map, 0x152);
    write(map, 0x150, static_cast<short>(x));
    write(map, 0x152, static_cast<short>(y));
    using Pick = int (__thiscall *)(void*, int*, int*);
    int world_x{}, world_y{};
    reinterpret_cast<Pick>(image + 0x4d26a0)(reinterpret_cast<void*>(map), &world_x, &world_y);
    write(map, 0x150, saved_x);
    write(map, 0x152, saved_y);
    const auto ratio = static_cast<float>(zoom.applied) / next;
    zoom.wheel_center = {world_x - (world_x - zoom.center.x) * ratio, world_y - (world_y - zoom.center.y) * ratio};
    zoom.anchored = true;
}

void __fastcall wheel(void* window, void*, int delta, int x, int y) noexcept {
    const auto map = reinterpret_cast<std::uintptr_t>(window);
    if (!delta || !zoom.ready || map != zoom.map || map != read(image + current_map_rva) ||
        zoom.world != read(image + current_world_rva)) {
        using Wheel = void (__thiscall *)(void*, int, int, int);
        reinterpret_cast<Wheel>(image + 0x1c360)(window, delta, x, y);
        return;
    }
    const auto next = delta > 0 ? std::min(maximum, zoom.requested * 2) : std::max(1u, zoom.requested / 2);
    if (next != zoom.requested) {
        zoom.anchored = false;
        anchor_during_drag(map, next, x, y);
    }
    zoom.requested = next;
}

void remap_layer(std::uintptr_t map) noexcept {
    if (zoom.applied > 1 && map == zoom.map && zoom.world == read(image + current_world_rva) &&
        map + camera_offset == read(image + active_camera_rva)) remap_uv(map, zoom.width, zoom.height);
}

void remap_background(safetyhook::Context& context) noexcept { remap_layer(context.edi); }
void remap_overlay(safetyhook::Context& context) noexcept { remap_layer(context.esi); }

__declspec(naked) void skip_blip() { __asm ret 0x24 }

bool outside_blip_view(const safetyhook::Context& context) noexcept {
    if (zoom.applied == 1 || context.ecx != zoom.map || zoom.world != read(image + current_world_rva) ||
        context.ecx + camera_offset != read(image + active_camera_rva)) return false;
    const auto x = read<int>(context.esp, 4);
    const auto y = read<int>(context.esp, 8);
    const auto margin = 0.98f * coord_per_cell / (2 * zoom.applied);
    return std::abs(static_cast<float>(x) - zoom.center.x) > margin * zoom.width ||
           std::abs(static_cast<float>(y) - zoom.center.y) > margin * zoom.height;
}

bool exceeds_blip_budget(const safetyhook::Context& context) noexcept {
    if (!blip_budget || !context.ecx) return false;
    const auto layer = read<unsigned>(context.esp, 0x20);
    if (layer >= 5) return false;
    const auto count = read<unsigned>(context.ecx, 0xbfc + layer * 0x1c);
    const auto shape = read<int>(context.esp, 0x1c);
    const auto outline = read<std::uint32_t>(context.esp, 0xc);
    // Shape 6 emits two quads. Shape 1 emits one, regardless of its outline color.
    const auto vertices = shape == 6 || (shape != 1 && outline == read<std::uint32_t>(blip_image + 0x88d260))
        ? 8u : 4u;
    return count > blip_budget - vertices;
}

void filter_blip(safetyhook::Context& context) noexcept {
    if (outside_blip_view(context) || exceeds_blip_budget(context))
        context.eip = reinterpret_cast<std::uintptr_t>(skip_blip);
}
}

HookRequest blip_plan() {
    return {"minimap_blip_filter", blip_rva, {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf0}, HookKind::mid_hook,
            reinterpret_cast<void*>(filter_blip), nullptr, "minimap_blips", "ronmodbase"};
}

std::array<HookRequest, 3> raised_blip_scan_plans() {
    const auto make = [](const char* name, std::uint32_t rva, std::uint8_t offset) {
        return HookRequest{name, rva, {0x81, 0xba, offset, 0x0c, 0, 0, 0x88, 0x13, 0, 0}, HookKind::bytes,
            nullptr, nullptr, "minimap_blips", "ronmodbase", {0x81, 0xba, offset, 0x0c, 0, 0, 0x60, 0xea, 0, 0}};
    };
    return {{make("minimap_unit_scan_limit", 0x4cd040, 0x50),
             make("minimap_building_scan_limit", 0x4cd780, 0x34),
             make("minimap_unit_overlay_scan_limit", 0x4ce090, 0x50)}};
}

void set_blip_budget(std::uintptr_t base, unsigned limit) noexcept {
    blip_image = base;
    blip_budget = limit;
}

void reset(std::uintptr_t map) noexcept {
    if (map == zoom.map) zoom = {};
}

std::array<HookRequest, 7> plans(std::uintptr_t base, unsigned maximum_zoom) {
    image = base;
    maximum = maximum_zoom;
    zoom = {};
    const auto bytes = [](std::uintptr_t pointer) {
        const auto address = static_cast<std::uint32_t>(pointer);
        std::vector<std::uint8_t> result(sizeof address);
        std::memcpy(result.data(), &address, sizeof address);
        return result;
    };
    return {{
        {"minimap_wheel", 0x754b54, bytes(base + 0x1c360), HookKind::bytes, nullptr, nullptr,
         feature, "ronmodbase", bytes(reinterpret_cast<std::uintptr_t>(wheel))},
        {"minimap_redraw_camera", 0x4c842a, {0xff, 0x50, 0x08, 0x8b, 0x07}, HookKind::mid_hook,
         reinterpret_cast<void*>(before_camera_update), nullptr, feature, "ronmodbase"},
        minimap_lifecycle::init_plan(),
        {"minimap_background_uv", 0x4cb87b, {0x8d, 0x87, 0xb8, 0x0b, 0, 0}, HookKind::mid_hook,
         reinterpret_cast<void*>(remap_background), nullptr, feature, "ronmodbase"},
        {"minimap_fog_uv", 0x4cc446, {0x8d, 0x86, 0xb8, 0x0b, 0, 0}, HookKind::mid_hook,
         reinterpret_cast<void*>(remap_overlay), nullptr, feature, "ronmodbase"},
        {"minimap_borders_uv", 0x4cc6b1, {0x8d, 0x86, 0xb8, 0x0b, 0, 0}, HookKind::mid_hook,
         reinterpret_cast<void*>(remap_overlay), nullptr, feature, "ronmodbase"},
        blip_plan(),
    }};
}
}
