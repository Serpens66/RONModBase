#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/camera_zoom.hpp"
#include <windows.h>
#include <array>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
constexpr std::uint32_t zoom_out = 0x443fe0;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class T>
void write_field(std::uint8_t* data, std::size_t offset, const T& value) {
    std::memcpy(data + offset, &value, sizeof(value));
}

unsigned read_field(const std::uint8_t* data, std::size_t offset) {
    unsigned result;
    std::memcpy(&result, data + offset, sizeof(result));
    return result;
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        require(argc == 2, "Expected the original EE 2024 executable");
        const auto identity = rf::inspect_binary(argv[1]);
        require(rf::is_ee2024(identity), "Fixture executable identity rejected");
        const rf::Handle file(CreateFileW(argv[1], GENERIC_READ, FILE_SHARE_READ, nullptr,
                                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        require(file.get() && file.get() != INVALID_HANDLE_VALUE, "Could not open fixture image");
        const rf::Handle mapping(CreateFileMappingW(file.get(), nullptr, PAGE_READONLY | SEC_IMAGE, 0, 0, nullptr));
        require(static_cast<bool>(mapping), "Could not create fixture image mapping");
        const auto unmap = [](std::uint8_t* pointer) { UnmapViewOfFile(pointer); };
        const std::unique_ptr<std::uint8_t, decltype(unmap)> image(
            static_cast<std::uint8_t*>(MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, 0)), unmap);
        require(static_cast<bool>(image), "Could not map fixture image");

        // The mapped image has no game process startup. Point its camera procedure at local fixtures.
        alignas(4) std::array<std::uint8_t, 0x824> game{};
        alignas(4) std::array<std::uint8_t, 0x364> camera{};
        auto* const game_pointer = game.data();
        auto* const camera_pointer = camera.data();
        auto* const code = image.get() + zoom_out;
        DWORD protection{};
        require(VirtualProtect(code, 0x71, PAGE_EXECUTE_WRITECOPY, &protection) != FALSE,
                "Could not prepare fixture globals");
        write_field(code, 5, &game_pointer);
        write_field(code, 16, &camera_pointer);
        DWORD discarded{};
        require(VirtualProtect(code, 0x71, protection, &discarded) != FALSE &&
                FlushInstructionCache(GetCurrentProcess(), code, 0x71) != FALSE,
                "Could not publish fixture instruction bytes");

        const auto native_zoom = reinterpret_cast<void(__thiscall*)(void*, int)>(code);
        const auto target_after_zoom = [&](unsigned current, unsigned target, unsigned mode_bit,
                                           unsigned locks = 0, unsigned mask = 1) {
            write_field(game.data(), 0x820, mode_bit);
            write_field(camera.data(), 0x294, current);
            write_field(camera.data(), 0x298, target);
            write_field(camera.data(), 0x360, locks);
            native_zoom(camera_pointer, mask);
            return read_field(camera.data(), 0x298);
        };
        require(target_after_zoom(4, 4, 0) == 4, "Expected vanilla normal limit");
        require(target_after_zoom(3, 3, 0x10) == 2, "Expected vanilla wider mode");

        rf::HookManager manager(image.get(), identity.image_size);
        for (const auto limit : {3u, 2u}) {
            const std::array plans{rf::camera_zoom::plan(limit)};
            manager.install("shared camera policy", plans);
            require(manager.count() == 1, "Exactly one camera patch must be installed");
            require(target_after_zoom(4, 6, 0) == 3, "Near target must resume below the current level");
            require(target_after_zoom(4, limit + 1, 0) == limit, "Pending target must reach the requested limit");
            require(target_after_zoom(4, limit, 0) == limit, "Pending target must stop at the limit");
            require(target_after_zoom(limit, limit, 0) == limit, "Current level at limit must remain unchanged");
            require(target_after_zoom(3, 3, 0x10) == 2, "Wider native mode must retain level 2");
            require(target_after_zoom(4, 4, 0, 1) == 4, "Native zoom lock bit 1 must still apply");
            require(target_after_zoom(4, 4, 0, 2, 2) == 4, "Native zoom lock bit 2 must still apply");
            require(manager.remove("shared camera policy"), "Could not roll back camera patch");
            require(target_after_zoom(4, 4, 0) == 4, "Rollback must restore vanilla limit");
        }
        std::cout << "PASS: camera limit 2 and 3, native branches, and rollback\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
