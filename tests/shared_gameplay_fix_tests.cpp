#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/command_uid.hpp"
#include "game/ee2024/mining_cache.hpp"
#include "game/ee2024/territory_budget.hpp"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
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
        std::cout << "PASS: command UID, mining and territory groups, relocated guard, and rollback\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
