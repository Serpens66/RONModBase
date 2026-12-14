#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/minimap_zoom.hpp"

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

    bool clip_blip(int x, int y) {
        std::array<int, 10> stack{0, x, y};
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
        require(manager.remove("shared minimap zoom"), "Minimap zoom rollback failed");
        require_guards(plans, image.get());
        fixture.wheel(120, true);
        require(manager.remove("minimap zoom fixture") && manager.count() == 0, "Minimap zoom probe rollback failed");
        std::cout << "PASS mapped minimap zoom wheel, redraw, focus, UVs, blips, reinit and rollback\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
