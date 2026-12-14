#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/selection_render.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
std::uintptr_t selection;
unsigned calls;
int last_alive;

bool extra_member(std::uintptr_t group, int object, int leader, int require_alive) noexcept {
    ++calls;
    last_alive = require_alive;
    return group == selection && object == 80 && leader == 5;
}

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template <class T>
void write(void* pointer, unsigned offset, T value) {
    std::memcpy(static_cast<std::uint8_t*>(pointer) + offset, &value, sizeof value);
}

template <class T>
void write_mapped(std::uint8_t* image, unsigned rva, T value) {
    auto* const address = image + rva;
    DWORD protection{};
    require(VirtualProtect(address, sizeof value, PAGE_EXECUTE_WRITECOPY, &protection) != FALSE,
            "Could not make a private fixture page writable");
    write(address, 0, value);
    DWORD previous{};
    require(VirtualProtect(address, sizeof value, protection, &previous) != FALSE &&
            FlushInstructionCache(GetCurrentProcess(), address, sizeof value) != FALSE,
            "Could not publish private fixture bytes");
}

using Member = int (__thiscall *)(void*, int, int, int);

void verify_member(const std::uint8_t* site) {
    std::uint32_t displacement;
    std::memcpy(&displacement, site + 1, sizeof displacement);
    const auto target = reinterpret_cast<std::uintptr_t>(site + 5) + displacement;
    const auto member = reinterpret_cast<Member>(target);

    std::array<std::uint8_t, 0x9d4> group{};
    selection = reinterpret_cast<std::uintptr_t>(group.data());
    write(group.data(), 0x0c, 2);
    write(group.data(), 0x4a, std::uint8_t{5});
    write(group.data(), 0x8cc, std::int16_t{31});
    write(group.data(), 0x8ce, std::int16_t{38});
    calls = 0;
    require(member(group.data(), 38, 5, 1) == 2 && calls == 0, "Native selection ordinal was changed");
    require(member(group.data(), 80, 5, 1) == 1 && calls == 1 && last_alive == 1,
            "Overflow membership was not used for a native miss");
    require(member(group.data(), 80, 4, 1) == 0 && calls == 2 && last_alive == 1,
            "Renderer fallback did not receive the native leader and alive arguments");
    selection = 0;
    require(member(group.data(), 80, 5, 0) == 0 && calls == 3, "Another selection leaked into renderer membership");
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
        std::array<std::uint8_t, 9> alive{};
        alive[8] = 1;
        std::array<void*, 81> objects{};
        objects[38] = objects[80] = alive.data();
        constexpr unsigned object_tables = 0x80ab84;
        // Rebase the native member getter's absolute object-table operand in this private image.
        write_mapped(image.get(), 0x30f91a, base + object_tables);
        write_mapped(image.get(), object_tables + 5 * 0x1c, objects.data());
        const auto plans = rf::selection_render::plans(base, extra_member);
        rf::HookManager manager(image.get(), identity.image_size);
        manager.install("selection renderer", plans);
        require(manager.count() == 14 && manager.recheck() == 0, "Renderer call group was not installed intact");
        for (const auto& plan : plans) verify_member(image.get() + plan.rva);
        require(manager.remove("selection renderer"), "Renderer call group rollback failed");
        for (const auto& plan : plans)
            require(std::equal(plan.expected.begin(), plan.expected.end(), image.get() + plan.rva),
                    "Original renderer call did not survive rollback");

        std::cout << "PASS mapped selection render membership, native ordinals and rollback\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
