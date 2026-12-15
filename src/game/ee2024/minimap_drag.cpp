#include "game/ee2024/minimap_drag.hpp"
#include "game/ee2024/minimap_selection.hpp"
#include "game/ee2024/command_outbox.hpp"
#include "game/ee2024/local_game_message.hpp"
#include "game/ee2024/object_lifetimes.hpp"
#include "hooks/simulation.hpp"

#include <atomic>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace rf::minimap_drag {
namespace {
constexpr std::uintptr_t world_rva = 0x8061d0;
constexpr std::uintptr_t game_const_rva = 0x8061e8;
constexpr std::uintptr_t leaders_const_rva = 0x8061e0;
constexpr std::uintptr_t team_colors_rva = 0xa39ce0;
constexpr std::uintptr_t can_see_borders_rva = 0x2d5f60, border_color_rva = 0x4c2980;
constexpr std::size_t native_world_cell_size = 0x1c, native_leader_size = 0x6eec;
constexpr std::size_t native_team_color_size = 100;
constexpr unsigned native_team_color_count = 10;
constexpr std::uintptr_t main_camera_rva = 0x806200;
constexpr std::uintptr_t worldmap_rva = 0xa399ac;
constexpr std::uintptr_t active_camera_rva = 0xa335a8;
constexpr std::uintptr_t projection_rva = 0x4d26a0;
constexpr std::uintptr_t set_location_rva = 0x444a60;
constexpr std::uintptr_t resume = 0x191c0d;
constexpr int coord_per_cell = 768;
constexpr float max_recent_offset = 20000.0f;
std::atomic<Dispatch*> active;

struct FocusPass {
    std::uintptr_t image;
    std::uintptr_t map;
    command_outbox::LocalSession local;
    std::uint64_t revision;
    bool accepted{};
};
thread_local FocusPass* focus_pass{};

class FocusScope {
public:
    explicit FocusScope(FocusPass& pass) noexcept : previous_(focus_pass) {
        focus_pass = previous_ ? &ignored_ : &pass;
    }
    ~FocusScope() { focus_pass = previous_; }
private:
    FocusPass* previous_;
    FocusPass ignored_{};
};

template <class T = std::uintptr_t>
T read(std::uintptr_t address, std::size_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof value);
    return value;
}

float midpoint(std::uintptr_t map, std::size_t first) noexcept {
    return (static_cast<float>(read<int>(map, first)) + static_cast<float>(read<int>(map, first + 4))) * 0.5f;
}

void set_center(std::uintptr_t image, std::uintptr_t camera, int x, int y,
                float offset_x, float offset_y, float current_x, float current_y) noexcept {
    const auto target_x = static_cast<int>(static_cast<float>(x) - offset_x);
    const auto target_y = static_cast<int>(static_cast<float>(y) - offset_y);
    if (std::trunc(current_x) == static_cast<float>(target_x) &&
        std::trunc(current_y) == static_cast<float>(target_y)) return;

    using SetLocation = void (__thiscall *)(void*, int, int);
    reinterpret_cast<SetLocation>(image + set_location_rva)(reinterpret_cast<void*>(camera), target_x, target_y);
    constexpr int changed = 1;
    std::memcpy(reinterpret_cast<void*>(camera + 0x28c), &changed, sizeof changed);
}

bool read_view(const FocusPass& pass, RONModBaseLocalMapViewV1& view, std::uintptr_t& camera) noexcept {
    if (!pass.image || command_outbox::local_session(pass.image) != pass.local ||
        object_lifetimes::live_state().revision() != pass.revision ||
        !object_lifetimes::on_world_thread(reinterpret_cast<const void*>(pass.local.game)) ||
        pass.map != read(pass.image + worldmap_rva)) return false;
    camera = read(pass.image + main_camera_rva);
    const auto world = read(pass.image + world_rva);
    if (!world || !camera || camera != read(pass.image + active_camera_rva)) return false;
    const auto width = read<int>(world);
    const auto height = read<int>(world, 4);
    constexpr int max_axis = std::numeric_limits<std::uint16_t>::max();
    if (width <= 0 || height <= 0 || width > max_axis || height > max_axis) return false;

    const auto left = read<int>(pass.map, 0x10d0);
    const auto right = read<int>(pass.map, 0x10d4);
    const auto top = read<int>(pass.map, 0x10d8);
    const auto bottom = read<int>(pass.map, 0x10dc);
    if (left == right && top == bottom) return false;
    view = {pass.revision, width, height, left, top, right, bottom};
    return true;
}

void center_view(std::uintptr_t image, safetyhook::Context& context) noexcept {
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
    set_center(image, camera, std::clamp(x, 0, width * coord_per_cell),
               std::clamp(y, 0, height * coord_per_cell), offset_x, offset_y, current_x, current_y);
}
void render(safetyhook::Context& context) noexcept {
    if (const auto* dispatch = active.load(std::memory_order_acquire)) dispatch->apply(context);
}
}

std::uint32_t read_local_view(RONModBaseLocalMapViewV1* out, std::uint32_t size) noexcept {
    if (!out || size != sizeof(*out)) return RONMODBASE_LOCAL_MAP_VIEW_INVALID_TARGET;
    RONModBaseLocalMapViewV1 view{};
    std::uintptr_t camera{};
    if (!focus_pass || !read_view(*focus_pass, view, camera)) return RONMODBASE_LOCAL_MAP_VIEW_UNAVAILABLE;
    *out = view;
    return RONMODBASE_LOCAL_MAP_VIEW_OK;
}

std::uint32_t focus_local_view(std::uint64_t revision, std::int32_t x, std::int32_t y) noexcept {
    auto* pass = focus_pass;
    RONModBaseLocalMapViewV1 view{};
    std::uintptr_t camera{};
    if (!pass || !read_view(*pass, view, camera) || revision != view.world_revision)
        return RONMODBASE_LOCAL_MAP_VIEW_UNAVAILABLE;
    if (x < 0 || y < 0 || x >= view.width_cells * coord_per_cell || y >= view.height_cells * coord_per_cell)
        return RONMODBASE_LOCAL_MAP_VIEW_INVALID_TARGET;
    if (pass->accepted || read<int>(pass->map, 0x1320) || minimap_selection::box_active(pass->map) ||
        (read<std::uint8_t>(camera, 0x35c) & 4)) return RONMODBASE_LOCAL_MAP_VIEW_BUSY;

    const auto current_x = read<float>(camera, 0x304);
    const auto current_y = read<float>(camera, 0x308);
    const auto offset_x = midpoint(pass->map, 0x10d0) - current_x;
    const auto offset_y = midpoint(pass->map, 0x10d8) - current_y;
    constexpr std::uint8_t native_setter[]{0x55,0x8b,0xec,0x66,0x0f,0x6e,0x55,0x08};
    if (!(std::abs(offset_x) <= max_recent_offset && std::abs(offset_y) <= max_recent_offset) ||
        std::memcmp(reinterpret_cast<const void*>(pass->image + set_location_rva), native_setter, sizeof(native_setter)))
        return RONMODBASE_LOCAL_MAP_VIEW_UNAVAILABLE;

    pass->accepted = true;
    set_center(pass->image, camera, x, y, offset_x, offset_y, current_x, current_y);
    return RONMODBASE_LOCAL_MAP_VIEW_OK;
}

std::uint32_t read_local_fog(std::uint64_t revision, const RONModBaseFogRectV1* rect,
                             std::uint8_t* levels, std::uint32_t capacity) noexcept {
    if (!rect || !levels) return RONMODBASE_LOCAL_MAP_VIEW_INVALID_TARGET;
    const auto request = *rect;
    const auto count = static_cast<std::uint64_t>(request.width) * request.height;
    if (!count || count > capacity || count > RONMODBASE_LOCAL_FOG_MAX_SAMPLES_V1)
        return RONMODBASE_LOCAL_MAP_VIEW_INVALID_TARGET;

    const auto* pass = focus_pass;
    RONModBaseLocalMapViewV1 view{};
    std::uintptr_t camera{};
    if (!pass || !read_view(*pass, view, camera) || revision != view.world_revision)
        return RONMODBASE_LOCAL_MAP_VIEW_UNAVAILABLE;
    const auto image = pass->image;
    const auto world = read(image + world_rva);
    const auto width = static_cast<std::uint32_t>(view.width_cells) * 2;
    const auto height = static_cast<std::uint32_t>(view.height_cells) * 2;
    if (request.x >= width || request.y >= height || request.width > width - request.x ||
        request.height > height - request.y) return RONMODBASE_LOCAL_MAP_VIEW_INVALID_TARGET;

    if (read(image + game_const_rva) != pass->local.game || !read(image + leaders_const_rva) ||
        read<std::uint32_t>(world, 0x0c) != width || read<std::uint32_t>(world, 0x10) != height ||
        read<std::uint32_t>(world, 0x14) != static_cast<std::uint64_t>(width) * height ||
        !read(world, 0x134) || !read(world, 0x15c) || !read(world, 0x160))
        return RONMODBASE_LOCAL_MAP_VIEW_UNAVAILABLE;

    using VisibilityCheck = int (__thiscall *)(std::uintptr_t, const int*, const int*, int);
    constexpr std::uintptr_t is_seen_rva = 0x2b55c0;
    constexpr std::uintptr_t was_really_seen_rva = 0x2b54f0;
    constexpr std::uintptr_t was_seen_rva = 0x2b53f0;
    constexpr std::uint8_t seen_entry[]{0x55,0x8b,0xec,0x8b,0x55,0x10,0x57,0x8b,0xf9};
    constexpr std::uint8_t explored_entry[]{0x55,0x8b,0xec,0x8b,0x55,0x10,0x56,0x8b,0xf1};
    constexpr std::uint8_t territory_entry[]{0x55,0x8b,0xec,0x51,0x8b,0x55,0x10,0x53,0x8b,0xd9};
    if (std::memcmp(reinterpret_cast<const void*>(image + is_seen_rva), seen_entry, sizeof(seen_entry)) ||
        std::memcmp(reinterpret_cast<const void*>(image + was_really_seen_rva), explored_entry, sizeof(explored_entry)) ||
        std::memcmp(reinterpret_cast<const void*>(image + was_seen_rva), territory_entry, sizeof(territory_entry)))
        return RONMODBASE_LOCAL_MAP_VIEW_UNAVAILABLE;

    const auto is_seen = reinterpret_cast<VisibilityCheck>(image + is_seen_rva);
    const auto was_really_seen = reinterpret_cast<VisibilityCheck>(image + was_really_seen_rva);
    const auto was_seen = reinterpret_cast<VisibilityCheck>(image + was_seen_rva);
    const auto player = pass->local.owner;
    const auto right = static_cast<int>(request.x + request.width);
    const auto bottom = static_cast<int>(request.y + request.height);
    for (auto y = static_cast<int>(request.y); y < bottom; ++y) {
        for (auto x = static_cast<int>(request.x); x < right; ++x) {
            if (is_seen(world, &x, &y, player)) *levels++ = RONMODBASE_LOCAL_FOG_VISIBLE;
            else if (was_really_seen(world, &x, &y, player)) *levels++ = RONMODBASE_LOCAL_FOG_EXPLORED;
            else if (was_seen(world, &x, &y, player)) *levels++ = RONMODBASE_LOCAL_FOG_TERRITORY;
            else *levels++ = RONMODBASE_LOCAL_FOG_UNKNOWN;
        }
    }
    return RONMODBASE_LOCAL_MAP_VIEW_OK;
}

std::uint32_t read_local_terrain(std::uint64_t revision, const RONModBaseMapRectV1* rect,
                                 RONModBaseLocalMapCellV1* cells, std::uint32_t capacity) noexcept {
    if (!rect || !cells) return RONMODBASE_LOCAL_MAP_VIEW_INVALID_TARGET;
    const auto request = *rect;
    const auto count = static_cast<std::uint64_t>(request.width) * request.height;
    if (!count || count > capacity || count > RONMODBASE_LOCAL_TERRAIN_MAX_CELLS_V1)
        return RONMODBASE_LOCAL_MAP_VIEW_INVALID_TARGET;

    RONModBaseLocalMapViewV1 view{};
    if (read_local_view(&view, sizeof(view)) != RONMODBASE_LOCAL_MAP_VIEW_OK || revision != view.world_revision)
        return RONMODBASE_LOCAL_MAP_VIEW_UNAVAILABLE;
    const auto width = static_cast<std::uint32_t>(view.width_cells);
    const auto height = static_cast<std::uint32_t>(view.height_cells);
    if (request.x >= width || request.y >= height || request.width > width - request.x ||
        request.height > height - request.y) return RONMODBASE_LOCAL_MAP_VIEW_INVALID_TARGET;

    const auto image = focus_pass->image;
    const auto world = read(image + world_rva);
    const auto terrain = read(world, 0x134);
    const auto leaders = read(image + leaders_const_rva);
    constexpr std::uint8_t visibility_entry[]{0x55,0x8b,0xec,0x56,0x8b,0x75,0x08,0x57,0x8b,0xf9};
    constexpr std::uint8_t color_entry[]{0x55,0x8b,0xec,0xa1};
    const auto world_cells = static_cast<std::uint64_t>(width) * height;
    if (!terrain || !leaders || world_cells > std::numeric_limits<std::uintptr_t>::max() / native_world_cell_size ||
        read<std::uint32_t>(world, 8) != world_cells ||
        std::memcmp(reinterpret_cast<const void*>(image + can_see_borders_rva), visibility_entry, sizeof(visibility_entry)) ||
        std::memcmp(reinterpret_cast<const void*>(image + border_color_rva), color_entry, sizeof(color_entry)))
        return RONMODBASE_LOCAL_MAP_VIEW_UNAVAILABLE;

    const RONModBaseFogRectV1 fog_rect{request.x * 2, request.y * 2, request.width * 2, request.height * 2};
    std::array<std::uint8_t, RONMODBASE_LOCAL_FOG_MAX_SAMPLES_V1> fog;
    const auto fog_result = read_local_fog(revision, &fog_rect, fog.data(), static_cast<std::uint32_t>(fog.size()));
    if (fog_result != RONMODBASE_LOCAL_MAP_VIEW_OK) return fog_result;

    using VisibilityCheck = int (__thiscall *)(std::uintptr_t, int, int);
    using BorderColor = void* (__thiscall *)(std::uintptr_t, void*);
    const auto can_see = reinterpret_cast<VisibilityCheck>(image + can_see_borders_rva);
    const auto get_color = reinterpret_cast<BorderColor>(image + border_color_rva);
    const auto local_leader = leaders + focus_pass->local.owner * native_leader_size;
    std::array<bool, 8> owner_checked{};
    std::array<bool, 8> owner_visible{};
    std::array<std::uint32_t, 8> colors{};
    for (std::uint32_t y = 0; y < request.height; ++y) {
        for (std::uint32_t x = 0; x < request.width; ++x) {
            const auto upper = (y * fog_rect.width + x) * 2;
            const auto lower = upper + fog_rect.width;
            const auto visibility = (std::max)({fog[upper], fog[upper + 1], fog[lower], fog[lower + 1]});
            auto& cell = *cells++;
            cell = {0, RONMODBASE_MAP_GROUND_UNKNOWN, visibility, -1, 0};
            if (visibility == RONMODBASE_LOCAL_FOG_UNKNOWN) continue;

            const auto site = terrain + ((request.y + y) * width + request.x + x) * native_world_cell_size;
            const auto flags = read<std::uint16_t>(site);
            const auto land = read<std::int8_t>(site, 2);
            if (flags & 0x10) cell.ground = RONMODBASE_MAP_GROUND_MOUNTAIN;
            else if (land == 2) cell.ground = static_cast<std::uint8_t>(
                flags & 0x100 ? RONMODBASE_MAP_GROUND_COASTAL_OCEAN : RONMODBASE_MAP_GROUND_OCEAN);
            else if (land == 1) cell.ground = RONMODBASE_MAP_GROUND_SHALLOW;
            else if ((flags & 0x20) && visibility == RONMODBASE_LOCAL_FOG_VISIBLE) cell.ground = RONMODBASE_MAP_GROUND_FOREST;
            else cell.ground = RONMODBASE_MAP_GROUND_PLAINS;

            const auto owner = read<std::uint8_t>(site, 0x0f);
            if (owner >= owner_checked.size()) continue;
            if (!owner_checked[owner]) {
                owner_checked[owner] = true;
                const auto color_index = read<std::uint8_t>(leaders + owner * native_leader_size, 0x6928);
                if (color_index < native_team_color_count && can_see(local_leader, owner, 1)) {
                    alignas(std::uint32_t) std::array<std::uint8_t, 12> color{};
                    get_color(image + team_colors_rva + color_index * native_team_color_size, color.data());
                    colors[owner] = read<std::uint32_t>(reinterpret_cast<std::uintptr_t>(color.data())) & 0xffffff;
                    owner_visible[owner] = true;
                }
            }
            if (owner_visible[owner]) {
                cell.border_owner = static_cast<std::int8_t>(owner);
                cell.border_rgb = colors[owner];
            }
        }
    }
    return RONMODBASE_LOCAL_MAP_VIEW_OK;
}

Dispatch::~Dispatch() {
    auto* current = this;
    active.compare_exchange_strong(current, nullptr, std::memory_order_release, std::memory_order_relaxed);
}

void Dispatch::attach(std::uintptr_t base, bool center) noexcept {
    image_ = base;
    center_ = center;
    active.store(this, std::memory_order_release);
}

void Dispatch::apply(safetyhook::Context& context) const noexcept {
    if (!context.ecx) return;
    if (!listeners_.empty()) {
        const auto local = command_outbox::local_session(image_);
        if (local.game && object_lifetimes::on_world_thread(reinterpret_cast<const void*>(local.game))) {
            const RONModBaseLocalHudTickV1 event{sizeof(event), read<std::int32_t>(local.game, 0x844)};
            FocusPass focus{image_, context.ecx, local, object_lifetimes::live_state().revision()};
            for (const auto& listener : listeners_) {
                const char* message{};
                try {
                    const LocalSelectionScope selection{image_};
                    const FocusScope camera_focus{focus};
                    message = listener.tick(listener.context, &event);
                } catch (...) {}
                if (command_outbox::local_session(image_) != local) return;
                if (message) show_local_game_message(image_, message);
            }
        }
    }
    if (center_) center_view(image_, context);
}

std::array<HookRequest, 1> Dispatch::plans() {
    return {{
        {"local_map_render", 0x191c08, {0xe8,0x93,0x0f,0x34,0}, HookKind::mid_hook,
         reinterpret_cast<void*>(render), nullptr, "local_map_render", "ronmodbase"},
    }};
}
}
