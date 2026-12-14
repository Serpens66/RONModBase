#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/minimap_zoom.hpp"
#include "game/ee2024/minimap_blip_filter.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
constexpr unsigned wheel_slot = 0x754b54;
constexpr unsigned stock_wheel_rva = 0x1c360;
constexpr unsigned camera_hook = 0x4c842a;
constexpr unsigned camera_resume = 0x4c842f;
constexpr unsigned init_hook = 0x4d35f2;
constexpr unsigned background_hook = 0x4cb87b;
constexpr unsigned fog_hook = 0x4cc446;
constexpr unsigned borders_hook = 0x4cc6b1;
constexpr unsigned blip_hook = 0x4ce500;
constexpr unsigned current_map_rva = 0xa399ac;
constexpr unsigned active_camera_rva = 0xa335a8;
constexpr unsigned world_rva = 0x8061d0;
constexpr unsigned main_camera_rva = 0x806200;
constexpr unsigned scene_rva = 0x80620c;
constexpr unsigned camera_offset = 0x808;
constexpr unsigned scene_dirty = 0x22e;
constexpr int world_width = 128 * 768;
constexpr int world_height = 64 * 768;

using Plans = std::array<rf::HookRequest, 7>;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class T>
void put(void* address, unsigned offset, T value) {
    std::memcpy(static_cast<std::uint8_t*>(address) + offset, &value, sizeof(value));
}

template<class T>
T read(const void* address, unsigned offset = 0) {
    T value{};
    std::memcpy(&value, static_cast<const std::uint8_t*>(address) + offset, sizeof(value));
    return value;
}

template<class T>
void write_mapped(std::uint8_t* image, unsigned rva, T value) {
    auto* address = image + rva;
    DWORD protection{};
    require(VirtualProtect(address, sizeof(value), PAGE_EXECUTE_WRITECOPY, &protection) != FALSE,
            "Could not make a private fixture page writable");
    put(address, 0, value);
    DWORD previous{};
    require(VirtualProtect(address, sizeof(value), protection, &previous) &&
            FlushInstructionCache(GetCurrentProcess(), address, sizeof(value)),
            "Could not publish private fixture bytes");
}

const rf::HookRequest& site(const Plans& plans, unsigned rva) {
    const auto found = std::find_if(plans.begin(), plans.end(), [rva](const auto& plan) { return plan.rva == rva; });
    require(found != plans.end(), "Expected native minimap zoom site is absent");
    return *found;
}

void require_guards(const Plans& plans, const std::uint8_t* image) {
    for (const auto& plan : plans)
        require(std::equal(plan.expected.begin(), plan.expected.end(), image + plan.rva),
                "Minimap zoom guard or rolled-back instruction differs from native bytes");
}

struct WheelObservation {
    void* map{};
    int delta{}, x{}, y{};
    unsigned calls{};
};

WheelObservation wheel_observation;

void __stdcall observe_native_wheel(void* map, int delta, int x, int y) {
    wheel_observation = {map, delta, x, y, wheel_observation.calls + 1};
}

int __fastcall window_width(void*, void*) { return 200; }
int __fastcall window_height(void*, void*) { return 100; }

struct Pose {
    float x{}, y{}, distance{};
    std::uint8_t valid{};
    friend bool operator==(const Pose&, const Pose&) = default;
};

Pose transform_input;
unsigned transforms;
unsigned redraw_resumes;

void __fastcall update_transform(void* camera, void*) {
    transform_input = {read<float>(camera, 0x304), read<float>(camera, 0x308),
                       read<float>(camera, 0x2f0), read<std::uint8_t>(camera, 0xb1)};
    put(camera, 0xb1, std::uint8_t{1});
    ++transforms;
}

__declspec(naked) void return_void() { __asm ret }

void stop_redraw(safetyhook::Context& context) {
    if (context.eax == read<std::uintptr_t>(reinterpret_cast<void*>(context.edi))) ++redraw_resumes;
    context.eip = reinterpret_cast<std::uintptr_t>(return_void);
}

__declspec(naked) void __cdecl redraw_slice(void*, void*, void*, void*) {
    __asm {
        push edi
        mov edi, [esp+12]
        mov ecx, [esp+16]
        mov eax, [esp+20]
        call dword ptr [esp+8]
        pop edi
        ret
    }
}

struct Vertex {
    float x, y, z, w;
};

using TexCoords = std::array<float, 12>;

class Fixture {
public:
    Fixture(std::uint8_t* image, const Plans& plans) : image_(image), plans_(plans) {
        map_vtable_[0x16c / 4] = reinterpret_cast<std::uintptr_t>(observe_native_wheel);
        map_vtable_[0xd4 / 4] = reinterpret_cast<std::uintptr_t>(window_width);
        map_vtable_[0xd8 / 4] = reinterpret_cast<std::uintptr_t>(window_height);
        camera_vtable_[2] = reinterpret_cast<std::uintptr_t>(update_transform);
        put(map_.data(), 0, map_vtable_.data());
        put(camera(), 0, camera_vtable_.data());
        put(camera(), 0x280, 1);
        put(camera(), 0x294, 3u);
        put(camera(), 0x320 + 3 * sizeof(float), 80.f);
        put(camera(), 0x2f0, 80.f);
        // The RenderWindow starts at zero until native setup queries its attached Window.
        put(map_.data(), 0x184, map_.data());
        put(map_.data(), 0xba0, 4);
        put(map_.data(), 0xba4, 4);
        put(map_.data(), 0xbac, vertices_.data());
        put(map_.data(), 0xbe0, 6);
        put(map_.data(), 0xbe4, 6);
        put(map_.data(), 0xbec, tex_.data());
        put(world_.data(), 0, world_width / 768);
        put(world_.data(), 4, world_height / 768);
        set_focus(60000.f, 18000.f, {61000, 63000, 18000, 20000});
        write_mapped(image_, world_rva, world_.data());
        write_mapped(image_, scene_rva, scene_.data());
        write_mapped(image_, main_camera_rva, main_camera_.data());
        write_mapped(image_, active_camera_rva, camera());
        write_mapped(image_, current_map_rva, map_.data());
    }

    void wheel(int delta, bool fallback) {
        wheel_observation = {};
        using Wheel = void (__thiscall *)(void*, int, int, int);
        reinterpret_cast<Wheel>(read<std::uintptr_t>(image_ + wheel_slot))(map_.data(), delta, 37, 61);
        require(wheel_observation.calls == static_cast<unsigned>(fallback), "Minimap wheel selected the wrong route");
        if (fallback) {
            require(wheel_observation.map == map_.data() && wheel_observation.delta == delta &&
                    wheel_observation.x == 37 && wheel_observation.y == 61,
                    "Minimap wheel fallback did not preserve the native vslot arguments");
        }
    }

    void set_focus(float x, float y, std::array<int, 4> box) {
        put(main_camera_.data(), 0x304, x);
        put(main_camera_.data(), 0x308, y);
        put(map_.data(), 0x10d0, box);
    }

    void set_drag(bool active) { put(map_.data(), 0x1320, static_cast<int>(active)); }
    void set_parallel(bool active) { put(camera(), 0x280, static_cast<int>(active)); }

    void redraw(Pose expected, bool dirty) {
        // Both stock center writes occur immediately before this native slice.
        put(camera(), 0x304, world_width * 0.5f);
        put(camera(), 0x308, world_height * 0.5f);
        put(camera(), 0xb1, std::uint8_t{1});
        put(camera(), 0x28c, 0);
        put(scene_.data(), scene_dirty, std::uint8_t{0});
        transforms = 0;
        redraw_resumes = 0;
        redraw_slice(image_ + camera_hook, map_.data(), camera(), camera_vtable_.data());
        require(transforms == 1 && redraw_resumes == 1 && transform_input == expected,
                "Native redraw received an unexpected pose, transform validity or continuation");
        require(read<int>(camera(), 0x28c) == static_cast<int>(!expected.valid),
                "Zoom did not update the native camera changed flag with transform invalidation");
        require(read<std::uint8_t>(scene_.data(), scene_dirty) == static_cast<unsigned>(dirty),
                "Native scene blips were marked dirty at the wrong transition");
    }

    void reinit() {
        safetyhook::Context context{};
        context.ebx = reinterpret_cast<std::uintptr_t>(map_.data());
        context.ecx = context.ebx;
        invoke(init_hook, context);
        // The following native init call rebuilds the stock camera fields.
        put(camera(), 0x2f0, 80.f);
        put(camera(), 0x304, world_width * 0.5f);
        put(camera(), 0x308, world_height * 0.5f);
    }

    bool clip_blip(int x, int y, int shape = 0, int layer = 0, std::uint32_t outline = 0) {
        std::array<std::uint32_t, 10> stack{0, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y),
            outline, 0, 0, 0, static_cast<std::uint32_t>(shape), static_cast<std::uint32_t>(layer)};
        safetyhook::Context context{};
        context.eip = reinterpret_cast<std::uintptr_t>(image_ + blip_hook);
        context.ecx = reinterpret_cast<std::uintptr_t>(map_.data());
        context.esp = reinterpret_cast<std::uintptr_t>(stack.data());
        const auto original_eip = context.eip;
        invoke(blip_hook, context);
        require(context.esp == reinterpret_cast<std::uintptr_t>(stack.data()), "Blip hook modified the caller stack");
        const bool skipped = context.eip != original_eip;
        if (skipped) {
            require(read<std::array<std::uint8_t, 3>>(reinterpret_cast<void*>(context.eip)) ==
                        std::array<std::uint8_t, 3>{0xc2, 0x24, 0x00},
                    "Filtered blip did not preserve the native callee stack cleanup");
        }
        return skipped;
    }

    void set_blip_vertices(unsigned layer, unsigned vertices) {
        put(map_.data(), 0xbfc + layer * 0x1c, vertices);
    }

    TexCoords uv(unsigned rva, float umax, float vmax) {
        tex_ = {0, 0, umax, 0, umax, vmax, 0, 0, umax, vmax, 0, vmax};
        safetyhook::Context context{};
        context.edi = reinterpret_cast<std::uintptr_t>(map_.data());
        context.esi = context.edi;
        invoke(rva, context);
        return tex_;
    }

    void set_projection(float x, float y, unsigned zoom) {
        std::array<float, 16> matrix{};
        matrix[0] = 2.f * zoom / world_width;
        matrix[5] = -2.f * zoom / world_height;
        matrix[12] = -x * matrix[0];
        matrix[13] = -y * matrix[5];
        matrix[15] = 1.f;
        put(camera(), 0x240, matrix);
    }

private:
    std::uint8_t* camera() { return map_.data() + camera_offset; }

    void invoke(unsigned rva, safetyhook::Context& context) {
        using Callback = void (*)(safetyhook::Context&);
        reinterpret_cast<Callback>(site(plans_, rva).destination)(context);
    }

    std::uint8_t* image_;
    const Plans& plans_;
    std::array<std::uintptr_t, 0x16c / 4 + 1> map_vtable_{};
    std::array<std::uintptr_t, 3> camera_vtable_{};
    alignas(4) std::array<std::uint8_t, 0x1330> map_{};
    alignas(4) std::array<std::uint8_t, 0x370> main_camera_{};
    alignas(4) std::array<std::uint8_t, 8> world_{};
    alignas(4) std::array<std::uint8_t, 0x230> scene_{};
    std::array<Vertex, 4> vertices_{{{0, 0, 0, 1}, {200, 0, 0, 1}, {200, 100, 0, 1}, {0, 100, 0, 1}}};
    TexCoords tex_{};
};

void verify_uv(TexCoords actual, TexCoords expected) {
    require(std::equal(actual.begin(), actual.end(), expected.begin(), [](float a, float b) {
                return std::abs(a - b) <= 0.00001f;
            }), "Minimap UVs did not retain the layer's extents or the correct projected point");
}

void verify_cases(Fixture& fixture) {
    const Pose stock{world_width * 0.5f, world_height * 0.5f, 80.f, 1};
    fixture.wheel(120, true);
    fixture.redraw(stock, false);
    fixture.wheel(0, true);
    fixture.wheel(960, false);
    fixture.redraw({62000, 19000, 40.f, 0}, true);
    fixture.redraw({62000, 19000, 40.f, 0}, false);

    require(!fixture.clip_blip(62000, 19000) && fixture.clip_blip(10000, 19000) &&
            fixture.clip_blip(62000, 36000), "Zoomed blips did not use independent rectangular visibility axes");
    fixture.set_projection(62000, 19000, 2);
    const float u0 = 62000.f / world_width - 0.25f;
    const float u1 = u0 + 0.5f;
    const float v0 = 19000.f / world_height - 0.25f;
    const float v1 = v0 + 0.5f;
    verify_uv(fixture.uv(background_hook, 1, 1), {u0, v0, u1, v0, u1, v1, u0, v0, u1, v1, u0, v1});
    verify_uv(fixture.uv(fog_hook, 0.75f, 0.5f),
              {u0*.75f, v0*.5f, u1*.75f, v0*.5f, u1*.75f, v1*.5f, u0*.75f, v0*.5f, u1*.75f, v1*.5f, u0*.75f, v1*.5f});
    verify_uv(fixture.uv(borders_hook, 0.5f, 0.875f),
              {u0*.5f, v0*.875f, u1*.5f, v0*.875f, u1*.5f, v1*.875f, u0*.5f, v0*.875f, u1*.5f, v1*.875f, u0*.5f, v1*.875f});

    fixture.set_drag(true);
    fixture.set_focus(29000.f, 34000.f, {28000, 30000, 33000, 35000});
    fixture.redraw({62000, 19000, 40.f, 0}, false);
    fixture.set_drag(false);
    fixture.redraw({29000, 34000, 40.f, 0}, true);
    fixture.set_focus(95000.f, 2000.f, {30000, 32000, 33000, 35000});
    fixture.redraw({73728, 12288, 40.f, 0}, true);
    fixture.wheel(120, false);
    fixture.redraw({86016, 6144, 20.f, 0}, true);
    fixture.wheel(120, false);
    fixture.redraw({86016, 6144, 20.f, 0}, false);
    fixture.wheel(-120, false);
    fixture.redraw({73728, 12288, 40.f, 0}, true);
    fixture.wheel(-120, false);
    fixture.redraw({stock.x, stock.y, 80.f, 0}, true);
    fixture.redraw(stock, false);
    require(!fixture.clip_blip(10000, 19000), "Stock-size minimap filtered a blip");
    verify_uv(fixture.uv(fog_hook, 0.75f, 0.5f), {0, 0, .75f, 0, .75f, .5f, 0, 0, .75f, .5f, 0, .5f});

    fixture.wheel(120, false);
    fixture.redraw({73728, 12288, 40.f, 0}, true);
    fixture.set_parallel(false);
    fixture.redraw({stock.x, stock.y, 80.f, 0}, true);
    fixture.wheel(120, true);
    fixture.set_parallel(true);
    fixture.redraw({73728, 12288, 40.f, 0}, true);
    fixture.reinit();
    fixture.wheel(120, true);
    fixture.redraw(stock, false);
    require(!fixture.clip_blip(10000, 19000), "Same-address WorldMap reinit retained the old zoom");
}

struct MarkerObserver {
    unsigned calls{};
    bool hide{};
    RONModBaseMinimapBlipV1 event{};
};

unsigned native_marker_calls;

std::uint32_t __stdcall observe_marker(void* context, const RONModBaseMinimapBlipV1* event) {
    auto& observer = *static_cast<MarkerObserver*>(context);
    ++observer.calls;
    observer.event = *event;
    return observer.hide;
}

void __fastcall inspect_native_marker(void*, void*, int x, int y, int, int, int, int, int shape, int layer, float z) {
    if (x == 500 && y == -700 && shape == 6 && layer == 3 && z == 1.f) ++native_marker_calls;
}

void probe_marker_entry(safetyhook::Context& context) {
    context.eip = reinterpret_cast<std::uintptr_t>(inspect_native_marker);
}

__declspec(naked) void finish_marker_slice() {
    __asm {
        pop esi
        ret
    }
}

void probe_marker_return(safetyhook::Context& context) {
    context.eip = reinterpret_cast<std::uintptr_t>(finish_marker_slice);
}

__declspec(naked) void __cdecl marker_slice(void*, void*) {
    __asm {
        push esi
        mov eax, [esp+8]
        mov esi, [esp+12]
        mov ecx, esi
        push 0x3f800000
        push 3
        push 6
        push 2
        push 2
        push 0
        push 0
        push -700
        push 500
        jmp eax
    }
}

struct OverlayObserver {
    int direction{};
    unsigned count{};
    bool pass{};
};

unsigned native_button_calls;
unsigned feedback_calls;
void* feedback_receiver;
int feedback_category;

int __fastcall inspect_feedback(void* sound, void*, int category) {
    ++feedback_calls;
    feedback_receiver = sound;
    feedback_category = category;
    return 0;
}

void probe_feedback(safetyhook::Context& context) {
    context.eip = reinterpret_cast<std::uintptr_t>(inspect_feedback);
}

const char* __stdcall observe_overlay_click(void* context, int direction) {
    auto& observer = *static_cast<OverlayObserver*>(context);
    observer.direction = direction;
    ++observer.count;
    return observer.pass ? nullptr : "";
}

void __fastcall inspect_native_button(void*, void*, void*) { ++native_button_calls; }

void probe_native_button(safetyhook::Context& context) {
    context.eip = reinterpret_cast<std::uintptr_t>(inspect_native_button);
}

void verify_overlay_controls(rf::HookManager& manager, std::uint8_t* image) {
    using namespace rf::minimap_blip_filter;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto plans = Dispatch::button_plans(base);
    // Rebase the copied vslots explicitly. SEC_IMAGE can have a different live module delta.
    for (const auto& plan : plans) write_mapped(image, plan.rva, read<std::uintptr_t>(plan.expected.data()));
    const std::array<rf::HookRequest, 3> probes{{
        {"observe minimap feedback", 0x57f770, {0x55, 0x8b, 0xec, 0x8b, 0x45, 0x08},
         rf::HookKind::mid_hook, reinterpret_cast<void*>(probe_feedback)},
        {"observe stock left click", 0x415390, {0x55, 0x8b, 0xec, 0x56, 0x8b, 0x75, 0x08},
         rf::HookKind::mid_hook, reinterpret_cast<void*>(probe_native_button)},
        {"observe stock right click", 0x1d760, {0x55, 0x8b, 0xec, 0x8b, 0xc1},
         rf::HookKind::mid_hook, reinterpret_cast<void*>(probe_native_button)},
    }};

    Dispatch dispatch;
    OverlayObserver observer;
    constexpr wchar_t name[] = L"overlay";
    const RONModBaseMinimapControlV1 control{sizeof(control), name, 7, &observer, observe_overlay_click, nullptr};
    dispatch.add_button(name, control, "overlay-fixture");
    require(dispatch.button_owner(name) && *dispatch.button_owner(name) == "overlay-fixture",
            "The accepted button owner was lost");
    dispatch.attach(base);
    manager.install_additional("minimap stock probes", probes);
    manager.install_additional("minimap control fixture", plans);

    std::array<std::uint8_t, 0x78> button{};
    std::array<std::uint8_t, 0x230> scene{};
    std::uint32_t pane{};
    put(button.data(), 0x0c, -1);
    put(button.data(), 0x10, name);
    put(button.data(), 0x18, std::uint16_t{7});
    put(button.data(), 0x1a, std::uint8_t{1});
    put(button.data(), 0x74, &pane);
    const auto original_scene = read<std::uintptr_t>(image + scene_rva);
    write_mapped(image, scene_rva, scene.data());
    using Native = void(__thiscall*)(void*, void*);
    const auto left = read<Native>(image + plans[0].rva);
    const auto right = read<Native>(image + plans[1].rva);
    left(&pane, button.data());
    require(observer.count == 1 && observer.direction == 1 && scene[scene_dirty] == 1 && !native_button_calls &&
            feedback_calls == 1 && feedback_category == 0x25 && feedback_receiver == image + 0xab1b20,
            "The named left click must refresh marker buffers and request the stock feedback sound");
    scene[scene_dirty] = 0;
    right(&pane, button.data());
    require(observer.count == 2 && observer.direction == -1 && scene[scene_dirty] == 1 && !native_button_calls &&
            feedback_calls == 1,
            "The named right click must cycle backwards and consume the original action");

    scene[scene_dirty] = 0;
    observer.pass = true;
    right(&pane, button.data());
    observer.pass = false;
    put(button.data(), 0x10, L"Overlay");
    left(&pane, button.data());
    put(button.data(), 0x10, name);
    put(button.data(), 0x0c, 97);
    left(&pane, button.data());
    put(button.data(), 0x0c, -1);
    put(button.data(), 0x74, static_cast<void*>(nullptr));
    right(&pane, button.data());
    require(observer.count == 3 && native_button_calls == 4 && !scene[scene_dirty] && feedback_calls == 1,
            "Pass, other button names, stock IDs and another parent must follow native dispatch");

    write_mapped(image, scene_rva, original_scene);
    require(manager.recheck() == 0 && manager.remove("minimap control fixture") && manager.remove("minimap stock probes"),
            "The click slots and probes must roll back together");
}

void* stock_mouse_window{};
void* floating_test_window{};
int* mouse_nonclient_flag{};
int floating_tests{};
int floating_parent_x{}, floating_parent_y{};

void* __cdecl stock_mouse_probe(int* x, int* y, int) {
    *x -= 10;
    *y -= 20;
    return stock_mouse_window;
}

void* __cdecl floating_hit_probe(void* button, int* x, int* y) {
    ++floating_tests;
    floating_parent_x = *x;
    floating_parent_y = *y;
    *x = 5;
    *y = 7;
    // The native recurse may update this even on a failed button hit.
    if (button != floating_test_window) *mouse_nonclient_flag = 1;
    return button == floating_test_window ? button : nullptr;
}

void probe_stock_mouse(safetyhook::Context& context) {
    context.eip = reinterpret_cast<std::uintptr_t>(stock_mouse_probe);
}

void probe_floating_hit(safetyhook::Context& context) {
    context.eip = reinterpret_cast<std::uintptr_t>(floating_hit_probe);
}

void verify_floating_buttons(rf::HookManager& manager, std::uint8_t* image) {
    using namespace rf::minimap_blip_filter;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    constexpr unsigned mouse_nonclient = 0xa333bc, console = 0x806210, mouse_capture = 0xa334f4;
    const std::array probes{
        rf::HookRequest{"mouse lookup fixture", 0x64ede0, {0x55,0x8b,0xec,0x83,0xec,8},
            rf::HookKind::mid_hook, reinterpret_cast<void*>(probe_stock_mouse)},
        rf::HookRequest{"floating recursive test fixture", 0x64f1e0, {0x55,0x8b,0xec,0x83,0xec,0x10},
            rf::HookKind::mid_hook, reinterpret_cast<void*>(probe_floating_hit)}
    };
    const auto plans = Dispatch::floating_button_plans(base);
    manager.install_additional("floating pointer fixture probes", probes);
    manager.install_additional("floating controls", plans);

    std::array<std::uint8_t, 0x136> pane{};
    std::array<std::uint8_t, 0x78> map{}, button{};
    std::uint32_t view{}, modal{};
    std::array<void*, 1> children{button.data()};
    put(pane.data(), 0, base + 0x73b058);
    put(pane.data(), 0x84, 1);
    put(pane.data(), 0x88, 1);
    put(pane.data(), 0x90, children.data());
    put(pane.data(), 0x126, std::int16_t{300});
    put(pane.data(), 0x12a, std::int16_t{400});
    put(map.data(), 0x74, pane.data());
    put(button.data(), 0, base + 0x722fe8);
    put(button.data(), 4, 0x20u);
    put(button.data(), 0x0c, -1);
    put(button.data(), 0x74, pane.data());
    put(button.data(), 0x10, L"floating");
    put(button.data(), 0x18, std::uint16_t{8});
    put(button.data(), 0x1a, std::uint8_t{1});
    const std::array globals{console, current_map_rva, mouse_capture, mouse_nonclient};
    std::array<std::uintptr_t, globals.size()> saved{};
    for (std::size_t i = 0; i < globals.size(); ++i) saved[i] = read<std::uintptr_t>(image + globals[i]);
    write_mapped(image, console, &view);
    write_mapped(image, current_map_rva, map.data());
    write_mapped(image, mouse_capture, static_cast<void*>(nullptr));
    write_mapped(image, mouse_nonclient, 0);
    mouse_nonclient_flag = reinterpret_cast<int*>(image + mouse_nonclient);

    Dispatch dispatch;
    OverlayObserver observer;
    constexpr wchar_t name[] = L"floating";
    const RONModBaseMinimapControlV1 control{sizeof(control), name, 8, &observer, observe_overlay_click, nullptr};
    dispatch.add_button(name, control, "fixture", true);
    dispatch.attach(base);
    using Pick = void*(__cdecl*)(int*, int*, int);
    const auto replacement = read<std::uint32_t>(plans[0].replacement.data(), 1);
    const auto route = reinterpret_cast<Pick>(base + plans[0].rva + 5 + replacement);
    stock_mouse_window = &view;
    floating_test_window = button.data();
    floating_tests = 0;
    int x = 420, y = 321;
    require(route(&x, &y, 0) == button.data() && x == 5 && y == 7 && floating_tests == 1 &&
            floating_parent_x == 120 && floating_parent_y == -79,
            "A floating child uses the original point converted to pane coordinates, outside the pane's bounds");
    stock_mouse_window = &modal;
    require(route(&x, &y, 1) == &modal && floating_tests == 1, "Preserve the stock modal window");
    stock_mouse_window = &view;
    write_mapped(image, mouse_capture, &view);
    require(route(&x, &y, 1) == &view && floating_tests == 1, "Preserve the active native mouse capture");
    write_mapped(image, mouse_capture, static_cast<void*>(nullptr));
    floating_test_window = nullptr;
    x = 420;
    y = 321;
    require(route(&x, &y, 0) == &view && x == 410 && y == 301 && floating_tests == 2 &&
            *mouse_nonclient_flag == 0, "A floating miss must preserve the native result and client state");
    dispatch.remove_button(name);
    dispatch.add_button(name, control, "fixture");
    require(route(&x, &y, 0) == &view && floating_tests == 2, "Only explicitly registered floating controls can take a world hit");

    require(manager.recheck() == 0 && manager.remove("floating controls") &&
            manager.remove("floating pointer fixture probes"), "Floating input hook rollback");
    for (std::size_t i = 0; i < globals.size(); ++i) write_mapped(image, globals[i], saved[i]);
}

void verify_category_filters(rf::HookManager& manager, std::uint8_t* image) {
    using namespace rf::minimap_blip_filter;
    constexpr auto unit_site = 0x4cd6b1;
    auto entry_probe = rf::minimap_zoom::blip_plan();
    entry_probe.destination = reinterpret_cast<void*>(probe_marker_entry);
    const std::array<rf::HookRequest, 2> probes{{std::move(entry_probe),
        {"observe marker continuation", unit_site + 5, {0x8b, 0x7d, 0xec, 0x8b, 0x4d, 0xe4},
            rf::HookKind::mid_hook, reinterpret_cast<void*>(probe_marker_return)}}};

    Dispatch dispatch;
    MarkerObserver first, second;
    dispatch.add({sizeof(RONModBaseMinimapBlipFilterV1), &first, observe_marker});
    dispatch.add({sizeof(RONModBaseMinimapBlipFilterV1), &second, observe_marker});
    dispatch.attach(reinterpret_cast<std::uintptr_t>(image));

    const auto plans = Dispatch::plans();
    manager.install_additional("marker fixture probes", probes);
    manager.install_additional("shared category filters", plans);

    std::array<std::uint8_t, 0x30> unit{};
    std::array<std::uint32_t, 2> type{0u, 0x142u};
    put(unit.data(), 0x18, type.data());
    put(unit.data(), 0x28, std::int16_t{33});
    marker_slice(image + unit_site, unit.data());
    require(native_marker_calls == 1 && first.calls == 1 && second.calls == 1 &&
            first.event.category == RONMODBASE_MINIMAP_BLIP_UNIT && first.event.unit_line_id == 0x142 &&
            first.event.has_passengers == 1 && first.event.layer == 3 && first.event.shape == 6 &&
            first.event.world_x == 500 && first.event.world_y == -700, "Unit event or original marker ABI differed");

    first.hide = true;
    put(unit.data(), 0x28, std::int16_t{-1});
    marker_slice(image + unit_site, unit.data());
    require(native_marker_calls == 1 && first.calls == 2 && second.calls == 1 && first.event.has_passengers == 0,
            "The first veto must resume with the native stack and stop later callbacks");

    first.hide = false;
    std::array<std::uint32_t, 9> stack{};
    for (std::size_t i = 1; i < plans.size(); ++i) {
        safetyhook::Context context{};
        context.ecx = 1;
        context.esi = 1;
        context.esp = reinterpret_cast<std::uintptr_t>(stack.data());
        using Callback = void (*)(safetyhook::Context&);
        reinterpret_cast<Callback>(plans[i].destination)(context);
        const std::uint32_t expected = i < 7 ? RONMODBASE_MINIMAP_BLIP_BUILDING : RONMODBASE_MINIMAP_BLIP_RESOURCE;
        require(second.event.category == expected && second.event.unit_line_id == -1 && !second.event.has_passengers,
                "Non-unit marker category or metadata was incorrect");
    }
    require(manager.recheck() == 0 && manager.remove("shared category filters") &&
            manager.remove("marker fixture probes"), "The category hooks and probes must roll back together");
    for (const auto& plan : plans)
        require(std::equal(plan.expected.begin(), plan.expected.end(), image + plan.rva),
                "A category call was not restored");
}

void verify_blip_budget(Fixture& fixture, rf::HookManager& manager, std::uint8_t* image) {
    constexpr std::uint32_t black = 0x112233;
    const auto original_black = read<std::uint32_t>(image + 0x88d260);
    write_mapped(image, 0x88d260, black);
    const auto scan = rf::minimap_zoom::raised_blip_scan_plans();
    const auto& competing = scan.back();
    const rf::HookRequest competing_claim{"competing minimap scan", competing.rva, competing.expected, rf::HookKind::guard};
    manager.install_additional("earlier minimap mod", std::span(&competing_claim, 1));
    bool refused{};
    try {
        manager.install_additional("minimap blip budget", scan);
    } catch (const std::exception&) {
        refused = true;
    }
    require(refused && manager.has_group("shared minimap zoom") && !manager.has_group("minimap blip budget") &&
            manager.recheck() == 0 && manager.remove("earlier minimap mod"),
            "A competing scan claim must refuse every raised cutoff while leaving zoom active");
    for (const auto& plan : scan)
        require(read<unsigned>(image + plan.rva + 6) == 5000, "A rejected budget changed a native scan limit");

    manager.install_additional("minimap blip budget", scan);
    const auto category_plans = rf::minimap_blip_filter::Dispatch::plans();
    manager.install_additional("compatible marker categories", category_plans);
    for (const auto& plan : scan)
        require(read<unsigned>(image + plan.rva + 6) == 60000, "All three native scans must use the raised limit");

    fixture.set_focus(60000.f, 18000.f, {61000, 63000, 18000, 20000});
    fixture.wheel(120, false);
    fixture.redraw({62000, 19000, 40.f, 0}, true);
    rf::minimap_zoom::set_blip_budget(reinterpret_cast<std::uintptr_t>(image), 48000);
    fixture.set_blip_vertices(3, 47992);
    require(!fixture.clip_blip(62000, 19000, 6, 3) && !fixture.clip_blip(62000, 19000, 0, 3, black),
            "An eight-vertex blip must fit at the exact layer boundary");
    fixture.set_blip_vertices(3, 47996);
    require(fixture.clip_blip(62000, 19000, 6, 3) && fixture.clip_blip(62000, 19000, 0, 3, black),
            "A second quad must not take the batch past its budget");
    require(!fixture.clip_blip(62000, 19000, 1, 3, black) && !fixture.clip_blip(62000, 19000, 0, 3),
            "A four-vertex blip must still fit");
    fixture.set_blip_vertices(3, 48000);
    require(fixture.clip_blip(62000, 19000, 1, 3) && !fixture.clip_blip(62000, 19000, 1, 4) &&
            fixture.clip_blip(10000, 19000, 1, 4),
            "Budget and zoom must share a hook while the five layer limits stay independent");
    fixture.wheel(-120, false);
    fixture.redraw({world_width * 0.5f, world_height * 0.5f, 80.f, 0}, true);
    require(fixture.clip_blip(62000, 19000, 1, 3), "The budget must also apply at stock zoom");

    rf::minimap_zoom::set_blip_budget(0, 0);
    require(manager.recheck() == 0 && manager.remove("compatible marker categories") &&
            manager.remove("minimap blip budget"), "Category hooks or blip scans did not roll back");
    for (const auto& plan : scan)
        require(read<unsigned>(image + plan.rva + 6) == 5000, "A stock scan limit was not restored");
    write_mapped(image, 0x88d260, original_black);
}

void verify_rejection(const Plans& plans, rf::HookManager& manager, std::uint8_t* image) {
    const auto& damaged = site(plans, borders_hook);
    write_mapped(image, damaged.rva, std::uint8_t{0x90});
    bool rejected{};
    try {
        manager.install_additional("shared minimap zoom", plans);
    } catch (const std::exception&) {
        rejected = true;
    }
    write_mapped(image, damaged.rva, damaged.expected.front());
    require(rejected && manager.count() == 1 && !manager.has_group("shared minimap zoom") && manager.recheck() == 0,
            "A foreign UV byte did not leave all seven minimap zoom sites uninstalled");
    require_guards(plans, image);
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
        const auto base = reinterpret_cast<std::uintptr_t>(image.get());
        // The preferred-base vslot can retain the system relocation delta of another mapping.
        write_mapped(image.get(), wheel_slot, base + stock_wheel_rva);
        const auto plans = rf::minimap_zoom::plans(base, 4);
        require_guards(plans, image.get());

        rf::HookManager manager(image.get(), identity.image_size);
        const std::array<rf::HookRequest, 1> probes{{
            {"observe native redraw resume", camera_resume, {0x8b,0xcf,0xff,0x90,0x30,0x04,0,0},
             rf::HookKind::mid_hook, reinterpret_cast<void*>(stop_redraw)},
        }};
        manager.install("minimap zoom fixture", probes);
        Fixture fixture(image.get(), plans);
        fixture.wheel(120, true);
        verify_rejection(plans, manager, image.get());
        manager.install_additional("shared minimap zoom", plans);
        require(manager.count() == 1 + plans.size() && manager.recheck() == 0, "Minimap zoom did not install intact");
        verify_cases(fixture);
        verify_blip_budget(fixture, manager, image.get());
        require(manager.remove("shared minimap zoom"), "Minimap zoom rollback failed");
        require_guards(plans, image.get());
        fixture.wheel(120, true);
        verify_category_filters(manager, image.get());
        verify_overlay_controls(manager, image.get());
        verify_floating_buttons(manager, image.get());
        require(manager.remove("minimap zoom fixture") && manager.count() == 0, "Minimap zoom probe rollback failed");
        std::cout << "PASS mapped minimap zoom wheel, redraw, focus, UVs, blips, reinit and rollback\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
