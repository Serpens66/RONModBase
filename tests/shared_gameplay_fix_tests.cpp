#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/command_uid.hpp"
#include "game/ee2024/mining_cache.hpp"
#include "game/ee2024/region_lookup.hpp"
#include "game/ee2024/territory_budget.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class T>
void write(void* address, std::size_t offset, T value) {
    std::memcpy(static_cast<std::byte*>(address) + offset, &value, sizeof(value));
}

void verify_region_lookup(rf::HookManager& manager, std::uint8_t* image) {
    std::array<std::byte, 0x13c> world{};
    std::array<std::byte, 0x1c * 4> cells{};
    std::array<std::byte, 2 * 64> tiles{};
    write(world.data(), 0, 2);
    write(world.data(), 0x18, 8);
    write(world.data(), 0x1c, 8);
    write(world.data(), 0x134, cells.data());
    write(world.data(), 0x138, tiles.data());
    for (int i = 0; i < 4; ++i) write(cells.data(), 0x1c * i + 4, std::int16_t(2 + i));
    write(cells.data(), 0x1c * 3, std::uint16_t{0x100});
    write(cells.data(), 0x1c * 3 + 6, std::int16_t{-12});
    write(tiles.data(), 2 * 63, std::uint8_t{0x20});

    const auto plan = rf::region_lookup::plan();
    using NativeLookup = int(__thiscall*)(const void*, const int*, const int*);
    const auto lookup = reinterpret_cast<NativeLookup>(image + plan.rva);
    const int first = 0, last = 7, previous = 6, below = -25, above = 263;
    require(lookup(world.data(), &last, &last) == -12, "Fixture native split tile is incorrect");
    manager.install("shared region lookup", std::span(&plan, 1));
    require(manager.count() == 1 && manager.recheck() == 0, "Region hook bytes are not installed intact");
    require(lookup(world.data(), &last, &last) == -12 && lookup(world.data(), &previous, &last) == 5,
            "Native secondary region or primary region handling changed");
    require(lookup(world.data(), &below, &below) == 2 && lookup(world.data(), &above, &above) == -12 &&
            lookup(world.data(), &above, &first) == 3 && lookup(world.data(), &below, &above) == 4,
            "Region clamp chose incorrect horizontal or vertical boundary");
    require(below == -25 && above == 263, "Region lookup mutated its caller's inputs");
    write(world.data(), 0x18, 0);
    require(lookup(world.data(), &above, &above) == 0, "Uninitialized region lookup must return unassigned");
    require(manager.remove("shared region lookup") && !rf::region_lookup::original &&
            std::equal(plan.expected.begin(), plan.expected.end(), image + plan.rva),
            "Rollback must remove the region hook and clear its trampoline");
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        require(argc == 2, "Expected the original EE 2024 executable");
        const auto identity = rf::inspect_binary(argv[1]);
        require(rf::is_ee2024(identity), "Fixture executable identity rejected");
        const auto disk = rf::read_file(argv[1]);
        std::uint32_t operand_on_disk{};
        std::memcpy(&operand_on_disk, disk.data() + 0x5496fc, sizeof(operand_on_disk));
        require(operand_on_disk == 0xcbf6b0, "Original cache operand changed");
        const rf::Handle file(CreateFileW(argv[1], GENERIC_READ, FILE_SHARE_READ, nullptr,
                                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        require(file.get() && file.get() != INVALID_HANDLE_VALUE, "Could not open fixture image");
        const rf::Handle mapping(CreateFileMappingW(file.get(), nullptr, PAGE_READONLY | SEC_IMAGE, 0, 0, nullptr));
        require(static_cast<bool>(mapping), "Could not create fixture image mapping");
        const auto unmap = [](std::uint8_t* pointer) { UnmapViewOfFile(pointer); };
        const std::unique_ptr<std::uint8_t, decltype(unmap)> image(
            static_cast<std::uint8_t*>(MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, 0)), unmap);
        require(static_cast<bool>(image), "Could not map fixture image");

        const auto base = reinterpret_cast<std::uintptr_t>(image.get());
        auto* const operand = image.get() + 0x54a2fc;
        std::uint32_t mapped_operand{};
        std::memcpy(&mapped_operand, operand, sizeof(mapped_operand));
        const std::uint32_t relocated = base + (operand_on_disk - 0x400000);
        if (mapped_operand != relocated) {
            // This view did not pass through the game loader at its mapped base.
            // Reproduce the HIGHLOW result from the independently checked file operand.
            DWORD old_protection{};
            require(VirtualProtect(operand, sizeof(relocated), PAGE_EXECUTE_WRITECOPY, &old_protection) != FALSE,
                    "Could not prepare fixture relocation");
            std::memcpy(operand, &relocated, sizeof(relocated));
            DWORD discarded{};
            require(VirtualProtect(operand, sizeof(relocated), old_protection, &discarded) &&
                    FlushInstructionCache(GetCurrentProcess(), operand, sizeof(relocated)),
                    "Could not publish fixture relocation");
        }

        rf::HookManager manager(image.get(), identity.image_size);
        const auto plans = rf::command_uid::plans(base);
        require(plans.size() == 4, "Expected all four command UID instructions");
        manager.install("shared command UID", plans);
        require(manager.count() == 4 && manager.recheck() == 0, "All four spans must be installed intact");
        for (const auto& plan : plans) {
            const auto* site = image.get() + plan.rva;
            require(site[0] == 0x0f && site[1] == 0xb7 &&
                    std::equal(plan.expected.begin() + 2, plan.expected.end(), site + 2),
                    "Only the UID extension opcode must change");
        }
        require(manager.remove("shared command UID"), "Could not roll back UID patch");
        for (const auto& plan : plans)
            require(std::equal(plan.expected.begin(), plan.expected.end(), image.get() + plan.rva),
                    "Rollback must restore the relocated native instruction");

        const auto mining = rf::mining_cache::plans();
        require(mining.size() == 2, "Both mining paths are required");
        manager.install("shared mining cache", mining);
        require(manager.count() == 2 && manager.recheck() == 0, "Both mining spans must be installed intact");
        for (const auto& plan : mining)
            require(std::equal(plan.replacement.begin(), plan.replacement.end(), image.get() + plan.rva),
                    "Mining replacement differs");
        require(manager.remove("shared mining cache"), "Could not roll back mining patch");
        for (const auto& plan : mining)
            require(std::equal(plan.expected.begin(), plan.expected.end(), image.get() + plan.rva),
                    "Rollback must restore both mining instructions");
        const auto territory = rf::territory_budget::plans(2048);
        require(territory.size() == 2, "Both territory budget comparisons are required");
        manager.install("shared territory budget", territory);
        require(manager.count() == 2 && manager.recheck() == 0, "Both territory guards must be installed intact");
        for (const auto& plan : territory) {
            std::uint32_t budget_operand{};
            const auto* site = image.get() + plan.rva;
            const auto prefix = plan.expected.size() - sizeof(budget_operand);
            std::memcpy(&budget_operand, site + prefix, sizeof(budget_operand));
            require(budget_operand == 2048 && std::equal(plan.expected.begin(), plan.expected.begin() + prefix, site),
                    "Both territory instructions must preserve their opcode and share the new budget");
        }
        require(manager.remove("shared territory budget"), "Could not roll back territory patch");
        for (const auto& plan : territory)
            require(std::equal(plan.expected.begin(), plan.expected.end(), image.get() + plan.rva),
                    "Rollback must restore both territory instructions");
        verify_region_lookup(manager, image.get());
        std::cout << "PASS: command UID, mining, territory and region groups, relocated guard, and rollback\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
