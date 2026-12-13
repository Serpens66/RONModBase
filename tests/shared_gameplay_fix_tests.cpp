#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/command_uid.hpp"
#include "game/ee2024/minimap_mountains.hpp"
#include "game/ee2024/mining_cache.hpp"
#include "game/ee2024/mountain_placement.hpp"
#include "game/ee2024/random_ranges.hpp"
#include "game/ee2024/region_lookup.hpp"
#include "game/ee2024/territory_border.hpp"
#include "game/ee2024/territory_budget.hpp"
#include "hooks/river_search.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <limits>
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

void relocate_fixture_operand(std::uint8_t* image, std::uint32_t rva, std::uint32_t original_va) {
    auto* const operand = image + rva;
    const std::uint32_t relocated = reinterpret_cast<std::uintptr_t>(image) + (original_va - 0x400000);
    std::uint32_t mapped{};
    std::memcpy(&mapped, operand, sizeof(mapped));
    if (mapped == relocated) return;
    // The SEC_IMAGE view did not receive the loader relocation for its actual mapped base.
    DWORD old_protection{};
    require(VirtualProtect(operand, sizeof(relocated), PAGE_EXECUTE_WRITECOPY, &old_protection) != FALSE,
            "Could not prepare fixture relocation");
    std::memcpy(operand, &relocated, sizeof(relocated));
    DWORD discarded{};
    require(VirtualProtect(operand, sizeof(relocated), old_protection, &discarded) &&
            FlushInstructionCache(GetCurrentProcess(), operand, sizeof(relocated)),
            "Could not publish fixture relocation");
}

void verify_integer_random_mapping(rf::HookManager& manager, std::uint8_t* image) {
    relocate_fixture_operand(image, 0x639d76, 0xab22d0);
    relocate_fixture_operand(image, 0x639d88, 0xc060a4);
    using Native = int(__thiscall*)(std::uint32_t*, int, int);
    const auto get = reinterpret_cast<Native>(image + 0x639d70);
    std::uint32_t seed = 0;
    require(get(&seed, 0, 65535) == 62302 && seed == 0x3c6ef35f, "Unexpected original range result");

    const auto plans = rf::random_ranges::mixed_multiply_high_plans();
    manager.install("shared integer random mapping", plans);
    require(manager.count() == 2 && manager.recheck() == 0, "Both integer random guards must install intact");
    constexpr int min = std::numeric_limits<int>::min();
    constexpr int max = std::numeric_limits<int>::max();
    struct Vector { std::uint32_t seed; int a, b, result; std::uint32_t next; };
    constexpr Vector vectors[]{
        {0, 0, 65535, 15470, 0x3c6ef35f},
        {0, 65535, 0, 15470, 0x3c6ef35f},
        {0, 0, max, 506947480, 0x3c6ef35f},
        {0, min, max, -1133588688, 0x3c6ef35f},
        {0, max, min, -1133588688, 0x3c6ef35f},
        {0xffffffff, 42, -42, -23, 0x3c558d52},
        {0x1183ac29, -32768, -1, -19621, 0x66b80774},
        {0, -9, -9, -9, 0},
        {0xffffffff, max, max, max, 0xffffffff},
        {0xffffffff, 0, 1, 0, 0x3c558d52},
    };
    for (const auto& vector : vectors) {
        seed = vector.seed;
        require(get(&seed, vector.a, vector.b) == vector.result && seed == vector.next,
                "Patched native RNG result or state differs from z38");
    }

    require(manager.remove("shared integer random mapping") && manager.count() == 0, "RNG rollback failed");
    seed = 0;
    require(get(&seed, 0, 65535) == 62302 && seed == 0x3c6ef35f, "Rollback changed the original range result");
}

void verify_territory_border_opacity(rf::HookManager& manager, std::uint8_t* image) {
    for (const std::uint8_t opacity : {std::uint8_t{0}, std::uint8_t{255}}) {
        const auto plan = rf::territory_border::opacity_plan(opacity);
        const auto* site = image + plan.rva;
        manager.install("shared territory border opacity", std::span(&plan, 1));
        require(manager.count() == 1 && manager.recheck() == 0, "The border alpha guard must install intact");
        const std::uint8_t expected[]{0xb8, opacity, 0, 0, 0, 0x90, 0x90};
        require(std::equal(std::begin(expected), std::end(expected), site), "Incorrect render alpha instruction");
        require(manager.remove("shared territory border opacity") &&
                std::equal(plan.expected.begin(), plan.expected.end(), site), "Border alpha rollback changed native bytes");
    }
}

void verify_minimap_mountains(rf::HookManager& manager, std::uint8_t* image) {
    const auto plan = rf::minimap_mountains::flat_plan(reinterpret_cast<std::uintptr_t>(image));
    const auto* site = image + plan.rva;
    manager.install("shared flat minimap mountains", std::span(&plan, 1));
    require(manager.count() == 1 && manager.recheck() == 0 &&
            site[0] == 0x6a && site[1] == 0 && site[2] == 0xe8,
            "The minimap must pass mountain feature zero and retain a native call return address");
    require(manager.remove("shared flat minimap mountains") &&
            std::equal(plan.expected.begin(), plan.expected.end(), site), "Minimap rollback changed native bytes");
}

void verify_native_guard(rf::HookManager& manager, const std::uint8_t* image) {
    constexpr std::uint32_t rva = 0x6cff0;
    const rf::HookRequest guard{"distance dependency", rva, {0x56, 0x8b, 0xf2}, rf::HookKind::guard};
    const rf::HookRequest overlap{"competing write", rva + 1, {0x8b, 0xf2}, rf::HookKind::bytes, nullptr,
                                  nullptr, {}, {}, {0x90, 0x90}};
    manager.install("guard only", std::span(&guard, 1));
    const auto ranges = manager.overlapping(rva + 1, 1);
    require(ranges.size() == 1 && ranges.front().kind == rf::HookKind::guard && ranges.front().displaced == 0 &&
            manager.recheck() == 0, "A guarded dependency must be held without a write");
    bool refused{};
    try { manager.install_additional("overlapping write", std::span(&overlap, 1)); }
    catch (const std::runtime_error&) { refused = true; }
    require(refused && manager.remove("guard only") &&
            std::equal(guard.expected.begin(), guard.expected.end(), image + rva),
            "The guarded dependency must block overlapping writes and release without restoring bytes");
}

void verify_mountain_prefilter() {
    std::array<std::byte, 0xb8> world{};
    std::array<std::byte, 0x7c> range{};
    std::array<std::byte, 0x10> vtable{};
    std::array<std::byte, 0x20> frame{};
    std::array start_x{18, 19};
    std::array start_y{15, 15};
    std::array offset_x{2, 2};
    std::array offset_y{1, 1};
    const auto array = [](void* data, std::size_t offset, std::span<int> values) {
        write(data, offset + 4, static_cast<int>(values.size()));
        write(data, offset + 8, static_cast<int>(values.size()));
        write(data, offset + 0x10, values.data());
    };
    array(world.data(), 0x80, start_x);
    array(world.data(), 0x9c, start_y);
    array(range.data(), 0x40, offset_x);
    array(range.data(), 0x5c, offset_y);
    write(world.data(), 0x18, 100);
    write(world.data(), 0x1c, 100);
    write(range.data(), 4, vtable.data());
    write(frame.data(), 0x0c, 40);
    write(frame.data(), 0x10, 15);
    write(frame.data(), 0x14, 15);
    write(frame.data(), 0x18, world.data() + 0x80);
    write(frame.data(), 0x1c, world.data() + 0x9c);
    const auto skips = [&] {
        safetyhook::Context context{};
        context.ebp = reinterpret_cast<std::uintptr_t>(frame.data());
        context.esi = reinterpret_cast<std::uintptr_t>(range.data());
        rf::mountain_placement::check(context, reinterpret_cast<std::uintptr_t>(world.data()), 1);
        return context.eip == 1;
    };
    require(skips(), "Both start tiles meet the inclusive shortcut threshold");
    start_x[1] = 20;
    require(!skips(), "A single start tile below the threshold needs the native check");
    start_x[1] = -1;
    require(!skips(), "An out-of-map start must stay on the native path");
    start_x[1] = 19;
    offset_x[1] = std::numeric_limits<int>::min();
    require(!skips(), "An extreme offset must not wrap into an accepted shortcut");
    array(world.data(), 0x80, {});
    array(world.data(), 0x9c, {});
    require(skips(), "No start locations require no distance check");
    write(world.data(), 0x18, 496);
    require(!skips(), "An unaudited world dimension must stay on the native path");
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

int __fastcall native_river(void*, void*, int x, int y, int* xs, int* ys, int weight, int limit) {
    *xs = x + weight;
    *ys = y - limit;
    return 17;
}

void verify_river_search(rf::HookManager& manager, std::uint8_t* image) {
    rf::RiverSearch river;
    const auto plans = river.plans();
    manager.install("shared river search", plans);
    require(manager.count() == 5 && manager.recheck() == 0, "All five river sites must install intact");
    require(manager.remove("shared river search"), "River search rollback failed");
    for (const auto& plan : plans)
        require(std::equal(plan.expected.begin(), plan.expected.end(), image + plan.rva),
                "River rollback must restore every site");

    *plans[1].original_out = reinterpret_cast<void*>(native_river);
    river.attach(2);
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    using Mid = void(*)(safetyhook::Context&);
    const auto run = [&](std::size_t handler, safetyhook::Context& registers) {
        reinterpret_cast<Mid>(plans[handler].destination)(registers);
    };
    safetyhook::Context context{};
    run(0, context);
    int xs{}, ys{};
    require(river.search(nullptr, 8, 24, &xs, &ys, 5, 6) == 17 && xs == 13 && ys == 18,
            "Native river arguments or result changed before the budget was exhausted");

    std::array<int, 3> queue{};
    context.eax = reinterpret_cast<std::uintptr_t>(queue.data());
    run(2, context);
    require(context.eip == 0, "An empty native queue was redirected instead of using its own exit");
    queue[2] = 1;
    run(2, context);
    require(context.eip == 0, "The first charged iteration must reach the native back edge");
    run(2, context);
    require(context.eip == base + 0x2877df, "Budget exhaustion must use native cleanup");
    require(river.search(nullptr, 0, 0, &xs, &ys, 0, 0) == 0 && xs == 13 && ys == 18,
            "An exhausted search changed the output or called the original");

    std::array<std::uintptr_t, 0x44 / 4 + 1> frame{};
    std::array<std::int32_t, 3> node{0, 0, 396};
    context.ebp = reinterpret_cast<std::uintptr_t>(&frame.back());
    frame[frame.size() - 1 - 0x14 / 4] = reinterpret_cast<std::uintptr_t>(node.data());
    context.eip = 0;
    run(3, context);
    require(context.eip == 0, "The ancestry guard pruned below the z38 limit");
    node[2] = 397;
    run(3, context);
    require(context.eip == base + 0x287091 && context.ecx == reinterpret_cast<std::uintptr_t>(node.data()),
            "The ancestry guard must take the original neighbor continuation");
    context.ebx = 399;
    run(4, context);
    require(context.ebx == 398 && frame.front() == 398, "The result index and native return slot must both be clamped");

    RONModBaseRiverSearchStatsV1 stats{};
    require(rf::RiverSearch::read_stats(stats) && stats.lists == 1 && stats.charged_iterations == 2 &&
            stats.budget_exits == 1 && stats.skipped_searches == 1 && stats.depth_prunes == 1 && stats.clipped_paths == 1,
            "River search did not report the effective per-list work");
    run(0, context);
    require(rf::RiverSearch::read_stats(stats) && stats.lists == 2 && stats.charged_iterations == 0 &&
            river.search(nullptr, 1, 2, &xs, &ys, 3, 4) == 17, "A new list inherited the exhausted budget");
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
        relocate_fixture_operand(image.get(), 0x54a2fc, operand_on_disk);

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
        verify_river_search(manager, image.get());
        verify_integer_random_mapping(manager, image.get());
        verify_territory_border_opacity(manager, image.get());
        verify_minimap_mountains(manager, image.get());
        verify_native_guard(manager, image.get());
        verify_mountain_prefilter();
        std::cout << "PASS: shared gameplay and terrain rendering plans, relocated guards, and rollback\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
