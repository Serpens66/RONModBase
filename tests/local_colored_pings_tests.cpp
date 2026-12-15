#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/local_colored_pings.hpp"
#include "game/ee2024/object_lifetimes.hpp"

#include <array>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
constexpr unsigned scene_rva = 0x80620c, add_rva = 0x4c0e50;
constexpr unsigned add_body = 0x4c0e5e, add_exit = 0x4c0f63;
constexpr std::array<unsigned, 5> arrays{0x230, 0x24c, 0x268, 0x284, 0x2a0};
std::uintptr_t base{};

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class T>
T read(std::uintptr_t address) {
    T value{};
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof value);
    return value;
}

template<class T>
void write(std::uintptr_t address, T value) {
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof value);
}

template<class T>
void mapped_write(unsigned rva, T value) {
    auto* address = reinterpret_cast<void*>(base + rva);
    DWORD previous{};
    require(VirtualProtect(address, sizeof value, PAGE_READWRITE, &previous), "Could not write mapped data");
    std::memcpy(address, &value, sizeof value);
    DWORD ignored{};
    require(VirtualProtect(address, sizeof value, previous, &ignored), "Could not restore data permission");
}

struct SceneFixture {
    std::array<std::uint8_t, 0x300> scene{};
    std::array<int, 64> x{}, y{};
    std::array<std::uint8_t, 64> owner{}, timer{};
    std::array<std::uint32_t, 64> deadline{};

    SceneFixture() {
        const std::array<const void*, 5> data{x.data(), y.data(), owner.data(), timer.data(), deadline.data()};
        for (std::size_t n = 0; n < arrays.size(); ++n) {
            const auto view = address() + arrays[n];
            write(view + 8, 64);
            write(view + 0x10, data[n]);
        }
        mapped_write(scene_rva, address());
    }

    std::uintptr_t address() { return reinterpret_cast<std::uintptr_t>(scene.data()); }
    int count() { return read<int>(address() + arrays.front() + 4); }
};

void append_fixture_records(safetyhook::Context& context) {
    const auto scene = context.ebx;
    const auto index = read<int>(scene + arrays.front() + 4);
    for (std::size_t n = 0; n < arrays.size(); ++n) {
        const auto array = scene + arrays[n];
        const auto storage = read<std::uintptr_t>(array + 0x10);
        if (n == 2 || n == 3)
            write(storage + index, static_cast<std::uint8_t>(read<int>(context.ebp + 8 + n * 4)));
        else
            write(storage + index * 4, n == 4 ? 180 : read<int>(context.ebp + 8 + n * 4));
        write(array + 4, index + 1);
    }
    context.eip = base + add_exit;
}

std::uint32_t native_color(const rf::HookRequest& site, int index, bool minimap) {
    const auto offset = minimap ? 0x5c : 0x2c;
    std::array<std::uint8_t, 0x70> stack{};
    const auto ebp = reinterpret_cast<std::uintptr_t>(stack.data() + stack.size());
    const auto output = ebp - offset;
    write(output, std::uint32_t{0x7fabcdef});
    if (minimap) write(ebp - 0x28, index);
    safetyhook::Context context{};
    context.ebp = ebp;
    context.ebx = index;
    reinterpret_cast<void (*)(safetyhook::Context&)>(site.destination)(context);
    return read<std::uint32_t>(output);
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
        require(static_cast<bool>(mapped), "Could not map fixture file");
        const auto unmap = [](std::uint8_t* pointer) { UnmapViewOfFile(pointer); };
        const std::unique_ptr<std::uint8_t, decltype(unmap)> image(
            static_cast<std::uint8_t*>(MapViewOfFile(mapped.get(), FILE_MAP_READ, 0, 0, 0)), unmap);
        require(static_cast<bool>(image), "Could not map fixture image");
        base = reinterpret_cast<std::uintptr_t>(image.get());

        rf::HookManager manager(image.get(), identity.image_size);
        SceneFixture scene;
        // Only the absolute comparison operand needs loader relocation for the two color plans.
        const auto mapped_image = read<std::uintptr_t>(base + add_body + 2) - 0x806208;
        const auto mode_pointer = read<std::uintptr_t>(base + 0x2555a5);
        require(mode_pointer == mapped_image + 0xab0fb0, "World color mode relocation");
        mapped_write(0x2555a5, base + 0xab0fb0);

        const std::array<rf::HookRequest, 1> probes{{
            {"append fixture records after native clear", add_body, {image.get() + add_body, image.get() + add_body + 6},
             rf::HookKind::mid_hook, reinterpret_cast<void*>(append_fixture_records)},
        }};
        const auto hooks = rf::local_colored_pings::plans(base);
        manager.install("fixture add", probes);
        require(rf::local_colored_pings::native_add_ready(base), "Accept stock add with installed fixture tail");
        manager.install_additional("shared colored previews", hooks);
        rf::local_colored_pings::attach(base);
        require(rf::local_colored_pings::native_add_ready(base), "Accept the earlier stock API through the shared clear hook");

        auto& lifetimes = rf::object_lifetimes::live_state();
        lifetimes.begin_new_world();
        const auto rev = lifetimes.revision();
        using AddPing = void (__thiscall *)(std::uintptr_t, int, int, int, int);
        const auto stock_add = reinterpret_cast<AddPing>(base + add_rva);
        stock_add(scene.address(), 10, 20, 1, 1);
        constexpr std::array<RONModBaseLocalColoredPingV1, 2> markers{{{50, 60, 0x0000ff}, {70, 80, 0xff6e00}}};
        require(rf::local_colored_pings::replace(base, 1, rev, markers) && scene.count() == 3 &&
            scene.owner[1] == 1 && scene.owner[2] == 1 && scene.x[0] == 10,
            "The preview must append both markers with a legal owner without removing a regular ping");
        require(native_color(hooks[3], 0, false) == 0x7fabcdef &&
            native_color(hooks[3], 1, false) == 0x7f0000ff &&
            native_color(hooks[5], 2, true) == 0x7fff6e00,
            "Each native surface gets the correct RGB without replacing alpha or stock color");
        require(rf::local_colored_pings::replace(base, 1, rev, {}) && scene.count() == 1 && scene.x[0] == 10,
            "Clearing the valid preview must retain the ordinary marker");

        require(rf::local_colored_pings::replace(base, 1, rev, markers), "Could not republish colored preview");
        stock_add(scene.address(), 50, 60, 1, 1);
        require(scene.count() == 1 && native_color(hooks[3], 0, false) == 0x7fabcdef,
            "A stock ping must keep native clear semantics and its own color");

        require(rf::local_colored_pings::replace(base, 1, rev, markers), "Could not publish before world change");
        lifetimes.begin_new_world();
        require(native_color(hooks[3], 1, false) == 0x7fabcdef,
            "Older markers must not inherit colors in a new world");
        rf::local_colored_pings::attach(0);
        require(manager.remove("shared colored previews") && manager.recheck() == 0 &&
            rf::local_colored_pings::native_add_ready(base), "Hook rollback must restore native clear path");
        std::cout << "PASS mapped local preview, colors, lifecycle and stock pings\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
