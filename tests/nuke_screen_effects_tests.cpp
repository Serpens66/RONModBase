#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/nuke_screen_effects.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>

namespace {
constexpr unsigned getter_rva = 0x52b409;
constexpr unsigned render_path = 0x52b41b;
constexpr unsigned world_effects_path = 0x52b64b;
constexpr unsigned visibility_body = 0x4642e6;
constexpr int flash = 27, suppressed = 31;

int visibility_calls, native_getter_calls, tile_x, tile_y, region_width, region_height;
int visible, post_effects;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class T>
void write_mapped(std::uint8_t* image, unsigned rva, T value) {
    DWORD old_protection{};
    auto* address = image + rva;
    require(VirtualProtect(address, sizeof value, PAGE_READWRITE, &old_protection), "Could not write mapped data");
    std::memcpy(address, &value, sizeof value);
    DWORD ignored{};
    require(VirtualProtect(address, sizeof value, old_protection, &ignored), "Could not restore data permission");
}

__declspec(naked) int invoke(std::uintptr_t, void*, float, float) {
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 32
        xor eax, eax
        mov [ebp - 12], eax
        mov [ebp - 16], eax
        mov dword ptr [ebp - 24], 31
        mov eax, [ebp + 16]
        mov [ebp - 8], eax
        mov eax, [ebp + 20]
        mov [ebp - 4], eax
        mov eax, 27
        movd xmm7, eax
        mov ecx, [ebp + 12]
        jmp dword ptr [ebp + 8]
    }
}

__declspec(naked) void stock_getter() {
    __asm {
        inc dword ptr [native_getter_calls]
        mov eax, [post_effects]
        ret
    }
}

__declspec(naked) void inspect_visibility() {
    __asm {
        inc dword ptr [visibility_calls]
        mov [tile_x], ecx
        mov [tile_y], edx
        mov eax, [ebp + 8]
        mov [region_width], eax
        mov eax, [ebp + 12]
        mov [region_height], eax
        pxor xmm7, xmm7
        mov eax, [visible]
        mov esp, ebp
        pop ebp
        ret
    }
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        require(argc == 2, "Expected the original Steam EE 2024 executable");
        const auto identity = rf::inspect_binary(argv[1]);
        require(rf::is_ee2024(identity), "Fixture executable identity rejected");
        const rf::Handle file(CreateFileW(argv[1], GENERIC_READ, FILE_SHARE_READ, nullptr,
                                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        require(static_cast<bool>(file), "Could not open fixture executable");
        const rf::Handle mapped(CreateFileMappingW(file.get(), nullptr, PAGE_READONLY | SEC_IMAGE, 0, 0, nullptr));
        require(static_cast<bool>(mapped), "Could not create fixture mapping");
        const auto unmap = [](std::uint8_t* pointer) { UnmapViewOfFile(pointer); };
        const std::unique_ptr<std::uint8_t, decltype(unmap)> image(
            static_cast<std::uint8_t*>(MapViewOfFile(mapped.get(), FILE_MAP_READ, 0, 0, 0)), unmap);
        require(static_cast<bool>(image), "Could not map fixture image");
        const auto base = reinterpret_cast<std::uintptr_t>(image.get());

        std::array<int, 2> world{120, 80};
        std::array<void*, 48> graphics_table{};
        graphics_table.back() = reinterpret_cast<void*>(stock_getter);
        auto* graphics = graphics_table.data();
        write_mapped(image.get(), 0x8061d0, world.data());
        write_mapped(image.get(), 0x806210, &graphics);
        write_mapped(image.get(), 0xa335a8, &graphics);

        // Return the carried XMM value instead of entering the renderer.
        const std::vector<std::uint8_t> finish{0x66,0x0f,0x7e,0xf8,0x8b,0xe5,0x5d,0xc3};
        std::vector<std::uint8_t> probe_jump{0xe9,0,0,0,0};
        const auto distance = reinterpret_cast<std::uintptr_t>(inspect_visibility) - (base + visibility_body + 5);
        std::memcpy(probe_jump.data() + 1, &distance, sizeof(std::uint32_t));
        const auto probe = [&](const char* name, unsigned rva, auto bytes) {
            return rf::HookRequest{name, rva, {image.get() + rva, image.get() + rva + bytes.size()},
                rf::HookKind::bytes, nullptr, nullptr, "fixture", "fixture", std::move(bytes)};
        };
        const std::array probes{probe("flash path", render_path, finish), probe("world effects continuation", world_effects_path, finish),
                                probe("frustum arguments", visibility_body, probe_jump)};
        rf::HookManager manager(image.get(), identity.image_size);
        manager.install("fixture probes", probes);
        const auto stock = rf::nuke_screen_effects::plans(base, false);
        const auto shared = rf::nuke_screen_effects::plans(base, true);
        manager.install_additional("stock policy", stock);
        post_effects = 1;
        require(invoke(base + getter_rva, &graphics, 768.0f, 1536.0f) == flash &&
            native_getter_calls == 1 && visibility_calls == 0, "Stock policy still uses the native getter");
        bool earlier_owner_preserved{};
        try { manager.validate(shared); }
        catch (const std::exception&) { earlier_owner_preserved = true; }
        require(earlier_owner_preserved && manager.recheck() == 0, "An earlier stock guard must block a physical override");
        require(manager.remove("stock policy"), "Could not remove stock policy guards");

        manager.install_additional("visible policy", shared);
        require(invoke(base + getter_rva, &graphics, 768.0f, 1536.0f) == suppressed &&
            native_getter_calls == 1 && visibility_calls == 1 && tile_x == -5 && tile_y == -4 &&
            region_width == 12 && region_height == 12, "Cull only the screen effects using correct native arguments");
        visible = 1;
        require(invoke(base + getter_rva, &graphics, 1535.99f, 0.0f) == flash &&
            native_getter_calls == 2 && visibility_calls == 2 && tile_x == -5 && tile_y == -6,
            "Visible blast keeps the original SSE state and getter and floors bounded input");
        post_effects = 0;
        require(invoke(base + getter_rva, &graphics, 1536.0f, 100.0f) == suppressed &&
            native_getter_calls == 3 && visibility_calls == 3 && tile_x == -4, "A null renderer still takes the native null path");
        post_effects = 1;
        require(invoke(base + getter_rva, &graphics, std::numeric_limits<float>::quiet_NaN(), 1536.0f) == flash &&
            invoke(base + getter_rva, &graphics, 120 * 768.0f, 1536.0f) == flash &&
            native_getter_calls == 5 && visibility_calls == 3, "Unsafe positions leave stock behavior available");
        constexpr auto visibility_rva = 0x4642e0;
        write_mapped(image.get(), visibility_rva, std::uint8_t{0xcc});
        require(invoke(base + getter_rva, &graphics, 768.0f, 1536.0f) == flash &&
            native_getter_calls == 6 && visibility_calls == 3, "A foreign visibility entry leaves stock behavior available");
        write_mapped(image.get(), visibility_rva, std::uint8_t{0x55});
        write_mapped(image.get(), 0xa335a8, std::uintptr_t{});
        require(invoke(base + getter_rva, &graphics, 768.0f, 1536.0f) == flash &&
            native_getter_calls == 7 && visibility_calls == 3, "Without a camera do not use the frustum helper");

        require(manager.recheck() == 0 && manager.remove("visible policy"), "Could not restore the validated native span");
        for (const auto& plan : shared)
            require(std::equal(plan.expected.begin(), plan.expected.end(), image.get() + plan.rva), "Rollback changed native bytes");
        require(manager.remove("fixture probes"), "Could not remove fixture probes");
        std::cout << "PASS native nuke visibility, stack arguments, SSE, stock fallback and rollback\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
