#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/ai_city_spacing.hpp"
#include "game/ee2024/ai_gather_points.hpp"
#include "game/ee2024/aircraft_orders.hpp"
#include "game/ee2024/ai_economy_divisor.hpp"
#include "game/ee2024/ai_spy_production.hpp"
#include "game/ee2024/ai_training_limits.hpp"
#include "game/ee2024/ai_unit_planning.hpp"
#include "game/ee2024/army_admission.hpp"
#include "game/ee2024/army_targeting.hpp"
#include "game/ee2024/autonomous_targeting.hpp"
#include "game/ee2024/caravan_capacity.hpp"
#include "game/ee2024/city_capacity.hpp"
#include "game/ee2024/air_garrison_roster.hpp"
#include "game/ee2024/command_framing.hpp"
#include "game/ee2024/boat_collision.hpp"
#include "game/ee2024/garrison_rules.hpp"
#include "game/ee2024/gather_edge_refresh.hpp"
#include "game/ee2024/caravan_search_budget.hpp"
#include "game/ee2024/caravan_search_resume.hpp"
#include "game/ee2024/commerce_rate_ceiling.hpp"
#include "game/ee2024/embark_search.hpp"
#include "game/ee2024/unit_exit_origin.hpp"
#include "game/ee2024/unit_exit_placement.hpp"
#include "game/ee2024/unit_soft_collision.hpp"
#include "game/ee2024/placement_checks.hpp"
#include "game/ee2024/mountain_site.hpp"
#include "hooks/buildings.hpp"
#include "hooks/city_capture.hpp"
#include "hooks/command_packages.hpp"
#include "game/ee2024/path_search_budget.hpp"
#include "game/ee2024/selection_build_capture.hpp"
#include "game/ee2024/selection_call.hpp"
#include "game/ee2024/simulation_work.hpp"
#include "game/ee2024/command_uid.hpp"
#include "game/ee2024/minimap_mountains.hpp"
#include "game/ee2024/mining_cache.hpp"
#include "game/ee2024/mountain_placement.hpp"
#include "game/ee2024/random_ranges.hpp"
#include "game/ee2024/region_lookup.hpp"
#include "game/ee2024/smoke_underlay.hpp"
#include "game/ee2024/terrain_blends.hpp"
#include "game/ee2024/world_layout.hpp"
#include "game/ee2024/world_generation.hpp"
#include "game/ee2024/map_size_profiles.hpp"
#include "game/ee2024/scenario_import.hpp"
#include "fixes/mod_observation/module.hpp"
#include "game/ee2024/world_ground.hpp"
#include "game/ee2024/tree_data.hpp"
#include "game/ee2024/tree_visuals.hpp"
#include "hooks/simulation_state.hpp"
#include "hooks/simulation.hpp"
#include "hooks/xml_path.hpp"
#include "game/ee2024/unit_slot_room.hpp"
#include "game/ee2024/order_cursor_guard.hpp"
#include "game/ee2024/object_capacity.hpp"
#include "game/ee2024/audio_backend.hpp"
#include "game/ee2024/territory_border.hpp"
#include "game/ee2024/territory_budget.hpp"
#include "hooks/river_search.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <intrin.h>
#include <limits>
#include <memory>
#include <stdexcept>
#include <thread>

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
    namespace framing = rf::command_framing;
    const auto verify_padding = [&](framing::Padding mapping) {
        for (std::uint32_t pattern = 0; pattern < 1024; ++pattern) {
            const auto initial = pattern * 0x9e3779b9u;
            auto state = initial;
            std::array<std::uint8_t, 128> packet{};
            std::size_t offset = 0;
            for (int record = 0; record < 64; ++record) {
                packet[offset++] = 0x0c;
                const auto pad = get(&state, 0, 2);
                require(pad == 0 || pad == 1, "Native padding exceeded its documented range");
                if (pad) packet[offset++] = 0xff;
            }
            require(framing::validate_packet(std::span{packet}.first(offset),
                        {framing::Encoding::plaintext, mapping, initial}, {}, {}),
                    "Replay validator's padding diverged from the game binary");
        }
    };
    std::uint32_t seed = 0;
    require(get(&seed, 0, 65535) == 62302 && seed == 0x3c6ef35f, "Unexpected original range result");
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    using rf::random_ranges::network_padding;
    require(network_padding(base) == framing::Padding::vanilla, "Stock live padding was not recognized");
    verify_padding(framing::Padding::vanilla);

    const auto plans = rf::random_ranges::mixed_multiply_high_plans();
    manager.install("partial integer random mapping", std::span(plans).first<1>());
    require(network_padding(base) == framing::Padding::none && manager.remove("partial integer random mapping"),
            "A partial policy was classified as a supported live padding rule");
    const rf::HookRequest foreign_sender{"foreign RNG bound", 0x54bb2e, {0x02}, rf::HookKind::bytes, nullptr,
                                        nullptr, "foreign_fixture", "fixture", {0x03}};
    manager.install("changed native padding call", std::span(&foreign_sender, 1));
    require(network_padding(base) == framing::Padding::none && manager.remove("changed native padding call"),
            "A changed padding argument was classified as compatible");
    manager.install("shared integer random mapping", plans);
    require(manager.count() == 2 && manager.recheck() == 0, "Both integer random guards must install intact");
    require(network_padding(base) == framing::Padding::mixed_multiply_high, "The live z38 rule was not recognized");
    verify_padding(framing::Padding::mixed_multiply_high);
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
    require(network_padding(base) == framing::Padding::vanilla &&
            get(&seed, 0, 65535) == 62302 && seed == 0x3c6ef35f, "Rollback changed the original range result");

    const auto cbp = rf::random_ranges::cbp_alpha11_plans();
    manager.install("partial CBP RNG", std::span(cbp).first<1>());
    require(network_padding(base) == framing::Padding::none && manager.remove("partial CBP RNG"),
            "CBP RNG must also patch the float and script seed updates");
    manager.install("shared CBP RNG", cbp);
    require(manager.count() == 3 && manager.recheck() == 0 &&
            network_padding(base) == framing::Padding::cbp_alpha11,
            "The three CBP RNG changes must install as a recognized policy");
    verify_padding(framing::Padding::cbp_alpha11);
    constexpr Vector cbp_vectors[]{
        {0, 0, 65535, 0, 0x00000001},
        {0, 65535, 0, 0, 0x00000001},
        {0xffffffff, 42, -42, 41, 0xfffef234},
        {0x1183ac29, -32768, -1, -20181, 0x6257f1d6},
        {0, -9, -9, -9, 0},
        {0xffffffff, 0, 1, 0, 0xfffef234},
        {0xffffffff, -65535, 65535, -5, 0xfffef234},
        {0x147ba3c5, -1000, 65535, 20336, 0x521825c2},
    };
    for (const auto& vector : cbp_vectors) {
        seed = vector.seed;
        require(get(&seed, vector.a, vector.b) == vector.result && seed == vector.next,
                "Patched native RNG result or state differs from CBP Alpha 11");
    }

    // The engine float method returns in XMM0, while the script method returns through x87.
    relocate_fixture_operand(image, 0x639d1a, 0xb695a8);
    relocate_fixture_operand(image, 0x5e18b6, 0xc06184);
    relocate_fixture_operand(image, 0x5e18e0, 0xb695a8);
    const auto get_float = reinterpret_cast<std::uintptr_t>(image + 0x639cf0);
    const auto script_real = reinterpret_cast<float(__cdecl*)()>(image + 0x5e18b0);
    auto& script_game_random = *reinterpret_cast<std::uint32_t**>(image + 0x806184);
    const auto saved_game_random = script_game_random;
    script_game_random = &seed;
    seed = 0x1183ac29;
    const auto first = get(&seed, 0, 65535);
    const auto after_first = seed;
    float native_float{};
    __asm {
        lea ecx, seed
        mov eax, get_float
        call eax
        movss native_float, xmm0
    }
    const auto after_float = seed;
    const auto scripted = script_real();
    const auto after_script = seed;
    script_game_random = saved_game_random;
    require(first == 25174 && after_first == 0x6257f1d6 &&
            native_float == 689759.0f / 8388608.0f && after_float == 0x298a865f &&
            scripted == 2059540.0f / 8388608.0f && after_script == 0xd31f6d14 &&
            get(&seed, 0, 2) == 0 && seed == 0x15c85d05,
            "Integer, float and script draws must advance the same CBP random stream");

    bool refused = false;
    try { manager.install_additional("competing mixed RNG", plans); }
    catch (const std::runtime_error&) { refused = true; }
    require(refused && network_padding(base) == framing::Padding::cbp_alpha11 && manager.recheck() == 0,
            "The mixed policy must leave the active CBP RNG intact");
    require(manager.remove("shared CBP RNG") && manager.count() == 0 &&
            network_padding(base) == framing::Padding::vanilla, "CBP RNG rollback failed");
    for (const auto& hook : cbp)
        require(std::equal(hook.expected.begin(), hook.expected.end(), image + hook.rva),
                "CBP RNG rollback changed native bytes");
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

void verify_border_breadth_load(const std::uint8_t* entry, std::size_t path,
                                std::uint32_t input, std::uint32_t result) {
    constexpr std::size_t breadth = 0x144 / sizeof(std::uint32_t);
    constexpr auto seed = 0xffffffffu;
    std::uint32_t regular[breadth + 1]{};
    std::uint32_t morph[breadth + 1]{};
    regular[breadth] = path == 0 ? input : 0x3f800000;
    morph[breadth] = path == 1 ? input : 0x3f800000;
    const auto* regular_base = regular;
    const auto* morph_base = morph;
    std::uint32_t xmm0_after[4]{}, xmm1_after[4]{}, xmm2_after[4]{};
    std::uint32_t flags_before{}, flags_after{}, eax_after{};
    constexpr DWORD error_marker = 0x6719;
    const auto saved_error = GetLastError();
    SetLastError(error_marker);
    __asm {
        mov ecx, entry
        mov edx, regular_base
        mov eax, morph_base
        pcmpeqd xmm0, xmm0
        pcmpeqd xmm1, xmm1
        pcmpeqd xmm2, xmm2
        cmp eax, eax
        pushfd
        pop flags_before
        push ebx
        mov ebx, eax
        mov eax, 0x273b4d5f
        call ecx
        pop ebx
        pushfd
        pop flags_after
        mov eax_after, eax
        lea ecx, xmm0_after
        movups [ecx], xmm0
        lea ecx, xmm1_after
        movups [ecx], xmm1
        lea ecx, xmm2_after
        movups [ecx], xmm2
    }
    const auto after_error = GetLastError();
    SetLastError(saved_error);
    const auto* destination = path == 0 ? xmm2_after : xmm0_after;
    const auto* other = path == 0 ? xmm0_after : xmm2_after;
    require(destination[0] == result && destination[1] == 0 &&
            destination[2] == 0 && destination[3] == 0,
            "Border breadth must return in its native XMM register with the upper lanes cleared");
    const auto all_seeded = [](const std::uint32_t* values) {
        return std::all_of(values, values + 4, [](std::uint32_t v) { return v == seed; });
    };
    require(all_seeded(other) && all_seeded(xmm1_after) && flags_before == flags_after &&
            eax_after == 0x273b4d5f && after_error == error_marker,
            "Border breadth disturbed an unrelated register, native flags, or LastError");
    require((path == 0 ? regular[breadth] : morph[breadth]) == input,
            "Border breadth must not overwrite the engine parameter");
}

void verify_territory_border_width(rf::HookManager& manager, std::uint8_t* image) {
    namespace width = rf::territory_border;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto native = width::width_plans(base, false);
    const auto patched = width::width_plans(base, true);
    const auto opacity = width::opacity_plan(255);
    const auto expect_native = [&] {
        for (const auto& hook : native)
            require(std::equal(hook.expected.begin(), hook.expected.end(), image + hook.rva),
                    "The border-width group must retain or restore both native loads");
    };

    // Return from each mapped slice exactly where the original MOVSS would continue.
    const std::array<rf::HookRequest, 2> continuations{{
        {"regular border fixture return", 0x47fb32, {0xf3}, rf::HookKind::bytes, nullptr, nullptr,
            {}, {}, {0xc3}},
        {"morph border fixture return", 0x481053, {0xf3}, rf::HookKind::bytes, nullptr, nullptr,
            {}, {}, {0xc3}},
    }};
    manager.install("border-width fixture returns", continuations);
    manager.install("shared territory border opacity", std::span(&opacity, 1));
    expect_native();

    // An owner of the second site must prevent the whole group from becoming visible.
    auto occupied = native[1];
    occupied.feature_id = "fixture_width_conflict";
    occupied.owner = "fixture";
    manager.install("foreign border width slot", std::span(&occupied, 1));
    bool conflicted = false;
    try { manager.install("shared territory border width", patched); }
    catch (const std::runtime_error&) { conflicted = true; }
    require(conflicted && manager.count() == 4 && manager.recheck() == 0,
            "The border width group must reject a conflict on its second site atomically");
    expect_native();
    require(manager.remove("foreign border width slot"), "Could not remove the width conflict fixture");

    // Simulate a byte changing after preflight, when activation must roll back its first write.
    manager.prepare("shared territory border width", patched);
    auto* const second_site = image + patched[1].rva;
    DWORD previous{};
    require(VirtualProtect(second_site, 1, PAGE_EXECUTE_WRITECOPY, &previous),
            "Could not change the prepared border width site in the fixture");
    const auto second_opcode = *second_site;
    *second_site = 0xcc;
    bool mismatched = false;
    try { manager.activate(); }
    catch (const std::runtime_error&) { mismatched = true; }
    const bool foreign_byte_preserved = *second_site == 0xcc;
    *second_site = second_opcode;
    DWORD discarded{};
    require(VirtualProtect(second_site, 1, previous, &discarded) &&
            FlushInstructionCache(GetCurrentProcess(), second_site, 1),
            "Could not restore the changed border width fixture byte");
    require(mismatched && foreign_byte_preserved && manager.count() == 3 && manager.recheck() == 0,
            "Border width activation must roll back its first site and preserve the changed second site");
    expect_native();

    struct WidthCase {
        float factor;
        std::uint32_t stock;
        std::uint32_t changed;
    };
    constexpr WidthCase cases[]{
        {1.0f, 0x3e800000, 0x3f400000},
        {2.0f, 0x3f000000, 0x3fc00000},
        {0.5f, 0x3e000000, 0x3ec00000},
    };
    const auto saved_factor = width::width_multiplier;
    for (const auto& example : cases) {
        width::width_multiplier = example.factor;
        const auto& group = example.factor == 1.0f ? native : patched;
        manager.install("shared territory border width", group);
        require(manager.count() == 5 && manager.recheck() == 0,
                "Both border width sites must coexist with the opacity plan");
        for (std::size_t path = 0; path < group.size(); ++path) {
            verify_border_breadth_load(image + group[path].rva, path, 0x3e800000, example.stock);
            verify_border_breadth_load(image + group[path].rva, path, 0x3f400000, example.changed);
            for (const auto invalid : {0x00000000u, 0x80000000u, 0xbe800000u, 0x7f800000u,
                                       0xff800000u, 0x7fc18765u, 0x7fa18765u})
                verify_border_breadth_load(image + group[path].rva, path, invalid, invalid);
        }
        require(manager.remove("shared territory border width") && manager.recheck() == 0,
                "Border width rollback must preserve the separate opacity claim");
        expect_native();
    }
    width::width_multiplier = saved_factor;
    require(manager.remove("shared territory border opacity") &&
            manager.remove("border-width fixture returns") && manager.count() == 0,
            "Border width fixture cleanup failed");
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

std::uintptr_t underlay_loop_next;
unsigned submitted_underlays;

void count_underlay(safetyhook::Context& context) noexcept {
    submitted_underlays |= 1u << context.edi;
    context.eip = underlay_loop_next;
}

void verify_smoke_underlay_guard(rf::HookManager& manager, std::uint8_t* image) {
    constexpr unsigned draw = 0x4dd8d0;
    constexpr unsigned render = 0x4dd925;
    constexpr unsigned vertices = 0xad13cc;
    constexpr unsigned faces = 0xad14ec;
    constexpr unsigned tread = 28;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    underlay_loop_next = base + 0x4ddaf5;
    relocate_fixture_operand(image, 0x4dd8dc, 0xaa0368);
    relocate_fixture_operand(image, 0x4dd8ed, 0xcbe684);
    relocate_fixture_operand(image, 0x4dd903, 0xaf3c7c);
    relocate_fixture_operand(image, 0x4dd91a, 0xed14ec);
    relocate_fixture_operand(image, 0x4dd928, 0xed13b0);
    using Draw = int(__cdecl*)();
    const auto native_draw = reinterpret_cast<Draw>(image + draw);
    const rf::HookRequest render_probe{"observe underlay submission", render,
        {image + render, image + render + 7}, rf::HookKind::mid_hook, reinterpret_cast<void*>(count_underlay)};
    manager.install("observe native underlay submission", std::span(&render_probe, 1));
    const auto render_treads = [&](int count, int indices) {
        write(image, vertices + tread, count);
        write(image, faces + tread, indices);
        submitted_underlays = 0;
        require(native_draw() == 0, "Smoke underlay guard changed the native result");
        int after{};
        std::memcpy(&after, image + faces + tread, sizeof(after));
        require(after == indices, "The underlay guard changed the native face array");
        return submitted_underlays;
    };

    require(render_treads(8001, 6) == 2, "Vanilla should submit a populated tread batch");
    const auto hooks = rf::smoke_underlay::plans(base);
    auto prior = hooks.front();
    prior.kind = rf::HookKind::guard;
    prior.destination = nullptr;
    prior.owner = "higher_priority_renderer";
    manager.install_additional("prior renderer reservation", std::span(&prior, 1));
    bool refused = false;
    try { manager.install_additional("smoke underlay guard", hooks); }
    catch (const std::runtime_error&) { refused = true; }
    require(refused && render_treads(8001, 6) == 2 && manager.remove("prior renderer reservation"),
            "An earlier reservation must keep the original rendering path and reject the complete group");
    manager.install_additional("smoke underlay guard", hooks);
    require(manager.recheck() == 0 && render_treads(7999, 6) == 2 && render_treads(8000, 6) == 2 &&
            render_treads(8001, 6) == 0 && render_treads(8001, 6) == 0 && render_treads(8000, 0) == 0,
            "The guarded traversal must skip only empty or oversized underlays");
    require(render_treads(8000, 6) == 2, "A later valid underlay must still render");
    require(manager.remove("smoke underlay guard") && render_treads(8001, 6) == 2 &&
            manager.remove("observe native underlay submission"), "Smoke underlay rollback failed");
    for (const auto& hook : hooks)
        require(std::equal(hook.expected.begin(), hook.expected.end(), image + hook.rva),
                "Smoke underlay rollback did not restore the validated native bytes");
}

void verify_coast_blend(rf::HookManager& manager, std::uint8_t* image) {
    std::array<std::byte, 0x24> tileset{};
    std::array<std::byte, 0x630> active_tileset{};
    const std::array counts{4, 4, 4, 4};
    write(tileset.data(), 0x20, active_tileset.data());
    write(active_tileset.data(), 0x218, counts.data());
    write(active_tileset.data(), 0x62c, 2);
    using Combo = int(__thiscall*)(void*, int, int, int, int);
    const auto combo = reinterpret_cast<Combo>(image + 0x47abe0);
    using Table = std::array<std::array<std::array<std::array<int, 4>, 4>, 4>, 4>;
    const auto results = [&] {
        Table result{};
        for (int first = 0; first < 4; ++first)
            for (int subtype_a = 0; subtype_a < 4; ++subtype_a)
                for (int second = 0; second < 4; ++second)
                    for (int subtype_b = 0; subtype_b < 4; ++subtype_b)
                        result[first][subtype_a][second][subtype_b] =
                            combo(tileset.data(), first, subtype_a, second, subtype_b);
        return result;
    };
    const auto stock = results();
    require(stock[0][1][1][0] == 0 && stock[1][0][0][1] == 0 &&
            stock[0][2][1][0] == 1 && stock[1][0][0][2] == 2,
            "The stock coast rule must use the active tileset's base subtype and preserve ordering");
    auto expected = stock;
    for (int a = 0; a < 4; ++a)
        for (int b = 0; b < 4; ++b) {
            expected[0][a][1][b] = 1;
            expected[1][a][0][b] = 2;
        }

    const auto plans = rf::terrain_blends::coast_any_fertile_plans();
    auto earlier = plans[3];
    earlier.kind = rf::HookKind::guard;
    earlier.replacement.clear();
    earlier.owner = "earlier_terrain_plugin";
    manager.install("earlier terrain rule", std::span(&earlier, 1));
    bool refused = false;
    try { manager.install_additional("coast transition rule", plans); }
    catch (const std::runtime_error&) { refused = true; }
    require(refused && results() == stock && manager.remove("earlier terrain rule"),
            "A conflict in the reversed blend must keep the original behavior in both directions");

    manager.install("coast transition rule", plans);
    require(manager.recheck() == 0 && results() == expected,
            "The coast blend must allow both directions while preserving every unrelated decision");
    require(manager.remove("coast transition rule") && results() == stock,
            "Coast transition rollback did not restore the stock behavior");
}

std::uintptr_t terrain_overlay_entry;
std::array<int, 3> terrain_overlay_result;

__declspec(naked) void test_terrain_overlay(int, int, int, int) {
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 0x28
        push ebx
        mov ebx, [ebp + 8]
        mov edx, [ebp + 0x0c]
        mov [ebp - 0x28], edx
        mov eax, [ebp + 0x10]
        mov [ebp - 0x18], eax
        mov eax, [ebp + 0x14]
        mov [ebp - 0x20], eax
        jmp dword ptr [terrain_overlay_entry]
    }
}

__declspec(naked) void finish_terrain_overlay() {
    __asm {
        pop ebx
        mov esp, ebp
        pop ebp
        ret
    }
}

void inspect_terrain_overlay(safetyhook::Context& context) noexcept {
    int recorded_subtype{};
    std::memcpy(&recorded_subtype, reinterpret_cast<const void*>(context.ebp - 0x28), sizeof(recorded_subtype));
    terrain_overlay_result = {static_cast<int>(context.ebx), static_cast<int>(context.edx), recorded_subtype};
    context.eip = reinterpret_cast<std::uintptr_t>(finish_terrain_overlay);
}

void verify_neighbor_blend(rf::HookManager& manager, std::uint8_t* image) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    std::array<std::byte, 0x24> tileset{};
    std::array<std::byte, 0x630> active{};
    const std::array counts{23, 2, 1};
    write(tileset.data(), 0x20, active.data());
    write(active.data(), 0x20c, 3);
    write(active.data(), 0x218, counts.data());
    write(active.data(), 0x62c, 12);
    write(image, 0xa885f0, active.data());

    const auto name = [&](const wchar_t* text, std::uint16_t size) {
        write(active.data(), 0, text);
        write(active.data(), 6, std::uint16_t{});
        write(active.data(), 8, size);
        write(active.data(), 10, std::uint8_t{1});
    };
    name(L"Dirty", 5);

    std::array<std::byte, 0x138> world{};
    constexpr int width = 4;
    constexpr int height = 3;
    std::array<std::byte, width * height * 28> tiles{};
    tiles.fill(std::byte{0xff});
    write(world.data(), 0, width);
    write(world.data(), 4, height);
    write(world.data(), 8, width * height);
    write(world.data(), 0x134, tiles.data());
    write(image, 0x8061d0, world.data());
    const auto set_tile = [&](int x, int y, std::uint8_t category, std::uint8_t subtype) {
        const auto offset = (y * width + x) * 28;
        write(tiles.data(), offset + 2, category);
        write(tiles.data(), offset + 3, subtype);
    };
    set_tile(0, 0, 0, 8);
    set_tile(1, 0, 0, 5);
    set_tile(0, 1, 0, 3);
    set_tile(1, 1, 0, 99);
    set_tile(2, 1, 0, 5);
    set_tile(2, 2, 1, 1);

    relocate_fixture_operand(image, 0x462fa4, 0xe885f0);
    relocate_fixture_operand(image, 0x462fd8, 0xe885f4);
    terrain_overlay_entry = base + 0x462fa2;
    constexpr unsigned report = 0x462fd6;
    const rf::HookRequest probe{"observe selected terrain overlay", report, {image + report, image + report + 7},
        rf::HookKind::mid_hook, reinterpret_cast<void*>(inspect_terrain_overlay)};
    manager.install("observe terrain overlay", std::span(&probe, 1));

    rf::terrain_blends::NeighborBlend blend;
    blend.tilesets.emplace(L"World");
    blend.tilesets.emplace(L"Boreal");
    blend.attach(base);
    const auto plans = blend.plans(base);
    const auto coast = rf::terrain_blends::coast_any_fertile_plans();
    auto prior = plans[3];
    prior.kind = rf::HookKind::guard;
    prior.destination = nullptr;
    prior.owner = "higher_priority_terrain";
    manager.install_additional("prior overlay reservation", std::span(&prior, 1));
    bool refused = false;
    try { manager.install_additional("neighbor blend", plans); }
    catch (const std::runtime_error&) { refused = true; }
    const auto* combo_site = image + plans.front().rva;
    require(refused && std::equal(plans.front().expected.begin(), plans.front().expected.end(), combo_site) &&
            manager.remove("prior overlay reservation"), "An overlay conflict must also keep the original acceptance path");
    manager.install_additional("neighbor blend", plans);
    manager.install_additional("independent coast blend", coast);
    using Combo = int(__thiscall*)(void*, int, int, int, int);
    const auto combo = reinterpret_cast<Combo>(image + 0x47abe0);
    const auto overlay_is = [](int category, int subtype, int x, int y, int output_category, int output_subtype) {
        test_terrain_overlay(category, subtype, x, y);
        return terrain_overlay_result == std::array{output_category, output_subtype, output_subtype};
    };
    require(combo(tileset.data(), 0, 3, 0, 8) == 0 && overlay_is(0, 8, 0, 0, 0, 7),
            "An unregistered tileset must use the original category and overlay implementations");
    name(L"World", 5);
    require(combo(tileset.data(), 0, 3, 0, 8) == 1 && combo(tileset.data(), 0, 8, 0, 3) == 2 &&
            combo(tileset.data(), 0, 3, 0, 99) == 0 && combo(tileset.data(), 0, 3, 1, 1) == 1,
            "The named rule must preserve native ordering, reject bad indices and coexist with the coast rule");
    require(overlay_is(0, 8, 0, 0, 0, 3) && overlay_is(1, 1, 0, 0, 0, 5) &&
            overlay_is(1, 1, 3, 2, 0, 5) && overlay_is(0, 2, 3, 2, 0, 1),
            "The overlay must respect rectangular bounds, radii, valid indices and lower-index ties");
    const wchar_t* body = L"!Boreal";
    write(active.data(), 0, &body);
    write(active.data(), 6, std::uint16_t{1});
    write(active.data(), 8, std::uint16_t{6});
    write(active.data(), 10, std::uint8_t{0});
    require(combo(tileset.data(), 0, 3, 0, 8) == 1, "Named selection must support the game's dynamic string storage");

    world.fill(std::byte{});
    require(overlay_is(1, 1, 0, 0, 0, 12), "A coast with no usable neighbors must use the configured coast base");
    require(manager.recheck() == 0 && manager.remove("neighbor blend") &&
            combo(tileset.data(), 0, 3, 0, 8) == 0 && combo(tileset.data(), 0, 3, 1, 1) == 1 &&
            overlay_is(0, 8, 0, 0, 0, 7) && manager.remove("independent coast blend") &&
            manager.remove("observe terrain overlay"), "Removing neighbor blending must preserve the separate coast rule");
}

struct LayoutCall {
    char operation;
    int region;
    int x;
    int y;
    friend bool operator==(const LayoutCall&, const LayoutCall&) = default;
};

std::vector<LayoutCall> layout_calls;
std::uintptr_t grow_check_site;
void* layout_world;
void* layout_map;
int stock_grow_calls;

__declspec(naked) int __fastcall invoke_point_grow_check(void*, void*, int, int, int) {
    __asm {
        push [esp+12]
        push [esp+12]
        push [esp+12]
        jmp dword ptr [grow_check_site]
    }
}

__declspec(naked) void finish_point_grow_check() { __asm ret 0x0c }

int __fastcall original_grow_check(void*, void*, int, int, int) {
    ++stock_grow_calls;
    return 0;
}

int __fastcall observe_layout_start(void* world, void*, const int* x, const int* y) {
    require(world == layout_world, "The native start writer saw the wrong world");
    layout_calls.push_back({'s', 0, *x, *y});
    return 0;
}

void __fastcall observe_layout_region(void* map, void*, int region, int x, int y, int count) {
    require(map == layout_map && count == 0, "The native region writer saw invalid arguments");
    layout_calls.push_back({'r', region, x, y});
}

int __fastcall observe_layout_point(void* map, void*, int region, int x, int y) {
    require(map == layout_map && invoke_point_grow_check(map, nullptr, region, x, y) == 1,
            "The native point writer could not place a preapproved tile");
    if (region == 1)
        require(invoke_point_grow_check(map, nullptr, region, x + 1, y) == 0,
                "A nested check for a different tile must keep native validation");
    layout_calls.push_back({'p', region, x, y});
    return 1;
}

rf::HookRequest layout_probe(std::uint8_t* image, unsigned rva, std::size_t length, std::uintptr_t destination) {
    std::vector<std::uint8_t> jump(length, 0x90);
    jump[0] = 0xe9;
    const auto relative = destination - reinterpret_cast<std::uintptr_t>(image + rva + 5);
    std::memcpy(jump.data() + 1, &relative, sizeof(relative));
    return {"probe world publication", rva, {image + rva, image + rva + length},
            rf::HookKind::bytes, nullptr, nullptr, "world_layout_fixture", "fixture", std::move(jump)};
}

__declspec(naked) int invoke_ai_spy_decision(void*, void*, int) {
    __asm {
        push ebx
        mov eax, [esp+8]
        mov ebx, [esp+12]
        mov edx, [esp+16]
        jmp eax
    }
}

__declspec(naked) void accept_ai_spy() {
    __asm {
        pop ebx
        mov eax, 1
        ret
    }
}

__declspec(naked) void reject_ai_spy() {
    __asm {
        pop ebx
        xor eax, eax
        ret
    }
}

int __fastcall caravan_wonder(void*, void*, int wonder) {
    return wonder == 0x20f;
}

int __fastcall no_caravan_bonus(void*, void*, int) {
    return 0;
}

void verify_caravan_capacity(rf::HookManager& manager, std::uint8_t* image) {
    constexpr std::uint32_t constants_slot = 0x8061e4;
    alignas(4) std::array<std::uint8_t, 0x6eec> leader{};
    alignas(4) std::array<std::uint8_t, 0xf4> encrypted{};
    alignas(4) std::array<std::uint8_t, 0x8f0> constants{};
    write(leader.data(), 0x6eb8, encrypted.data());
    write(leader.data(), 0x3f8, 3);
    write(constants.data(), 0x440, 2);
    const auto saved_constants = *reinterpret_cast<std::uintptr_t*>(image + constants_slot);
    write(image, constants_slot, constants.data());
    relocate_fixture_operand(image, 0x2dca7b, 0xc061e4);
    relocate_fixture_operand(image, 0x2dca93, 0xc061e4);
    const std::array probes{
        layout_probe(image, 0x2ebc10, 5, reinterpret_cast<std::uintptr_t>(caravan_wonder)),
        layout_probe(image, 0x2e1370, 5, reinterpret_cast<std::uintptr_t>(no_caravan_bonus)),
        layout_probe(image, 0x2db810, 5, reinterpret_cast<std::uintptr_t>(no_caravan_bonus)),
    };
    manager.install("caravan capacity fixture", probes);
    using Native = int (__thiscall *)(void*, int);
    const auto limit = reinterpret_cast<Native>(image + 0x2dca50);
    const auto set_commerce = [&](std::uint32_t level) {
        write(encrypted.data(), 0xf0, level ^ rf::caravan_capacity::epoch_key);
    };
    set_commerce(2);
    require(limit(leader.data(), 0) == 5 && limit(leader.data(), 1) == 3,
            "Stock caravan limit must add the wonder bonus and respect three city pairs");

    const auto plans = rf::caravan_capacity::plans(3);
    manager.install("earlier commerce writer", std::span(plans).first<1>());
    bool refused{};
    try { manager.install_additional("shared caravan capacity", plans); }
    catch (const std::runtime_error&) { refused = true; }
    require(refused && !manager.has_group("shared caravan capacity") &&
            limit(leader.data(), 0) == 5 && manager.remove("earlier commerce writer"),
            "A competing commerce writer must leave the entire stock rule intact");

    rf::caravan_capacity::commerce_multiplier = 3;
    manager.install("shared caravan capacity", plans);
    require(limit(leader.data(), 0) == 11 && limit(leader.data(), 1) == 3,
            "The multiplier belongs before the wonder bonus and the pair limit");
    set_commerce(40);
    require(limit(leader.data(), 0) == 99 && limit(leader.data(), 1) == 3,
            "The native absolute and route limits must still apply");
    require(manager.recheck() == 0 && manager.remove("shared caravan capacity"),
            "The caravan capacity hook must roll back");
    rf::caravan_capacity::commerce_multiplier = rf::caravan_capacity::stock_multiplier;
    set_commerce(2);
    require(limit(leader.data(), 0) == 5 && manager.remove("caravan capacity fixture"),
            "Rollback must restore the stock commerce base");
    write(image, constants_slot, saved_constants);
}

int __fastcall city_has_pyramids(void*, void*, int wonder) {
    return wonder == 0x20e;
}

int __fastcall city_has_bantu_bonus(void*, void*, int bonus) {
    return bonus == 3;
}

void verify_civic_city_capacity(rf::HookManager& manager, std::uint8_t* image) {
    constexpr std::uint32_t constants_slot = 0x8061e4;
    alignas(4) std::array<std::uint8_t, 0x6eec> leader{};
    alignas(4) std::array<std::uint8_t, 0xf0> encrypted{};
    alignas(4) std::array<std::uint8_t, 0x5a8> constants{};
    write(leader.data(), 0x6eb8, encrypted.data());
    write(constants.data(), 0x5a4, 3);
    write(constants.data(), 0x42c, 2);
    const auto saved_constants = *reinterpret_cast<std::uintptr_t*>(image + constants_slot);
    write(image, constants_slot, constants.data());
    relocate_fixture_operand(image, 0x2d615c, 0xc061e4);
    relocate_fixture_operand(image, 0x2d617b, 0xc061e4);

    const std::array probes{
        layout_probe(image, 0x2ebc10, 5, reinterpret_cast<std::uintptr_t>(city_has_pyramids)),
        layout_probe(image, 0x2e1370, 5, reinterpret_cast<std::uintptr_t>(city_has_bantu_bonus)),
    };
    manager.install("city capacity fixture", probes);
    using Native = int (__thiscall *)(void*);
    const auto limit = reinterpret_cast<Native>(image + 0x2d6130);
    const auto at_civics = [&](int level) {
        write(encrypted.data(), 0xec, static_cast<std::uint32_t>(level) ^ rf::city_capacity::epoch_key);
        return limit(leader.data());
    };
    require(at_civics(0) == 3 && at_civics(1) == 7 && at_civics(-1) == 5,
            "Stock city limits must apply the Bantu and Pyramids bonuses only at their native conditions");

    const auto plans = rf::city_capacity::plans();
    manager.install("earlier city epoch writer", std::span(plans).first<1>());
    bool refused{};
    try { manager.install_additional("shared civic city capacity", plans); }
    catch (const std::runtime_error&) { refused = true; }
    require(refused && !manager.has_group("shared civic city capacity") &&
            at_civics(1) == 7 && manager.remove("earlier city epoch writer"),
            "An earlier civic writer must keep the original city rule intact");

    rf::city_capacity::base_limits = {1, 4, 7, 11, 14, 17, 21, 24, 24};
    manager.install("shared civic city capacity", plans);
    require(at_civics(0) == 3 && at_civics(1) == 9 && at_civics(3) == 16 &&
            at_civics(7) == 29 && at_civics(8) == 29 && at_civics(40) == 29 && at_civics(-1) == 5,
            "The z38 civic table must preserve both bonuses, clamp high civics and leave negative civics alone");
    require(manager.recheck() == 0 && manager.remove("shared civic city capacity") &&
            at_civics(1) == 7 && manager.remove("city capacity fixture"),
            "Rollback must restore the stock civic city rule");
    rf::city_capacity::base_limits = {};
    write(image, constants_slot, saved_constants);
}

__declspec(naked) int invoke_ai_city_spacing(void*, void*, void*) {
    __asm {
        push ebp
        mov ebp, [esp+12]
        mov eax, [esp+16]
        jmp dword ptr [esp+8]
    }
}

__declspec(naked) void capture_ai_city_spacing() {
    __asm {
        mov eax, [ebp-8]
        pop ebp
        ret
    }
}

void verify_ai_city_spacing(rf::HookManager& manager, std::uint8_t* image) {
    namespace spacing = rf::ai_city_spacing;
    constexpr auto ai_player = 3;
    constexpr auto human_player = 6;
    constexpr auto ai_flags = spacing::leaders_rva + ai_player * spacing::leader_stride;
    constexpr auto human_flags = spacing::leaders_rva + human_player * spacing::leader_stride;
    const auto saved_ai = *reinterpret_cast<const std::uint32_t*>(image + ai_flags);
    const auto saved_human = *reinterpret_cast<const std::uint32_t*>(image + human_flags);
    write(image, ai_flags, std::uint32_t{1});
    write(image, human_flags, std::uint32_t{1 | spacing::human_flag});
    relocate_fixture_operand(image, 0x2378fb, 0xc061e4);
    const auto probe = layout_probe(image, 0x23790f, 10, reinterpret_cast<std::uintptr_t>(capture_ai_city_spacing));
    manager.install("AI city spacing fixture", std::span(&probe, 1));
    alignas(4) std::array<std::uint8_t, 0x24> frame{};
    alignas(4) std::array<std::uint8_t, 0x13c> constants{};
    const auto distance = [&](int player, int native_radius) {
        write(frame.data(), 0x20, player);
        write(constants.data(), 0x138, native_radius);
        return invoke_ai_city_spacing(image + 0x2378ff, frame.data() + 8, constants.data());
    };
    require(distance(ai_player, 24) == 24 && distance(human_player, 24) == 24,
            "The original placement store must use the loaded city radius");

    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto plans = spacing::plans(base, 1375);
    manager.install("earlier city spacing reader", std::span(plans).first<1>());
    bool refused{};
    try { manager.install_additional("shared AI city spacing", plans); }
    catch (const std::runtime_error&) { refused = true; }
    require(refused && !manager.has_group("shared AI city spacing") &&
            distance(ai_player, 24) == 24 && manager.remove("earlier city spacing reader"),
            "A competing constants reader must leave the entire stock rule intact");

    spacing::image = base;
    spacing::per_mille = 1375;
    manager.install("shared AI city spacing", plans);
    require(distance(ai_player, 24) == 33 && distance(ai_player, 25) == 34 &&
            distance(ai_player, -25) == -34 && distance(human_player, 24) == 24 &&
            distance(-1, 24) == 24 && distance(8, 24) == 24,
            "W54 must scale native AI distances by 11/8 and preserve humans and invalid players");
    require(distance(ai_player, INT32_MAX) == INT32_MAX,
            "An unrepresentable result must preserve the native distance");
    require(manager.recheck() == 0 && manager.remove("shared AI city spacing") &&
            distance(ai_player, 25) == 25 && manager.remove("AI city spacing fixture"),
            "Rollback must restore the original placement store");
    spacing::image = 0;
    spacing::per_mille = spacing::stock_per_mille;
    write(image, ai_flags, saved_ai);
    write(image, human_flags, saved_human);
}

__declspec(naked) int invoke_ai_economy_term(void*, void*) {
    __asm {
        push ebx
        mov ebx, [esp+12]
        jmp dword ptr [esp+8]
    }
}

__declspec(naked) void capture_ai_economy_term() {
    __asm {
        pop ebx
        ret
    }
}

void verify_ai_economy_divisor(rf::HookManager& manager, std::uint8_t* image) {
    namespace divisor = rf::ai_economy_divisor;
    const auto probe = layout_probe(image, 0x2c226b, 7, reinterpret_cast<std::uintptr_t>(capture_ai_economy_term));
    manager.install("AI economy divisor fixture", std::span(&probe, 1));
    alignas(4) std::array<std::uint8_t, 0x960> leader{};
    const auto term = [&](int cities, int villages, int population) {
        write(leader.data(), 0x3f8, cities);
        write(leader.data(), 0x3fc, villages);
        write(leader.data(), 0x95c, population);
        return invoke_ai_economy_term(image + 0x2c2248, leader.data());
    };
    require(term(0, 0, 1) == 7000 && term(5, 11, 1) == 437,
            "The stock division must count villages and keep a nonzero denominator");

    const auto plans = divisor::plans(8);
    manager.install("earlier AI population division", std::span(plans).last<1>());
    bool refused{};
    try { manager.install_additional("shared AI economy divisor", plans); }
    catch (const std::runtime_error&) { refused = true; }
    require(refused && !manager.has_group("shared AI economy divisor") &&
            term(5, 11, 1) == 437 && manager.remove("earlier AI population division"),
            "A competing division owner must preserve the untouched score");

    divisor::cap = 8;
    manager.install("shared AI economy divisor", plans);
    require(term(0, 0, 1) == 7000 && term(-3, 0, 1) == 7000 && term(3, 4, 1) == 1000 &&
            term(5, 3, 1) == 875 && term(5, 11, 1) == 875 && term(5, 11, -1) == -875,
            "W58 must cap cities plus villages without replacing the native signed division");
    require(manager.recheck() == 0 && manager.remove("shared AI economy divisor") &&
            term(5, 11, 1) == 437 && manager.remove("AI economy divisor fixture"),
            "Rollback must restore the original economy term");
    divisor::cap = divisor::stock_cap;
}

std::int32_t observed_planning_cap{};

void __fastcall inspect_unit_planning_cap(void* leader, void*) {
    observed_planning_cap = *reinterpret_cast<const std::int32_t*>(
        static_cast<const std::byte*>(leader) + rf::ai_unit_planning::cap_offset);
    write(leader, rf::ai_unit_planning::cap_offset, std::int32_t{-23});
}

void verify_ai_unit_planning(rf::HookManager& manager, std::uint8_t* image) {
    namespace planning = rf::ai_unit_planning;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const std::array probes{
        layout_probe(image, planning::planner_rva, 9, reinterpret_cast<std::uintptr_t>(inspect_unit_planning_cap)),
        rf::HookRequest{"return from production phase fixture", 0x2c1b3a, {0xeb, 0xa8},
                        rf::HookKind::bytes, nullptr, nullptr, "ai_unit_planning_fixture", "fixture", {0xc3, 0x90}},
    };
    manager.install("AI unit planning fixture", probes);
    alignas(4) std::array<std::uint8_t, 0x7e8> leader{};
    using Native = void (__thiscall *)(void*);
    const auto invoke = reinterpret_cast<Native>(image + planning::call_rva);
    const auto run = [&](std::int32_t city_mark, std::int32_t native_cap) {
        write(leader.data(), planning::city_mark_offset, city_mark);
        write(leader.data(), planning::cap_offset, native_cap);
        invoke(leader.data());
        std::int32_t current{};
        std::memcpy(&current, leader.data() + planning::cap_offset, sizeof(current));
        return std::pair{observed_planning_cap, current};
    };
    require(run(2, 900) == std::pair{900, -23}, "The original caller must forward without a temporary cap");

    const auto plans = planning::plans(base);
    const rf::HookRequest competing{"earlier planner owner", planning::call_rva, {0xe8, 0x66, 0x25, 0, 0},
                                    rf::HookKind::guard, nullptr, nullptr, "other_planning_rule", "fixture"};
    manager.install("earlier AI planner", std::span(&competing, 1));
    bool refused{};
    try { manager.install_additional("shared AI unit planning", plans); }
    catch (const std::runtime_error&) { refused = true; }
    require(refused && !manager.has_group("shared AI unit planning") &&
            run(2, 900) == std::pair{900, -23} && manager.remove("earlier AI planner"),
            "The earlier planner owner must preserve the native caller");

    planning::limits = {100, 150};
    planning::native_planner = reinterpret_cast<planning::Planner>(image + planning::planner_rva);
    manager.install("shared AI unit planning", plans);
    require(run(0, 900) == std::pair{250, 900} && run(-1, 900) == std::pair{250, 900} &&
            run(1, 200) == std::pair{200, 200} && run(4, 900) == std::pair{700, 900} &&
            run(INT32_MAX, 900) == std::pair{900, 900},
            "The W58 cap must use the slot mark, preserve the lower native cap and restore it");
    require(manager.recheck() == 0 && manager.remove("shared AI unit planning") &&
            run(2, 900) == std::pair{900, -23} && manager.remove("AI unit planning fixture"),
            "Rollback must restore the original production call");
    planning::native_planner = nullptr;
    planning::limits = {};
}

__declspec(naked) std::uint64_t invoke_ai_trainer_age(void*, void*, int, int) {
    __asm {
        push esi
        push edi
        mov eax, [esp+16]
        mov esi, [esp+20]
        mov edi, [esp+24]
        jmp dword ptr [esp+12]
    }
}

__declspec(naked) void capture_ai_trainer_age() {
    __asm {
        mov eax, edi
        mov edx, ecx
        pop edi
        pop esi
        ret
    }
}

__declspec(naked) int invoke_ai_dock_age(void*, void*, int) {
    __asm {
        mov eax, [esp+8]
        mov ecx, [esp+12]
        jmp dword ptr [esp+4]
    }
}

__declspec(naked) void accept_ai_dock() {
    __asm {
        mov eax, 1
        ret
    }
}

__declspec(naked) void reject_ai_dock() {
    __asm {
        xor eax, eax
        ret
    }
}

__declspec(naked) int invoke_ai_training_batch(void*, int) {
    __asm {
        mov eax, [esp+8]
        jmp dword ptr [esp+4]
    }
}

__declspec(naked) void capture_ai_training_batch() {
    __asm {
        mov eax, ecx
        ret
    }
}

void verify_ai_training_limits(rf::HookManager& manager, std::uint8_t* image) {
    namespace training = rf::ai_training_limits;
    const std::array probes{
        layout_probe(image, 0x2c30d6, 5, reinterpret_cast<std::uintptr_t>(capture_ai_trainer_age)),
        layout_probe(image, 0x2c3240, 6, reinterpret_cast<std::uintptr_t>(accept_ai_dock)),
        layout_probe(image, 0x2c3fbe, 5, reinterpret_cast<std::uintptr_t>(reject_ai_dock)),
        layout_probe(image, 0x2cba5d, 10, reinterpret_cast<std::uintptr_t>(capture_ai_training_batch)),
    };
    manager.install("AI training fixtures", probes);
    alignas(4) std::array<std::uint8_t, 0xe0> encrypted{};
    write(encrypted.data(), 0xdc, std::uint32_t{2} ^ training::age_key);
    const auto trainer = [&](int count) {
        const auto result = invoke_ai_trainer_age(image + 0x2c30bb, encrypted.data(), count, 10);
        return std::pair{static_cast<std::uint32_t>(result >> 32), static_cast<std::uint32_t>(result)};
    };
    const auto dock = [&](int count) { return invoke_ai_dock_age(image + 0x2c322d, encrypted.data(), count); };
    const auto batch = [&](int affordable) { return invoke_ai_training_batch(image + 0x2cbb9d, affordable); };
    require(trainer(1) == std::pair{2U, 1000U} && trainer(2) == std::pair{2U, 10U} &&
            dock(2) == 1 && dock(3) == 0 && batch(30) == 7,
            "The native trainer preference, dock threshold and batch ceiling must remain testable");

    const auto facilities = training::facility_plans(3);
    manager.install("earlier AI dock owner", std::span(facilities).last<1>());
    bool refused{};
    try { manager.install_additional("shared AI training facilities", facilities); }
    catch (const std::runtime_error&) { refused = true; }
    require(refused && !manager.has_group("shared AI training facilities") &&
            trainer(2) == std::pair{2U, 10U}, "A dock conflict must leave both facility sites native");

    manager.install("shared AI training batches", training::batch_plans(21));
    require(batch(0) == 0 && batch(5) == 5 && batch(16) == 16 && batch(30) == 21,
            "The independent batch limit must retain the native affordability minimum");
    require(manager.remove("earlier AI dock owner"), "The earlier dock owner must remain removable");

    training::facility_multiplier = 3;
    manager.install("shared AI training facilities", facilities);
    require(trainer(3) == std::pair{6U, 1000U} && trainer(4) == std::pair{6U, 10U} &&
            dock(6) == 1 && dock(7) == 0 && batch(30) == 21,
            "Both facility paths must triple the age operand without changing the batch rule");
    require(manager.recheck() == 0 && manager.remove("shared AI training facilities") &&
            trainer(2) == std::pair{2U, 10U} && dock(3) == 0 && batch(30) == 21 &&
            manager.remove("shared AI training batches") && batch(30) == 7 &&
            manager.remove("AI training fixtures"), "Each training rule must roll back independently");
    training::facility_multiplier = training::stock_facility_multiplier;
}

__declspec(naked) void complete_army_join_fixture() {
    __asm {
        pop esi
        pop ebx
        mov esp, ebp
        pop ebp
        mov eax, 37
        ret
    }
}

__declspec(naked) int invoke_local_army_filter(void*, void*, int) {
    __asm {
        push esi
        mov esi, [esp+12]
        mov eax, [esp+16]
        jmp dword ptr [esp+8]
    }
}

__declspec(naked) void accept_local_army_fixture() {
    __asm {
        pop esi
        mov eax, 1
        ret
    }
}

__declspec(naked) void reject_local_army_fixture() {
    __asm {
        pop esi
        xor eax, eax
        ret
    }
}

unsigned detached_army_normalizations{};
__declspec(naked) void finish_detached_army_normalize() {
    __asm {
        inc dword ptr [detached_army_normalizations]
        movzx eax, word ptr [ebx + 96h]
        mov dword ptr [ebx + 10h], eax
        pop ebx
        mov esp, ebp
        pop ebp
        ret
    }
}

int __fastcall surviving_group_leader(const std::byte* group, void*, int*) {
    return *reinterpret_cast<const std::int16_t*>(group + 0x8cc);
}
int __fastcall surviving_group_speed(const void*, void*) { return 600; }

void verify_ai_army_detach(rf::HookManager& manager, std::uint8_t* image) {
    constexpr std::pair<unsigned, unsigned> operands[]{
        {0x314128,0xc0618c}, {0x314149,0xc0aec0}, {0x314159,0x46ceb0}, {0x31417c,0xc0aec0},
        {0x31419b,0xc0aec0}, {0x3141b6,0xc0618c}, {0x314223,0xc0618c}, {0x31423d,0xc0aec0},
        {0x3142e0,0xc061ec}, {0x314319,0xc0aec0}, {0x313e8e,0xc061ec},
        {0x2f8b6e,0xe85f20}, {0x2f8bd9,0xe85f20},
        {0x7417e8,0x41e0e0}, {0x7418b8,0x46ceb0}, {0x747c44,0x714110},
    };
    for (const auto& [rva, va] : operands) relocate_fixture_operand(image, rva, va);

    const auto host = reinterpret_cast<std::uintptr_t>(image);
    std::array<std::byte, 0x900> game{};
    std::array<std::byte, 0x138> world{};
    std::array<std::byte, 0x1c> cell{};
    std::array<std::byte, 0x200> objects{};
    std::array<std::byte, 0x9d4 * 3> groups{};
    std::array<std::byte, 0x98> army{};
    std::array<std::byte, 0x2c0> type{};
    std::array<std::array<std::byte, 0xe4>, 4> units{};
    std::array<const void*, 4> unit_table{};
    std::array<const void*, 16> army_table{army.data()};
    std::array<const void*, 414> type_table{};
    type_table[309] = type.data();
    write(type.data(), 0, host + 0x741fd4);
    write(type.data(), 4, 309);
    write(type.data(), 0x218, 2);
    const auto set_unit = [&](int slot, int group, int previous, int next) {
        auto* entry = units[slot].data();
        unit_table[slot] = entry;
        write(entry, 0, host + 0x7417d0);
        write(entry, 8, std::uint8_t{1});
        write(entry, 0xa, static_cast<std::int16_t>(slot));
        write(entry, 0x10, std::uint32_t{0x63637});
        write(entry, 0x14, std::uint32_t{0x63637});
        write(entry, 0x18, type.data());
        write(entry, 0x30, static_cast<std::uint16_t>(100 + slot));
        write(entry, 0x80, static_cast<std::int16_t>(group));
        write(entry, 0x82, std::int16_t{-1});
        write(entry, 0x8e, static_cast<std::int16_t>(previous));
        write(entry, 0x90, static_cast<std::int16_t>(next));
        write(entry, 0xdc, std::uint32_t{0x1234});
    };
    const auto set_group = [&](int id, std::initializer_list<std::int16_t> slots) {
        auto* entry = groups.data() + id * 0x9d4;
        write(entry, 0, host + 0x747c34);
        write(entry, 4, id);
        write(entry, 8, 0);
        write(entry, 0xc, static_cast<int>(slots.size()));
        std::memcpy(entry + 0x8cc, slots.begin(), slots.size() * sizeof(std::int16_t));
    };
    set_unit(0, 0, -1, 1);
    set_unit(1, 0, 0, -1);
    set_unit(2, 0, -1, -1);
    set_unit(3, 1, -1, -1);
    set_group(0, {0, 1, 2});
    set_group(1, {3});
    write(army.data(), 0, std::int16_t{1});
    write(army.data(), 0x54, 0);
    write(army.data(), 0x58, 1);
    write(army.data(), 0x96, std::int16_t{2});
    write(game.data(), 0x550, 901);
    write(game.data(), 0x558, 1);
    write(world.data(), 0, 1);
    write(world.data(), 4, 1);
    write(world.data(), 8, 1);
    write(world.data(), 0x134, cell.data());
    write(objects.data(), 0x8, 4);
    write(objects.data(), 0xc, 4);
    write(objects.data(), 0x14, unit_table.data());
    write(objects.data(), 0x15c, 4);
    write(objects.data(), 0x1f4, 1);

    struct Saved { unsigned rva; std::uint32_t value; };
    std::vector<Saved> saved;
    const auto mapped = [&](unsigned rva, std::uint32_t value) {
        saved.push_back({rva, *reinterpret_cast<const std::uint32_t*>(image + rva)});
        write(image, rva, value);
    };
    const auto point = [&](unsigned rva, const void* value) { mapped(rva, reinterpret_cast<std::uintptr_t>(value)); };
    point(0x806188, world.data());
    point(0x80618c, objects.data());
    point(0x8061e8, game.data());
    point(0x8061ec, game.data());
    mapped(0xa3a390, 1);
    mapped(0xa3a398, 0);
    const auto list = [&](unsigned rva, int count, const void* entries) {
        mapped(rva + 4, count);
        mapped(rva + 8, count);
        point(rva + 0x10, entries);
    };
    list(0x809700, 16, army_table.data());
    list(0xa85f10, 512, groups.data());
    list(0x80aeb0, 4, unit_table.data());
    list(0x80a264, 414, type_table.data());
    // Types::Types puts its own vtable before the PtrArray<Type> list.
    point(0xa85dc8, image + 0x744660);
    point(0xa85dcc, image + 0x743eec);
    list(0xa85dcc, 414, type_table.data());
    point(0x8061fc, image + 0x80a264);

    const std::array probes{
        layout_probe(image, 0x2f9b59, 9, reinterpret_cast<std::uintptr_t>(finish_detached_army_normalize)),
        layout_probe(image, 0x30ccb0, 5, reinterpret_cast<std::uintptr_t>(surviving_group_leader)),
        layout_probe(image, 0x20aae0, 5, reinterpret_cast<std::uintptr_t>(surviving_group_speed)),
    };
    manager.install_additional("army detach fixture leaf probes", probes);
    detached_army_normalizations = 0;
    struct Attempt { RONModBaseGarrisonObjectV1 captain; std::uint32_t result; };
    {
        std::uint32_t army_count{}, member_count{};
        require(rf::SimulationDispatch::read_player_army_snapshot(0, -1, 0, nullptr, 0, &army_count,
                    nullptr, 0, &member_count) == RONMODBASE_SIMULATION_UNITS_UNAVAILABLE,
                "Army snapshots require an admitted live callback");
        const auto inspect = [](void* data, std::int32_t) noexcept {
            std::uint32_t armies{}, members{};
            using Dispatch = rf::SimulationDispatch;
            require(Dispatch::read_player_army_snapshot(0, -1, 0, nullptr, 0, &armies, nullptr, 0, &members) ==
                        RONMODBASE_SIMULATION_UNITS_OK && armies == 1 && members == 4,
                    "Query active armies and their uncontained unit snapshot");
            std::array<RONModBaseSimulationArmyV1, 16> rows{};
            std::array<RONModBaseSimulationArmyMemberV1, 4> units{};
            rows[0].owner = 77;
            units[0].army_slot = 77;
            require(Dispatch::read_player_army_snapshot(0, -1, 0, rows.data(), 16, &armies, units.data(), 3, &members) ==
                        RONMODBASE_SIMULATION_UNITS_BUFFER_TOO_SMALL && rows[0].owner == 77 &&
                        units[0].army_slot == 77 && members == 4,
                    "Insufficient membership storage must preserve both output arrays");
            require(Dispatch::read_player_army_snapshot(0, -1, 0, rows.data(), 16, &armies, units.data(), 4, &members) ==
                        RONMODBASE_SIMULATION_UNITS_OK && rows[0].owner == 0 && rows[0].army_slot == 0 &&
                        units[0].group_slot == 0 && units[3].group_slot == 1 &&
                        units[0].army_slot == 0 && units[0].unit.object_uid == 100,
                    "Return verified owner, group, army and unit identities");
            require(Dispatch::read_player_army_snapshot(0, 0, 0, nullptr, 0, &armies, nullptr, 0, &members) ==
                        RONMODBASE_SIMULATION_UNITS_OK && armies == 1 && !members,
                    "Filtering aircraft from membership must not filter the army states");
            require(Dispatch::read_player_army_snapshot(8, -1, 0, nullptr, 0, &armies, nullptr, 0, &members) ==
                        RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT && !armies && !members,
                    "Reject neutral owners outside the regular army tables");
            auto* const group = static_cast<std::byte*>(data);
            group[0x4a] = std::byte{1};
            rows[0].owner = 77;
            units[0].army_slot = 77;
            const auto corrupt = Dispatch::read_player_army_snapshot(0, -1, 0,
                rows.data(), 16, &armies, units.data(), 4, &members);
            group[0x4a] = std::byte{};
            require(corrupt == RONMODBASE_SIMULATION_UNITS_UNAVAILABLE && !armies && !members &&
                    rows[0].owner == 77 && units[0].army_slot == 77,
                    "Reject a foreign group owner without publishing partial arrays");
            write(group, 0x8cc, std::int16_t{7});
            const auto stale = Dispatch::read_player_army_snapshot(0, -1, 0,
                rows.data(), 16, &armies, units.data(), 4, &members);
            write(group, 0x8cc, std::int16_t{0});
            require(stale == RONMODBASE_SIMULATION_UNITS_UNAVAILABLE && !armies && !members &&
                    rows[0].owner == 77 && units[0].army_slot == 77,
                    "Reject a stale unit-to-group link when the group no longer lists that unit");
            return true;
        };
        require(rf::SimulationDispatch::apply_command(host, rf::SimulationDispatch::command_world(host), inspect, groups.data()),
                "Read the native army fixture under the shared simulation callback");
        write(image, 0xa3a390, 5u);
        require(rf::SimulationDispatch::apply_command(host, rf::SimulationDispatch::command_world(host), inspect, groups.data()),
                "Human owners use the same read-only army snapshot");
        write(image, 0xa3a390, 1u);
    }
    const auto attempt = [&](int slot, unsigned uid) {
        Attempt state{{0, slot, uid}, RONMODBASE_ARMY_SQUAD_INVALID_ARGUMENT};
        const auto execute = [](void* data, std::int32_t) noexcept {
            auto& current = *static_cast<Attempt*>(data);
            current.result = rf::SimulationDispatch::detach_ai_land_army_squad(&current.captain,
                RONMODBASE_ARMY_DETACH_FIXED_WING_ONLY);
            return true;
        };
        require(rf::SimulationDispatch::apply_command(host, rf::SimulationDispatch::command_world(host), execute, &state),
            "Admit the mapped army detachment under the live simulation frame");
        return state.result;
    };
    const auto unit_group = [&](int slot) { return *reinterpret_cast<const std::int16_t*>(units[slot].data() + 0x80); };
    const auto group_count = [&](int group) { return *reinterpret_cast<const int*>(groups.data() + 0x9d4 * group + 0xc); };
    require(attempt(0, 999) == RONMODBASE_ARMY_SQUAD_NOT_MEMBER && group_count(0) == 3,
        "An obsolete identity cannot remove a refreshed unit");
    write(image, 0xa3a390, 5u);
    require(attempt(0, 100) == RONMODBASE_ARMY_SQUAD_UNAVAILABLE && group_count(0) == 3,
        "Human army memberships remain outside this AI service");
    write(image, 0xa3a390, 1u);
    type[0x2b4] = std::byte{0x20};
    require(attempt(0, 100) == RONMODBASE_ARMY_SQUAD_NOT_MEMBER && group_count(0) == 3,
        "Helicopters remain under the native army policy");
    type[0x2b4] = std::byte{0};
    write(army.data(), 0x58, 0);
    require(attempt(0, 100) == RONMODBASE_ARMY_SQUAD_UNAVAILABLE && group_count(0) == 3,
        "A contradictory army roster must be refused before calling the native mutation");
    write(army.data(), 0x58, 1);

    require(attempt(0, 100) == RONMODBASE_ARMY_SQUAD_DETACHED && detached_army_normalizations == 1 &&
            group_count(0) == 1 && unit_group(0) == -1 && unit_group(1) == -1 && unit_group(2) == 0,
        "The real Group::kill removes both squad members and leaves the other captain");
    require(attempt(3, 103) == RONMODBASE_ARMY_SQUAD_DETACHED && detached_army_normalizations == 2 &&
            group_count(1) == 0 && unit_group(3) == -1 &&
            *reinterpret_cast<const std::int16_t*>(army.data() + 0x96) == 1,
        "The real Army::remove_group must unlink the last member's group before Group::clear");
    require(attempt(2, 102) == RONMODBASE_ARMY_SQUAD_DETACHED && detached_army_normalizations == 3 &&
            group_count(0) == 0 && unit_group(2) == -1 &&
            *reinterpret_cast<const std::int16_t*>(army.data() + 0x96) == 0 &&
            *reinterpret_cast<const std::int16_t*>(army.data()) == 1,
        "Unlink the final group while leaving the empty army to the ordinary lifecycle");
    require(std::ranges::all_of(units, [](const auto& item) {
        return *reinterpret_cast<const std::uint32_t*>(item.data() + 0xdc) == 0x1234;
    }), "Detachment preserves native unit orders");
    require(manager.remove("army detach fixture leaf probes"), "Restore the army normalization fixture");
    for (auto it = saved.rbegin(); it != saved.rend(); ++it) write(image, it->rva, it->value);
}

void verify_army_admission(rf::HookManager& manager, std::uint8_t* image) {
    namespace admission = rf::army_admission;
    const std::array probes{
        layout_probe(image, 0x1f7746, 8, reinterpret_cast<std::uintptr_t>(complete_army_join_fixture)),
        layout_probe(image, 0x2f33d4, 6, reinterpret_cast<std::uintptr_t>(accept_local_army_fixture)),
        layout_probe(image, 0x2f34c4, 5, reinterpret_cast<std::uintptr_t>(reject_local_army_fixture)),
    };
    manager.install("army admission fixtures", probes);
    alignas(4) std::array<std::uint8_t, 0x1c> unit{};
    alignas(4) std::array<std::uint8_t, 0x2b8> type{};
    alignas(4) std::array<std::uint8_t, 8> army{};
    const auto join = reinterpret_cast<admission::Join>(image + admission::join_rva);
    const auto aircraft = [&](std::uint32_t domain, std::uint32_t flags) {
        write(unit.data(), rf::unit_domains::object_type_offset, type.data());
        write(type.data(), rf::unit_domains::domain_offset, domain);
        write(type.data(), rf::unit_domains::unit_flags_offset, flags);
        return join(unit.data());
    };
    const auto local = [&](int difficulty, std::uint32_t status) {
        write(army.data(), 4, status);
        return invoke_local_army_filter(image + 0x2f33c5, army.data(), difficulty);
    };
    require(aircraft(rf::unit_domains::air_domain, 0) == 37 && local(2, 0) == 0 &&
            local(3, 0) == 1 && local(2, 1) == 1,
            "The native fixture must expose the original join and local difficulty bypass");

    const auto air = admission::plans(RONMODBASE_ARMY_ADMISSION_EXCLUDE_FIXED_WING);
    const auto gathering = admission::plans(RONMODBASE_ARMY_ADMISSION_LOCAL_GATHERING_ONLY);
    const rf::HookRequest competing{"earlier unit join owner", admission::join_rva,
        {0x55, 0x8b, 0xec, 0x51, 0x53, 0x56}, rf::HookKind::guard, nullptr, nullptr, "other_unit_join", "fixture"};
    manager.install("earlier army admission", std::span(&competing, 1));
    bool refused{};
    try { manager.install_additional("shared fixed-wing restriction", air); }
    catch (const std::runtime_error&) { refused = true; }
    require(refused && !manager.has_group("shared fixed-wing restriction") && !admission::original_join &&
            aircraft(rf::unit_domains::air_domain, 0) == 37, "A competing unit join owner must preserve the native entry");

    manager.install("shared local gathering", gathering);
    require(local(2, 0) == 0 && local(3, 0) == 0 && local(4, 2) == 0 && local(4, 3) == 1,
            "The local search must always require bit zero of the army status");
    require(manager.remove("earlier army admission"), "The earlier unit join claim must remain removable");

    manager.install("shared fixed-wing restriction", air);
    require(admission::original_join && aircraft(rf::unit_domains::air_domain, 0) == -1 &&
            aircraft(rf::unit_domains::air_domain, rf::unit_domains::helicopter_flag) == 37 &&
            aircraft(0, 0) == 37 && aircraft(1, 0) == 37,
            "The fixed-wing restriction must preserve helicopter, land and naval join calls");
    write(unit.data(), rf::unit_domains::object_type_offset, std::uintptr_t{0});
    require(join(unit.data()) == 37 && manager.recheck() == 0,
            "The missing-type path must still use the original entry");
    require(manager.remove("shared fixed-wing restriction") && !admission::original_join &&
            aircraft(rf::unit_domains::air_domain, 0) == 37 && local(4, 0) == 0 &&
            manager.remove("shared local gathering") && local(4, 0) == 1 &&
            manager.remove("army admission fixtures"),
            "Each army admission rule must roll back independently");
}

void* observed_ai_gather_building{};
int observed_ai_gather_x{}, observed_ai_gather_y{}, observed_ai_gather_action{}, observed_ai_gather_queue{};

__declspec(naked) void complete_gather_point_fixture() {
    __asm {
        mov observed_ai_gather_building, ecx
        mov eax, [ebp + 8]
        mov observed_ai_gather_x, eax
        mov eax, [ebp + 0x0c]
        mov observed_ai_gather_y, eax
        mov eax, [ebp + 0x10]
        mov observed_ai_gather_action, eax
        mov eax, [ebp + 0x14]
        mov observed_ai_gather_queue, eax
        mov esp, ebp
        pop ebp
        ret 16
    }
}

void verify_ai_gather_points(rf::HookManager& manager, std::uint8_t* image) {
    namespace gather = rf::ai_gather_points;
    const auto plan = gather::plan();
    const auto probe = layout_probe(image, gather::add_point_rva + 5, 5,
        reinterpret_cast<std::uintptr_t>(complete_gather_point_fixture));
    manager.install("stock gather point fixture", std::span(&probe, 1));
    alignas(4) std::array<std::uint8_t, 0x1c> building{};
    alignas(4) std::array<std::uint8_t, 8> type{};
    const auto run = reinterpret_cast<gather::AddPoint>(image + gather::add_point_rva);
    constexpr auto leader = 0xa3a390;
    const auto previous_flags = *reinterpret_cast<const std::uint32_t*>(image + leader);
    const auto order = [&](std::uint32_t flags, std::uint8_t owner, int type_id, int queue) {
        write(image, leader, flags);
        write(building.data(), 9, owner);
        write(building.data(), 0x18, type_id < 0 ? nullptr : type.data());
        write(type.data(), 4, type_id);
        observed_ai_gather_building = nullptr;
        run(building.data(), 100, -205, 3, queue);
        if (!observed_ai_gather_building) return false;
        require(observed_ai_gather_building == building.data() && observed_ai_gather_x == 100 &&
                observed_ai_gather_y == -205 && observed_ai_gather_action == 3 && observed_ai_gather_queue == queue,
                "Non-filtered gather points must preserve their building and all four stack arguments");
        return true;
    };
    require(order(1, 0, 447, 2), "The native fixture must accept an AI Airbase before installing the filter");

    auto earlier = plan;
    earlier.destination = nullptr;
    earlier.original_out = nullptr;
    earlier.kind = rf::HookKind::guard;
    earlier.owner = "fixture";
    manager.install("earlier gather point owner", std::span(&earlier, 1));
    bool refused{};
    try { manager.install_additional("shared gather point filter", std::span(&plan, 1)); }
    catch (const std::runtime_error&) { refused = true; }
    require(refused && !gather::original_add_point && order(1, 0, 447, 2) &&
            manager.remove("earlier gather point owner"), "A prior hook claim must leave native gather points active");

    gather::image = reinterpret_cast<std::uintptr_t>(image);
    gather::blocked_types = {447, 1000};
    gather::prepare_diagnostic_type(447);
    gather::prepare_diagnostic_type(1000);
    static_assert(sizeof(RONModBaseAiGatherPointDiagnosticsV1) == 8);
    RONModBaseAiGatherPointDiagnosticsV1 totals{999};
    require(!gather::read_diagnostics(0, 447, &totals, sizeof(totals)) && totals.blocked == 999,
        "An inactive filter leaves diagnostics output untouched");
    const auto baseline = gather::diagnostics.at(447).owners[0].load();
    const auto other_type_baseline = gather::diagnostics.at(1000).owners[0].load();
    manager.install("shared gather point filter", std::span(&plan, 1));
    require(!order(1, 0, 447, 0) && !order(1, 0, 447, 2) && !order(1, 0, 1000, 2) &&
            order(5, 0, 447, 2) && order(0, 0, 447, 2) && order(1, 8, 447, 2) &&
            order(1, 0, 446, 2) && order(1, 0, -1, 2),
            "Only the configured building types of active AI owners must bypass new gather points");
    require(gather::read_diagnostics(0, 447, &totals, sizeof(totals)) && totals.blocked == baseline + 2 &&
        gather::read_diagnostics(0, 1000, &totals, sizeof(totals)) && totals.blocked == other_type_baseline + 1,
        "Count exact blocked types once, excluding human/inactive/unconfigured native passes");
    gather::prepare_diagnostic_type(447);
    require(gather::read_diagnostics(0, 447, &totals, sizeof(totals)) && totals.blocked == baseline + 2,
        "Repeated claims retain process totals");
    const auto previous_owner1_flags = *reinterpret_cast<const std::uint32_t*>(image + leader + 0x6eec);
    const auto owner1_baseline = gather::diagnostics.at(447).owners[1].load();
    write(image, leader + 0x6eec, 1u);
    require(!order(1, 1, 447, 0) && gather::read_diagnostics(1, 447, &totals, sizeof(totals)) &&
        totals.blocked == owner1_baseline + 1 && gather::read_diagnostics(0, 447, &totals, sizeof(totals)) &&
        totals.blocked == baseline + 2, "Keep blocked counts separate for each owner");
    write(image, leader + 0x6eec, previous_owner1_flags);
    totals.blocked = 999;
    require(!gather::read_diagnostics(-1, 447, &totals, sizeof(totals)) &&
        !gather::read_diagnostics(8, 447, &totals, sizeof(totals)) &&
        !gather::read_diagnostics(0, 446, &totals, sizeof(totals)) &&
        !gather::read_diagnostics(0, 447, &totals, sizeof(totals) - 1) &&
        !gather::read_diagnostics(0, 447, nullptr, sizeof(totals)) && totals.blocked == 999,
        "Invalid and unregistered gather diagnostic requests do not publish partial output");
    require(manager.recheck() == 0 && manager.remove("shared gather point filter") && !gather::original_add_point &&
            order(1, 0, 447, 2) && manager.remove("stock gather point fixture"),
            "Removing the filter must restore the original gather point entry");
    require(!gather::read_diagnostics(0, 447, &totals, sizeof(totals)) && totals.blocked == 999,
        "Removed filters stop publishing without resetting process counters");
    write(image, leader, previous_flags);
    gather::blocked_types.clear();
    gather::image = 0;
}

__declspec(naked) void complete_think_attack_fixture() {
    __asm {
        mov esp, ebp
        pop ebp
        mov eax, 37
        ret
    }
}

void verify_autonomous_targeting(rf::HookManager& manager, std::uint8_t* image) {
    namespace targeting = rf::autonomous_targeting;
    namespace domains = rf::unit_domains;
    const auto plan = targeting::plan();
    const auto finish = reinterpret_cast<std::uintptr_t>(complete_think_attack_fixture);
    const auto probe = layout_probe(image, targeting::think_attack_rva + 6, 11, finish);
    manager.install("stock think attack fixture", std::span(&probe, 1));
    alignas(4) std::array<std::uint8_t, 0x1c> unit{};
    alignas(4) std::array<std::uint8_t, 0x2b8> type{};
    const auto run = reinterpret_cast<targeting::ThinkAttack>(image + targeting::think_attack_rva);
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto previous_flags = *reinterpret_cast<const std::uint32_t*>(image + targeting::leaders_rva);
    const auto aircraft = [&](std::uint32_t leader_flags, std::uint8_t owner, std::uint32_t domain, std::uint32_t flags) {
        write(image, targeting::leaders_rva, leader_flags);
        write(unit.data(), 9, owner);
        write(unit.data(), domains::object_type_offset, type.data());
        write(type.data(), domains::domain_offset, domain);
        write(type.data(), domains::unit_flags_offset, flags);
        return run(unit.data());
    };
    require(aircraft(1, 0, domains::air_domain, 0) == 37, "The original attacker must return its own result");

    auto earlier = plan;
    earlier.destination = nullptr;
    earlier.original_out = nullptr;
    earlier.kind = rf::HookKind::guard;
    earlier.owner = "fixture";
    manager.install("earlier autonomous attack owner", std::span(&earlier, 1));
    bool refused{};
    try { manager.install_additional("shared autonomous targeting", std::span(&plan, 1)); }
    catch (const std::runtime_error&) { refused = true; }
    require(refused && !targeting::original_think_attack && aircraft(1, 0, domains::air_domain, 0) == 37 &&
            manager.remove("earlier autonomous attack owner"), "A prior hook claim must leave stock targeting active");

    targeting::image = base;
    manager.install("shared autonomous targeting", std::span(&plan, 1));
    require(aircraft(1, 0, domains::air_domain, 0) == 0 && aircraft(5, 0, domains::air_domain, 0) == 37 &&
            aircraft(0, 0, domains::air_domain, 0) == 37 && aircraft(1, 8, domains::air_domain, 0) == 37 &&
            aircraft(1, 0, domains::air_domain, domains::helicopter_flag) == 37 &&
            aircraft(1, 0, 1, 0) == 37 && aircraft(1, 0, 0, 0) == 37,
            "Only fixed-wing units of active AI owners must bypass the native decision");
    aircraft(1, 0, domains::air_domain, 0);
    write(unit.data(), domains::object_type_offset, std::uintptr_t{0});
    require(run(unit.data()) == 37 && manager.recheck() == 0 &&
            manager.remove("shared autonomous targeting") && !targeting::original_think_attack &&
            aircraft(1, 0, domains::air_domain, 0) == 37 && manager.remove("stock think attack fixture"),
            "The missing-type and rollback paths must preserve original targeting");
    write(image, targeting::leaders_rva, previous_flags);
    targeting::image = 0;
}

__declspec(naked) int invoke_army_target_fixture(void*, rf::army_targeting::Target*, void*, std::uintptr_t, int) {
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 0x60
        mov eax, [ebp + 4]
        mov [ebp - 0x5c], eax
        mov eax, [ebp + 0x14]
        mov [ebp + 4], eax
        mov eax, [ebp + 0x0c]
        mov edx, [eax]
        mov [ebp - 0x34], edx
        mov edx, [eax + 4]
        mov [ebp - 0x28], edx
        mov eax, [ebp + 0x18]
        mov [ebp - 0x58], eax
        mov eax, [ebp + 0x10]
        mov [ebp - 4], eax
        jmp dword ptr [ebp + 8]
    }
}

__declspec(naked) void finish_army_target_fixture() {
    __asm {
        mov ecx, [ebp + 0x0c]
        mov edx, [ebp - 0x34]
        mov [ecx], edx
        mov edx, [ebp - 0x28]
        mov [ecx + 4], edx
        mov edx, [ebp - 0x5c]
        mov [ebp + 4], edx
        mov esp, ebp
        pop ebp
        ret
    }
}

__declspec(naked) void accept_army_target_fixture() {
    __asm {
        mov eax, 1
        jmp finish_army_target_fixture
    }
}

__declspec(naked) void retry_army_target_fixture() {
    __asm {
        xor eax, eax
        jmp finish_army_target_fixture
    }
}

int __fastcall fixture_army_target_hits(void*, void*, int) {
    return 100;
}

void verify_army_targeting(rf::HookManager& manager, std::uint8_t* image) {
    namespace targeting = rf::army_targeting;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const std::array probes{
        layout_probe(image, 0x2f8234, 7, reinterpret_cast<std::uintptr_t>(accept_army_target_fixture)),
        layout_probe(image, 0x2f820d, 7, reinterpret_cast<std::uintptr_t>(retry_army_target_fixture)),
    };
    manager.install("army target fixture", probes);

    alignas(4) std::array<std::uint8_t, 0x138> world{};
    alignas(4) std::array<std::uint8_t, 0x200> objects{};
    alignas(4) std::array<std::uint8_t, 64 * 0x1c> tiles{};
    alignas(4) std::array<std::array<std::uint8_t, 0x9d4>, 2> groups{};
    alignas(4) std::array<std::array<std::uint8_t, 0xa0>, 2> armies{};
    alignas(4) std::array<std::array<std::uint8_t, 0x80>, 5> entries{};
    const std::array source_armies{armies[0].data()};
    const std::array allied_armies{armies[1].data()};
    const auto source_army = source_armies.front();
    const auto allied_army = allied_armies.front();
    const std::array<std::uint8_t*, 1> source_entries{entries[0].data()};
    const std::array<std::uint8_t*, 1> allied_entries{entries[1].data()};
    const std::array<std::uint8_t*, 4> enemy_entries{entries[4].data(), nullptr, entries[2].data(), entries[3].data()};

    auto bind = [](auto* descriptor, int count, const void* table) {
        write(descriptor, 4, count);
        write(descriptor, 8, count);
        write(descriptor, 0x10, table);
    };
    bind(objects.data() + 4, 1, source_entries.data());
    bind(objects.data() + 4 + 0x1c, 1, allied_entries.data());
    bind(objects.data() + 4 + 0x38, 4, enemy_entries.data());
    std::array<std::uint8_t, 0x38> saved_army_lists{};
    std::array<std::uint8_t, 0x1c> saved_group_list{};
    std::memcpy(saved_army_lists.data(), image + 0x809700, saved_army_lists.size());
    std::memcpy(saved_group_list.data(), image + 0xa85f10, saved_group_list.size());
    bind(image + 0x809700, 1, source_armies.data());
    bind(image + 0x80971c, 1, allied_armies.data());
    bind(image + 0xa85f10, 2, groups.data());

    const auto old_world = targeting::read<std::uintptr_t>(base + 0x8061d0);
    const auto old_objects = targeting::read<std::uintptr_t>(base + 0x80618c);
    const auto old_first_building = targeting::read<int>(base + 0x8ab300);
    const auto old_object_end = targeting::read<int>(base + 0x8ab304);
    write(image, 0x8061d0, world.data());
    write(image, 0x80618c, objects.data());
    write(image, 0x8ab300, 2);
    write(image, 0x8ab304, 4);
    write(world.data(), 0, 64);
    write(world.data(), 4, 1);
    write(world.data(), 0x134, tiles.data());
    const auto set_army = [&](int owner, int count) {
        auto* army = armies[owner].data();
        write(army, 0, std::int16_t{1});
        write(army, 0x10, count);
        write(army, 0x54, owner);
        write(army, 0x94, static_cast<std::int16_t>(owner));
        write(army, 0x96, std::int16_t{1});
        write(groups[owner].data(), 0xc, 1);
    };
    set_army(0, 10);
    set_army(1, 30);
    write(allied_army, 0x30, 3);
    write(allied_army, 0x34, 2);

    const auto set_position = [&](int entry, int x) { write(entries[entry].data(), 0x10, x ^ 0x63637); };
    const auto set_entry = [&](int entry, int owner, int slot, int x) {
        write(entries[entry].data(), 8, std::uint8_t{1});
        write(entries[entry].data(), 9, static_cast<std::uint8_t>(owner));
        write(entries[entry].data(), 0xa, static_cast<std::int16_t>(slot));
        set_position(entry, x);
        write(entries[entry].data(), 0x14, 0x63637);
    };
    set_entry(0, 0, 0, 0);
    set_entry(1, 1, 0, 40 * targeting::tile_size);
    set_entry(2, 2, 2, 4 * targeting::tile_size);
    set_entry(3, 2, 3, 5 * targeting::tile_size);
    const auto old_leader = targeting::read<int>(base + 0xa3a390);
    const auto old_ally = targeting::read<int>(base + 0xa4127c);
    const auto old_diplo = targeting::read<int>(base + 0xa3a408);
    const auto old_enemy = targeting::read<int>(base + 0xa3a40c);
    write(image, 0xa3a390, 1);
    write(image, 0xa4127c, 1);
    write(image, 0xa3a408, 2);
    write(image, 0xa3a40c, 0);
    targeting::image = base;
    targeting::settings = {40, 0};

    using targeting::Target;
    const auto branch = [&](Target proposed, int accepted, Target expected, unsigned caller, int pass = 0) {
        return invoke_army_target_fixture(image + targeting::choice_rva, &proposed, source_army, base + caller, pass) ==
            accepted && proposed == expected;
    };
    constexpr Target stock{2, 2};
    constexpr Target coordinated{2, 3};
    constexpr Target none{-1, -1};
    const auto march = targeting::march_return_rva;
    const auto transport = targeting::transport_return_rva;
    require(branch(stock, 1, stock, march) && branch(none, 0, none, march, 1),
            "Stock target acceptance and search fallback must be visible before installing targeting");

    const auto plans = targeting::plans();
    auto competing = plans[2];
    competing.kind = rf::HookKind::guard;
    competing.destination = nullptr;
    competing.owner = "fixture";
    competing.feature_id = "earlier_army_targeting";
    manager.install("earlier army target owner", std::span(&competing, 1));
    bool refused{};
    try { manager.install_additional("shared army targeting", plans); }
    catch (const std::runtime_error&) { refused = true; }
    require(refused && !manager.has_group("shared army targeting") && branch(stock, 1, stock, march) &&
            manager.remove("earlier army target owner"), "The earlier target owner must preserve the native result");

    manager.install("shared army targeting", plans);
    require(branch(stock, 1, coordinated, march) && branch(stock, 1, coordinated, transport),
            "Both native callers must take the native acceptance branch with the weighted target at 40 tiles");
    require(branch(stock, 1, stock, march + 1) && branch(none, 0, none, march) &&
            branch(none, 1, coordinated, march, 1),
            "Unknown callers and the first search failure must fall through, with coordination after the final search");
    set_position(1, 41 * targeting::tile_size);
    require(branch(stock, 1, stock, march), "A distant army must leave the native target unchanged");
    set_position(1, 40 * targeting::tile_size);
    write(tiles.data(), 5 * 0x1c + 4, std::int16_t{1});
    require(branch(stock, 1, stock, march) && branch(none, 0, none, march, 1),
            "A winning target in a different region must preserve the native result");
    write(tiles.data(), 5 * 0x1c + 4, std::int16_t{0});
    write(allied_army, 0x10, 10);
    require(branch(stock, 1, stock, march), "Equal weights must keep the first candidate in scan order");
    write(allied_army, 0x10, 30);
    write(allied_army, 0x30, 0);
    require(branch(stock, 1, stock, march), "Unit slots cannot be committed as building targets");
    write(allied_army, 0x30, 3);
    write(entries[3].data(), 8, std::uint8_t{0});
    require(branch(stock, 1, stock, march), "An inactive target must preserve the original choice");
    write(entries[3].data(), 8, std::uint8_t{1});
    write(source_army, 0x10, 20);
    auto left = armies[0];
    auto right = armies[0];
    const std::array flank_armies{left.data(), right.data(), source_army};
    bind(image + 0x809700, 3, flank_armies.data());
    targeting::settings.flags = RONMODBASE_ARMY_TARGETING_RESERVE_FLANKS;
    require(branch(stock, 1, stock, march), "A qualified third-slot army must keep its own target when reserved");
    targeting::settings.flags = 0;
    require(branch(stock, 1, coordinated, march), "Without a reservation the third slot must coordinate");

    alignas(4) std::array<std::uint8_t, 0x848> game{};
    alignas(4) std::array<std::uint8_t, 0x2cc> type{};
    alignas(4) std::array<std::uint8_t, 0x120> vtable{};
    alignas(4) std::array<std::array<std::uint8_t, 0x60>, 2> cities{};
    const std::array city_entries{cities[0].data(), cities[1].data()};
    const std::array defender_entries{entries[4].data()};
    const auto old_game = targeting::read<std::uintptr_t>(base + 0x8061ec);
    const auto enemy_leader = 0xa3a390 + 2 * 0x6eec;
    const auto old_enemy_flags = targeting::read<int>(base + enemy_leader);
    const auto old_city_mark = targeting::read<int>(base + enemy_leader + 0x408);
    std::array<std::uint8_t, 0x1c> saved_enemy_cities{}, saved_enemy_units{};
    auto* const enemy_cities = image + 0x809960 + 2 * 0x1c;
    auto* const enemy_units = image + 0x80aeb0 + 2 * 0x1c;
    std::memcpy(saved_enemy_cities.data(), enemy_cities, saved_enemy_cities.size());
    std::memcpy(saved_enemy_units.data(), enemy_units, saved_enemy_units.size());

    bind(enemy_cities, 2, city_entries.data());
    bind(enemy_units, 1, defender_entries.data());
    write(image, 0x8061ec, game.data());
    write(image, enemy_leader, 5);
    write(image, enemy_leader + 0x408, 2);
    write(objects.data(), 0x15c + 8, 1);
    write(type.data(), 4, 414);
    write(type.data(), 0x2c8, 0x10000u);
    write(vtable.data(), 0x11c, reinterpret_cast<std::uintptr_t>(fixture_army_target_hits));
    set_entry(2, 2, 2, 0);
    set_entry(3, 2, 3, 40 * targeting::tile_size);
    set_entry(4, 2, 0, 12 * targeting::tile_size);
    write(entries[4].data(), 0x18, type.data());
    for (int i = 0; i < 2; ++i) {
        write(cities[i].data(), 4, std::uint16_t{1});
        write(cities[i].data(), 8, static_cast<std::int16_t>(i + 2));
        write(cities[i].data(), 0x0c, i * 40 * targeting::tile_size);
        write(cities[i].data(), 0x5e, std::int8_t{2});
        write(cities[i].data(), 0x5f, std::int8_t{2});
        write(entries[i + 2].data(), 0, vtable.data());
        write(entries[i + 2].data(), 0x18, type.data());
        write(entries[i + 2].data(), 0x74, std::int16_t{-1});
    }
    targeting::flanking = {900, 12, 414, 20, {30}};
    rf::SimulationStateDispatch state;
    state.subscribe(targeting::flanking_state_id, targeting::flanking_state);
    write(game.data(), 0x550, 899);
    write(game.data(), 0x844, 900000);
    require(branch(stock, 1, stock, march), "Flank cooldown must ignore the graphics clock before frame 900");
    write(game.data(), 0x550, 900);
    write(game.data(), 0x844, 0);
    require(branch(stock, 1, coordinated, transport),
            "At frame 900 a flank must choose the city with fewer defenders, including the square boundary");
    const auto saved = state.encode();
    state.reset();
    require(targeting::flank_attempts[2] == 0 && state.decode(saved) && targeting::flank_attempts[2] == 900,
            "Named state must reset on world close and restore the cooldown on load");

    write(game.data(), 0x550, 1799);
    require(branch(stock, 1, stock, march), "A restored cooldown must preserve the native target before expiry");
    write(game.data(), 0x550, 1800);
    set_position(4, 12 * targeting::tile_size + 1);
    require(branch(coordinated, 1, stock, march),
            "Just beyond the defender boundary, tied cities must use the first city slot");
    write(game.data(), 0x550, 2700);
    write(entries[2].data(), 0x24, 70);
    require(branch(stock, 1, coordinated, march), "A city centre at exactly 30 percent does not contribute value");
    write(game.data(), 0x550, 3600);
    write(left.data(), 0x30, 3);
    write(left.data(), 0x34, 2);
    require(branch(stock, 1, stock, march) && targeting::flank_attempts[2] == 3600,
            "A city taken by another own army is excluded and an unsuccessful attempt still starts the cooldown");

    state.reset();
    targeting::flanking = {};
    write(image, 0x8061ec, old_game);
    write(image, enemy_leader, old_enemy_flags);
    write(image, enemy_leader + 0x408, old_city_mark);
    std::memcpy(enemy_cities, saved_enemy_cities.data(), saved_enemy_cities.size());
    std::memcpy(enemy_units, saved_enemy_units.data(), saved_enemy_units.size());
    require(manager.recheck() == 0 && manager.remove("shared army targeting") &&
            branch(stock, 1, stock, march) && manager.remove("army target fixture"), "Targeting must roll back cleanly");

    targeting::image = 0;
    write(image, 0xa3a390, old_leader);
    write(image, 0xa4127c, old_ally);
    write(image, 0xa3a408, old_diplo);
    write(image, 0xa3a40c, old_enemy);
    write(image, 0x8061d0, old_world);
    write(image, 0x80618c, old_objects);
    write(image, 0x8ab300, old_first_building);
    write(image, 0x8ab304, old_object_end);
    std::memcpy(image + 0x809700, saved_army_lists.data(), saved_army_lists.size());
    std::memcpy(image + 0xa85f10, saved_group_list.data(), saved_group_list.size());
}

void verify_ai_spy_production(rf::HookManager& manager, std::uint8_t* image) {
    constexpr auto build_candidate = 0x2c4cfc;
    constexpr auto skip_candidate = 0x2c5020;
    constexpr auto arithmetic = 0x2c55cf;
    constexpr auto compare = 0x2c55d4;
    alignas(4) std::array<std::uint8_t, 0x948> leader{};
    const auto accepted = [&](int spies, int combat) {
        write(leader.data(), 0x944, combat);
        return invoke_ai_spy_decision(image + arithmetic - 2, leader.data(), spies) != 0;
    };

    const std::array probes{
        layout_probe(image, build_candidate, 6, reinterpret_cast<std::uintptr_t>(accept_ai_spy)),
        layout_probe(image, skip_candidate, 8, reinterpret_cast<std::uintptr_t>(reject_ai_spy)),
    };
    manager.install("AI spy decision probes", probes);
    require(!accepted(1, 14) && accepted(1, 15) && accepted(1, 20),
            "Native production must admit at fifteen combat units per spy, including equality");

    const auto plans = rf::ai_spy_production::plans(31);
    const rf::HookRequest competing{"AI compare reservation", compare, {0x3b, 0x83, 0x44, 0x09, 0, 0},
        rf::HookKind::guard, nullptr, nullptr, "other_ai_policy", "fixture"};
    manager.install_additional("earlier AI policy", std::span(&competing, 1));
    bool conflicted{};
    try {
        manager.install_additional("shared AI spy ratio", plans);
    } catch (const std::runtime_error&) {
        conflicted = true;
    }
    require(conflicted, "An earlier comparison owner must refuse the proposed spy ratio");
    require(!manager.has_group("shared AI spy ratio"), "A rejected spy ratio must leave no installed group");
    require(accepted(1, 20), "A rejected spy ratio must preserve the stock production decision");
    require(manager.remove("earlier AI policy"), "The earlier comparison owner must remain removable");

    manager.install_additional("shared AI spy ratio", plans);
    require(accepted(0, 20) && !accepted(1, 20) && !accepted(1, 30) && accepted(1, 31) &&
            !accepted(2, 61) && accepted(2, 62), "The z38 coefficient must match the native signed threshold");
    require(manager.recheck() == 0 && manager.remove("shared AI spy ratio") && accepted(1, 20),
            "Rollback must restore the exact stock threshold");

    const auto high_ratio = rf::ai_spy_production::plans(127);
    manager.install_additional("alternative AI spy ratio", high_ratio);
    require(!accepted(3, 380) && accepted(3, 381) && manager.remove("alternative AI spy ratio"),
            "The maximum ratio must fit the positive signed immediate");
    const auto stock = rf::ai_spy_production::plans(15);
    manager.install_additional("reserved native AI spy ratio", stock);
    require(stock.front().kind == rf::HookKind::guard && manager.recheck() == 0 && accepted(1, 20) &&
            manager.remove("reserved native AI spy ratio") && manager.remove("AI spy decision probes"),
            "An explicit stock request must guard the Vanilla bytes without patching them");
}

__declspec(naked) void invoke_commerce_clamp(void*, void*, int) {
    __asm {
        mov edx, [esp+4]
        mov ecx, [esp+8]
        mov eax, [esp+12]
        jmp edx
    }
}

__declspec(naked) int invoke_dutch_commerce_clamp(void*, int) {
    __asm {
        push esi
        mov eax, [esp+8]
        mov esi, [esp+12]
        jmp eax
    }
}

__declspec(naked) void finish_commerce_clamp() { __asm ret }

__declspec(naked) void finish_dutch_commerce_clamp() {
    __asm {
        mov eax, esi
        pop esi
        ret
    }
}

void verify_commerce_rate_ceiling(rf::HookManager& manager, std::uint8_t* image) {
    std::array<std::uint8_t, 0x34> resources{};
    const auto clamp = [&](int proposed) {
        invoke_commerce_clamp(image + 0x2cee2f, resources.data(), proposed);
        std::uint32_t encoded{};
        std::memcpy(&encoded, resources.data() + 0x30, sizeof(encoded));
        return encoded ^ 0x1281;
    };
    const auto dutch = [&](int proposed) { return invoke_dutch_commerce_clamp(image + 0x2ce706, proposed); };
    const std::array probes{
        layout_probe(image, 0x2cee48, 5, reinterpret_cast<std::uintptr_t>(finish_commerce_clamp)),
        layout_probe(image, 0x2ce712, 9, reinterpret_cast<std::uintptr_t>(finish_dutch_commerce_clamp)),
    };
    manager.install("commerce ceiling probes", probes);
    require(clamp(1000) == 999 && dutch(16000) == 999 * 16, "Stock commerce clamps were unexpected");

    const auto plans = rf::commerce_rate_ceiling::plans(9999);
    const rf::HookRequest competing{"earlier cap display", plans.back().rva, plans.back().expected,
        rf::HookKind::guard, nullptr, nullptr, "other_cap_display", "fixture"};
    manager.install_additional("earlier display rule", std::span(&competing, 1));
    bool conflicted{};
    try {
        manager.install_additional("shared commerce ceiling", plans);
    } catch (const std::runtime_error&) {
        conflicted = true;
    }
    require(conflicted && !manager.has_group("shared commerce ceiling") && clamp(1000) == 999 &&
            dutch(16000) == 999 * 16 && manager.remove("earlier display rule"),
            "A display conflict must leave the entire native commerce rule intact");

    manager.install_additional("shared commerce ceiling", plans);
    require(clamp(0) == 0 && clamp(1000) == 1000 && clamp(9999) == 9999 && clamp(10000) == 9999 &&
            dutch(9999 * 16 - 1) == 9999 * 16 - 1 && dutch(9999 * 16 + 1) == 9999 * 16,
            "The native resource clamp and fixed-point interest limit must agree at the new ceiling");
    constexpr std::array<std::uint32_t, 9> operands{159984, 159984, 9999 ^ 0x1281, 9999, 9999,
                                                   9999 ^ 0x1281, 159984, 159984, 159984};
    for (std::size_t i = 0; i < plans.size(); ++i) {
        const auto& plan = plans[i];
        const auto prefix = plan.expected.size() - sizeof(std::uint32_t);
        const auto* instruction = image + plan.rva;
        std::uint32_t value{};
        std::memcpy(&value, instruction + prefix, sizeof(value));
        require(value == operands[i] && std::equal(plan.expected.begin(), plan.expected.begin() + prefix, instruction),
                "A ceiling site changed an opcode or used the wrong numeric representation");
    }
    require(manager.recheck() == 0 && manager.remove("shared commerce ceiling") && clamp(1000) == 999 &&
            dutch(16000) == 999 * 16, "Commerce ceiling rollback failed");
    for (const auto& plan : plans)
        require(std::equal(plan.expected.begin(), plan.expected.end(), image + plan.rva),
                "Rollback failed to restore a stock commerce or presentation site");
    require(manager.remove("commerce ceiling probes"), "Commerce ceiling probes did not roll back");
}

std::array<std::uint32_t, 16> embark_arguments{};
const void* embark_type{};
int embark_result{};
unsigned embark_calls{};

int __fastcall inspect_embark_search(const void* type, void*, std::uint32_t x, std::uint32_t y,
    std::uint32_t out_x, std::uint32_t out_y, std::uint32_t minimum, std::uint32_t maximum,
    std::uint32_t step, std::uint32_t angle, std::uint32_t filter, std::uint32_t excluded_slot,
    std::uint32_t excluded_owner, std::uint32_t ignore_units, std::uint32_t formation,
    std::uint32_t reference_slot, std::uint32_t reference_owner, std::uint32_t region) {
    ++embark_calls;
    embark_type = type;
    embark_arguments = {x, y, out_x, out_y, minimum, maximum, step, angle, filter, excluded_slot,
                        excluded_owner, ignore_units, formation, reference_slot, reference_owner, region};
    write(reinterpret_cast<void*>(out_x), 0, x + 23);
    write(reinterpret_cast<void*>(out_y), 0, y + 71);
    return embark_result;
}

__declspec(naked) int invoke_embark_search(void*, const void*, const std::uint32_t*, const void*) {
    __asm {
        push esi
        mov eax, [esp+8]
        mov ecx, [esp+12]
        mov edx, [esp+16]
        mov esi, [esp+20]
        push ebx
        mov ebx, 16
    copy_argument:
        push dword ptr [edx+ebx*4-4]
        dec ebx
        jnz copy_argument
        jmp eax
    }
}

__declspec(naked) void finish_embark_search() {
    __asm {
        pop ebx
        pop esi
        ret
    }
}

void verify_embark_search(rf::HookManager& manager, std::uint8_t* image) {
    constexpr auto call = 0x1ecccd;
    const auto finish = reinterpret_cast<std::uintptr_t>(finish_embark_search);
    const std::array probes{
        layout_probe(image, 0x21de70, 6, reinterpret_cast<std::uintptr_t>(inspect_embark_search)),
        layout_probe(image, 0x1eccde, 5, finish),
        layout_probe(image, 0x1ece9d, 9, finish),
    };
    manager.install("embark room search probes", probes);
    std::array<std::uint8_t, 0x34> unit{};
    const auto invoke = [&](int radius, int expected, int result, bool skips = false) {
        const int unit_type = 0;
        std::uint32_t x{}, y{};
        const std::array<std::uint32_t, 16> original{400, 900, reinterpret_cast<std::uintptr_t>(&x),
            reinterpret_cast<std::uintptr_t>(&y), 0, static_cast<std::uint32_t>(radius),
            0, 0x55555555, 3, ~0u, ~0u, 0, 0, ~0u, 0, ~0u};
        auto arguments = original;
        embark_result = result;
        const auto calls = embark_calls;
        const auto status = invoke_embark_search(image + call, &unit_type, arguments.data(), unit.data());
        if (skips) {
            require(status == 1 && embark_calls == calls && x == 0 && y == 0,
                    "Cached failure must clean up the native arguments and take the failure continuation");
            return;
        }
        require(status == result && embark_calls == calls + 1 &&
                embark_type == &unit_type && x == 423 && y == 971,
                "Embark search must preserve the native receiver, outputs, result and continuation");
        arguments[5] = static_cast<std::uint32_t>(expected);
        require(embark_arguments == arguments, "Only the native upper-radius argument may be raised");
    };

    const auto base = reinterpret_cast<std::uintptr_t>(image);
    rf::embark_search::configure(base, 8, 0);
    const auto plans = rf::embark_search::plans();
    invoke(576, 576, 0);
    const rf::HookRequest competing{"earlier embark result", plans.back().rva, plans.back().expected, rf::HookKind::guard,
        nullptr, nullptr, "other_embark", "fixture"};
    manager.install_additional("earlier embark behavior", std::span(&competing, 1));
    bool conflicted{};
    try {
        manager.install_additional("shared embark radius", plans);
    } catch (const std::runtime_error&) {
        conflicted = true;
    }
    require(conflicted && !manager.has_group("shared embark radius") && manager.remove("earlier embark behavior"),
            "Overlapping the result path must refuse the entire radius request");
    invoke(576, 576, 7);

    manager.install_additional("shared embark radius", plans);
    invoke(576, 1536, 0);
    invoke(1536, 1536, 7);
    invoke(1920, 1920, 0);
    invoke(-1, 1536, 7);

    rf::embark_search::configure(base, 8, 8);
    auto& lifetimes = rf::object_lifetimes::live_state();
    lifetimes.begin_new_world();
    require(lifetimes.record(2, 45, 99), "Fixture could not record an embarked unit");
    write(unit.data(), 9, std::uint8_t{2});
    write(unit.data(), 0x0a, std::int16_t{45});
    write(unit.data(), 0x30, std::uint16_t{99});
    std::array<std::uint8_t, 0x848> game{};
    std::uintptr_t previous_game{};
    std::memcpy(&previous_game, image + 0x8061ec, sizeof(previous_game));
    write(image, 0x8061ec, reinterpret_cast<std::uintptr_t>(game.data()));
    const auto frame = [&](int value) { write(game.data(), 0x550, value); };
    frame(100);
    invoke(576, 1536, 7);
    write(game.data(), 0x844, 100000);
    invoke(576, 1536, 0, true);
    frame(107);
    invoke(576, 1536, 0, true);

    rf::SimulationStateDispatch state;
    state.enable_object_lifetimes(lifetimes, rf::SimulationStateDispatch::LifetimeCheckpoints::optional);
    state.subscribe(rf::embark_search::retry_state_id, rf::embark_search::retry_state);
    const auto snapshot = state.encode();
    const auto checksum = state.checksum();
    require(!snapshot.empty() && checksum, "Embark state must be saved and included in the simulation checksum");
    state.reset();
    invoke(576, 1536, 0);
    require(state.decode(snapshot) && state.checksum() == checksum,
            "The shared save dispatcher must restore embark failure and incarnation together");
    invoke(576, 1536, 0, true);
    frame(108);
    invoke(576, 1536, 0);
    frame(109);
    invoke(576, 1536, 7);
    require(lifetimes.record(2, 45, 99), "Fixture could not reuse the slot with the same UID");
    invoke(576, 1536, 0);
    invoke(576, 1536, 7);
    lifetimes.begin_new_world();
    require(lifetimes.record(2, 45, 99), "Fixture could not create the next world's unit");
    invoke(576, 1536, 0);
    require(state.decode({}), "Legacy checkpoint failed to load");
    invoke(576, 1536, 7);
    invoke(576, 1536, 0);
    write(image, 0x8061ec, previous_game);
    rf::embark_search::configure(base, 0, 0);

    require(manager.recheck() == 0 && manager.remove("shared embark radius"),
            "The embark search hooks must roll back together");
    invoke(576, 576, 0);
    require(manager.remove("embark room search probes"), "Embark search probes did not roll back");
}

__declspec(naked) int invoke_soft_collision(void*, void*, void*, int) {
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 0x30
        push ebx
        push esi
        push edi
        mov dword ptr [ebp-4], 0
        mov dword ptr [ebp-8], -1
        mov dword ptr [ebp-0xc], 3
        mov dword ptr [ebp-0x28], 0
        mov dword ptr [ebp-0x2c], 8
        mov dword ptr [ebp-0x30], 42
        mov edx, [ebp+0x14]
        mov [ebp-0x20], edx
        mov eax, [ebp+8]
        mov ebx, [ebp+0xc]
        mov ecx, [ebp+0x10]
        jmp eax
    }
}

__declspec(naked) void finish_soft_collision() {
    __asm {
        xor eax, eax
        pop edi
        pop esi
        pop ebx
        mov esp, ebp
        pop ebp
        ret
    }
}

__declspec(naked) void finish_hard_collision() {
    __asm {
        mov eax, 1
        pop edi
        pop esi
        pop ebx
        mov esp, ebp
        pop ebp
        ret
    }
}

void verify_unit_soft_collision(rf::HookManager& manager, std::uint8_t* image) {
    const std::array exits{
        layout_probe(image, 0x2177fa, 10, reinterpret_cast<std::uintptr_t>(finish_soft_collision)),
        layout_probe(image, 0x217898, 9, reinterpret_cast<std::uintptr_t>(finish_hard_collision)),
    };
    manager.install_additional("unit collision probes", exits);

    std::array<std::uint8_t, 0x108> mover{}, blocker{};
    const auto check = [&](int mover_group, int blocker_group, unsigned owner, bool attacking, bool open_path,
                           bool soft) {
        mover.fill(0);
        blocker.fill(0);
        write(mover.data(), 9, std::uint8_t{2});
        write(blocker.data(), 9, static_cast<std::uint8_t>(owner));
        write(mover.data(), 0x80, static_cast<std::int16_t>(mover_group));
        write(blocker.data(), 0x80, static_cast<std::int16_t>(blocker_group));
        write(blocker.data(), 0x104, static_cast<std::uintptr_t>(open_path));
        const auto result = invoke_soft_collision(image + 0x217676, mover.data(), blocker.data(), attacking);
        std::uint32_t movement_flags{};
        std::uint16_t collision_slot{};
        std::memcpy(&movement_flags, mover.data() + 0x68, sizeof(movement_flags));
        std::memcpy(&collision_slot, mover.data() + 0x8a, sizeof(collision_slot));
        require(result == (soft ? 0 : 1) && movement_flags == (soft ? 0x100000u : 0u) &&
                collision_slot == (soft ? 0 : 42) && mover[0xb3] == (soft ? 0 : 3),
                "Unit collision must preserve the native movement flag and hard-blocker identity");
    };
    check(12, 12, 2, false, false, true);
    check(12, 13, 2, false, false, false);
    check(-1, -1, 2, false, false, false);

    const auto stock = rf::unit_soft_collision::plans(RONMODBASE_UNIT_SOFT_COLLISION_SAME_GROUP);
    const auto same_owner = rf::unit_soft_collision::plans(RONMODBASE_UNIT_SOFT_COLLISION_SAME_OWNER);
    require(stock.front().kind == rf::HookKind::guard, "Explicit same-group claims must keep native instructions");
    manager.install_additional("resident unit collision rule", stock);
    bool refused{};
    try { manager.install_additional("same-owner unit collision", same_owner); }
    catch (const std::runtime_error&) { refused = true; }
    require(refused && !manager.has_group("same-owner unit collision"),
            "The same-owner group must respect an earlier native relationship reservation");
    check(12, 13, 2, false, false, false);
    require(manager.remove("resident unit collision rule"), "Could not remove the same-group claim");

    manager.install_additional("same-owner unit collision", same_owner);
    check(12, 13, 2, false, false, true);
    check(-1, -1, 2, false, false, true);
    check(12, 12, 3, false, false, false);
    check(12, 13, 2, true, false, false);
    check(12, 13, 2, false, true, false);
    require(manager.recheck() == 0 && manager.remove("same-owner unit collision"),
            "The relationship instructions and guard reservations must roll back together");
    check(12, 13, 2, false, false, false);
    require(manager.remove("unit collision probes"), "Could not remove the native unit collision probes");
}

__declspec(naked) int invoke_placement_check(void*, void*, const int*, int) {
    __asm {
        push ebp
        mov ebp, esp
        push 1
        push ebx
        mov eax, [ebp+8]
        mov ecx, [ebp+0xc]
        mov edx, [ebp+0x10]
        mov ebx, [ebp+0x14]
    copy_args:
        push dword ptr [edx+ebx*4-4]
        dec ebx
        jnz copy_args
        jmp eax
    }
}

__declspec(naked) void finish_placement_check() {
    __asm {
        pop ebx
        mov esp, ebp
        pop ebp
        ret
    }
}

std::uintptr_t fixture_placement_lookup;
std::array<std::byte, 0x204> fixture_placement_objects{};
bool fixture_placement_has_object;
int fixture_tile_reason;
std::array<RONModBasePlacementCheckV1, 2> placement_events{};
std::array<unsigned, 2> placement_calls{};
const char* placement_message;
unsigned placement_shown;

int __fastcall native_placement_lookup(void* objects, void*, int x, int y, int filter, int slot, int owner) {
    require(objects == fixture_placement_objects.data() && x == 3 && y == 1 && filter == 2 &&
            slot == -1 && owner == 2, "Native building lookup arguments changed");
    write(objects, 0x200, 2);
    return 17;
}

int __fastcall native_placement_tile(void*, void*, int x, int y, int player, int slot) {
    if (fixture_placement_has_object) {
        const int args[]{x, y, player, slot, player};
        const auto result = invoke_placement_check(reinterpret_cast<void*>(fixture_placement_lookup),
                                                   fixture_placement_objects.data(), args, 5);
        require(result == 17, "The placement adapter changed the native object slot");
    }
    return fixture_tile_reason;
}

int __fastcall native_placement_territory(void*, void*, int x, int y, int player) {
    require(x == 3 && y == 0 && player == 2, "Native territory check arguments changed");
    return 3;
}

void __stdcall placement_first(const RONModBasePlacementCheckV1* event, char* message, std::uint32_t capacity) {
    ++placement_calls[0];
    placement_events[0] = *event;
    require(capacity >= 6, "Placement diagnostic notification buffer is too small");
    std::memcpy(message, "first", 6);
}

void __stdcall placement_second(const RONModBasePlacementCheckV1* event, char* message, std::uint32_t capacity) {
    ++placement_calls[1];
    placement_events[1] = *event;
    require(capacity >= 7, "Placement diagnostic notification buffer is too small");
    std::memcpy(message, "second", 7);
}

void* __fastcall native_placement_string(void* text, void*, const char* message) {
    placement_message = message;
    return text;
}

void __fastcall native_placement_show(void*, void*, void*, int a, int b) {
    require(std::string_view(placement_message) == "first" && a == 0 && b == 0,
            "The first valid placement message must win in plugin priority order");
    ++placement_shown;
}

void __fastcall native_placement_close(void*, void*) {}

void* expected_ping_scene{};
unsigned fixture_pings{};
bool ping_entry_available{true};
bool colored_queue_checked{};

void __fastcall native_scene_ping(void* scene, void*, int x, int y, int color, int timer) {
    require(scene == expected_ping_scene && x == 1535 && y == 767 && color == 3 && timer == 1,
        "Pass the scene, world coordinates, player color and native timer in x86 order");
    ++fixture_pings;
}

__declspec(naked) void complete_scene_ping() {
    __asm {
        mov ecx, ebx
        pop edi
        pop esi
        pop ebx
        mov esp, ebp
        pop ebp
        jmp native_scene_ping
    }
}

void __stdcall verify_simulation_ping_queue(const RONModBaseSimulationFrameV1*) {
    const auto initial = fixture_pings;
    require(rf::SimulationDispatch::queue_ping(1, 3, 1535, 767) == RONMODBASE_SIMULATION_MESSAGE_OTHER_PLAYER,
        "Another player's ping must never enter the local queue");
    require(rf::SimulationDispatch::queue_ping(2, 128, 0, 0) == RONMODBASE_SIMULATION_MESSAGE_INVALID_ARGUMENT &&
        rf::SimulationDispatch::queue_ping(2, 3, 1536, 767) == RONMODBASE_SIMULATION_MESSAGE_INVALID_ARGUMENT,
        "Reject custom palette indices and points outside the current world");
    require(rf::SimulationDispatch::queue_colored_ping(1, 0x00c800, 1535, 767) ==
            RONMODBASE_SIMULATION_MESSAGE_OTHER_PLAYER &&
        rf::SimulationDispatch::queue_colored_ping(2, 0xff00c800, 0, 0) ==
            RONMODBASE_SIMULATION_MESSAGE_INVALID_ARGUMENT &&
        rf::SimulationDispatch::queue_colored_ping(2, 0x00c800, 1536, 767) ==
            RONMODBASE_SIMULATION_MESSAGE_INVALID_ARGUMENT &&
        rf::SimulationDispatch::queue_colored_ping(2, 0x00c800, 1535, 767) ==
            RONMODBASE_SIMULATION_MESSAGE_UNAVAILABLE,
        "An RGB ping must reject other viewers, invalid RGB, out-of-bounds points and missing color hooks");
    colored_queue_checked = true;
    const auto result = rf::SimulationDispatch::queue_ping(2, 3, 1535, 767);
    const std::uint32_t expected = ping_entry_available ? RONMODBASE_SIMULATION_MESSAGE_QUEUED :
        RONMODBASE_SIMULATION_MESSAGE_UNAVAILABLE;
    require(result == expected && fixture_pings == initial,
        "Queue only validated pings and defer the native call until the frame callback ends");
}

bool supply_messages_checked{};
void __stdcall verify_supply_message_queue(const RONModBaseSimulationFrameV1*) {
    const auto initial = placement_shown;
    require(rf::SimulationDispatch::queue_message(1, "other", 5) == RONMODBASE_SIMULATION_MESSAGE_OTHER_PLAYER,
            "A simulation message must not be sent to a different player");
    require(rf::SimulationDispatch::queue_message(2, "f\0rst", 5) == RONMODBASE_SIMULATION_MESSAGE_INVALID_ARGUMENT,
            "A simulation message must reject embedded terminators");
    char source[] = "first";
    for (int i = 0; i < 8; ++i) {
        require(rf::SimulationDispatch::queue_message(2, source, 5) == RONMODBASE_SIMULATION_MESSAGE_QUEUED,
                "The local player should have eight message slots");
    }
    source[0] = 'x';
    require(rf::SimulationDispatch::queue_message(2, source, 5) == RONMODBASE_SIMULATION_MESSAGE_FULL &&
            placement_shown == initial, "Messages should be copied and shown only after the callbacks finish");
    supply_messages_checked = true;
}

std::uint32_t __stdcall reject_city_capture(const RONModBaseCityCaptureRequestV1*) {
    return RONMODBASE_CITY_CAPTURE_DENY;
}

unsigned city_refusal_calls{};
void __stdcall city_refusal_first(const RONModBaseCityCaptureRefusalV1* event, char* text, std::uint32_t capacity) {
    if ((event->local_receiver != 0) == (event->request.receiving_player == 2) &&
        std::string_view(event->owner) == "city_policy" && capacity >= 6) {
        ++city_refusal_calls;
        std::memcpy(text, "first", 6);
    }
}
void __stdcall city_refusal_next(const RONModBaseCityCaptureRefusalV1*, char* text, std::uint32_t capacity) {
    if (capacity >= 6) {
        ++city_refusal_calls;
        std::memcpy(text, "wrong", 6);
    }
}

void verify_placement_checks(rf::HookManager& manager, std::uint8_t* image) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto finish = reinterpret_cast<std::uintptr_t>(finish_placement_check);
    const std::array probes{
        layout_probe(image, 0x236db0, 6, reinterpret_cast<std::uintptr_t>(native_placement_tile)),
        layout_probe(image, 0x236bd1, 9, finish),
        layout_probe(image, 0x258c80, 6, reinterpret_cast<std::uintptr_t>(native_placement_lookup)),
        layout_probe(image, 0x23715b, 6, finish),
        layout_probe(image, 0x2389c0, 6, reinterpret_cast<std::uintptr_t>(native_placement_territory)),
        layout_probe(image, 0x237695, 6, finish),
        layout_probe(image, 0x61d660, 6, reinterpret_cast<std::uintptr_t>(native_placement_string)),
        layout_probe(image, 0x3e9a50, 5, reinterpret_cast<std::uintptr_t>(native_placement_show)),
        layout_probe(image, 0x61cf40, 6, reinterpret_cast<std::uintptr_t>(native_placement_close)),
    };
    manager.install_additional("placement native probes", probes);
    rf::PlacementChecks checks;
    checks.subscribe(RONMODBASE_PLACEMENT_TILE, placement_first);
    checks.subscribe(RONMODBASE_PLACEMENT_TILE, placement_second);
    checks.subscribe(RONMODBASE_PLACEMENT_TERRITORY, placement_first);
    checks.attach();
    const auto tile_plans = rf::PlacementChecks::plans(base, RONMODBASE_PLACEMENT_TILE);
    const auto territory_plans = rf::PlacementChecks::plans(base, RONMODBASE_PLACEMENT_TERRITORY);
    manager.install_additional("placement territory check", territory_plans);

    const auto& inner_guard = tile_plans.back();
    const rf::HookRequest competing{"earlier object rule", inner_guard.rva, inner_guard.expected,
        rf::HookKind::guard, nullptr, nullptr, "other_placement", "fixture"};
    manager.install_additional("earlier object rule", std::span(&competing, 1));
    bool conflicted{};
    try { manager.install_additional("placement tile check", tile_plans); }
    catch (const std::runtime_error&) { conflicted = true; }
    require(conflicted && !manager.has_group("placement tile check") && manager.has_group("placement territory check"),
            "Earlier tile ownership must refuse the entire tile group without disabling territory diagnostics");
    require(manager.remove("earlier object rule"), "Could not remove earlier placement claim");
    manager.install_additional("placement tile check", tile_plans);

    std::array<std::byte, 0x23c> type{};
    std::array<std::byte, 0x13c> world{};
    std::array<std::uint16_t, 32> masks{};
    std::array<std::byte, 2 * 28> blocks{};
    std::array<std::byte, 3 * 0x6eec> leaders{};
    std::array<std::byte, 0x29c> console{};
    write(type.data(), 4, 420);
    write(type.data(), 0x234, 2);
    write(type.data(), 0x238, 2);
    write(world.data(), 0, 2);
    write(world.data(), 4, 1);
    write(world.data(), 0x18, 8);
    write(world.data(), 0x1c, 4);
    write(world.data(), 0x134, blocks.data());
    write(world.data(), 0x138, masks.data());
    write(leaders.data(), 2 * 0x6eec + 8, 2);
    write(blocks.data(), 0xf, std::int8_t{2});
    write(blocks.data(), 28 + 0xf, std::int8_t{-2});
    write(blocks.data(), 28 + 4, std::int16_t{61});
    write(console.data(), 0x298, 2);
    masks[4] = 0x20;
    masks[8 + 3] = 3;
    write(image, 0x8061d0, world.data());
    write(image, 0x8061e0, leaders.data());
    write(image, 0x806210, console.data());
    write(image, 0x8061e8, world.data());
    write(image, 0x806208, world.data());
    fixture_placement_lookup = base + 0x23714c;

    const auto tile = [&](int player) {
        const int args[]{3, 1, player, -1};
        return invoke_placement_check(image + 0x236bcc, type.data(), args, 4);
    };
    fixture_tile_reason = 1;
    require(tile(2) == 1 && placement_calls == std::array{1u, 1u} && placement_shown == 1 &&
            placement_events[0].type_index == 420 && placement_events[1].tile_mask == 3 &&
            placement_events[0].evidence == RONMODBASE_PLACEMENT_TILE_MARK && placement_events[0].blocker_slot == -1,
            "A native mark-only refusal must preserve its return and expose no fabricated blocker");
    masks[8 + 3] = 0x80;
    fixture_placement_has_object = true;
    require(tile(2) == 1 && placement_calls == std::array{2u, 2u} &&
            placement_events[0].evidence == RONMODBASE_PLACEMENT_FOUND_OBJECT &&
            placement_events[0].blocker_owner == 2 && placement_events[0].blocker_slot == 17,
            "The real inner-call adapter must provide the exact matching object");
    fixture_placement_has_object = false;
    fixture_tile_reason = 0;
    require(tile(2) == 0 && placement_calls[0] == 2, "A successful tile check must not emit a refusal");
    fixture_tile_reason = 0x24;
    require(tile(2) == 0x24 && placement_calls[0] == 3 && placement_events[0].tile_mask == 0 &&
            placement_events[0].blocker_slot == -1, "An obscured failure must not publish the occupancy evidence");
    fixture_tile_reason = 1;
    require(tile(1) == 1 && placement_calls[0] == 3, "The local observer must not run for another player's preview");

    const int args[]{3, 0, 2};
    require(invoke_placement_check(image + 0x23768b, type.data(), args, 3) == 3 &&
            placement_calls == std::array{4u, 3u} && placement_shown == 4 &&
            placement_events[0].source == RONMODBASE_PLACEMENT_TERRITORY && placement_events[0].own_tiles == 2 &&
            placement_events[0].reserved_tiles == 1 && placement_events[0].water_tiles == 1 &&
            placement_events[0].first_non_owned_block_x == 1 && placement_events[0].first_non_owned_region == 61,
            "Territory check must count the native footprint including cross-block ownership and water");
    std::array<std::byte, 0x554> simulation_game{};
    write(world.data(), 8, 2);
    write(image, 0x806188, world.data());
    write(image, 0x8061ec, simulation_game.data());
    rf::SimulationDispatch simulation;
    simulation.subscribe(verify_supply_message_queue);
    require(rf::SimulationDispatch::queue_message(2, "first", 5) == RONMODBASE_SIMULATION_MESSAGE_UNAVAILABLE,
            "Simulation messages should be rejected outside frame dispatch");
    simulation.frame(base, simulation_game.data());
    require(supply_messages_checked && placement_shown == 12,
            "The original frame dispatcher must flush only local messages with copied bytes");

    std::array<std::byte, 0x822> ping_game{};
    int scene{};
    expected_ping_scene = &scene;
    write(image, 0x8061ec, ping_game.data());
    write(image, 0x8061e8, ping_game.data());
    write(image, 0x80620c, expected_ping_scene);
    const std::array ping_probes{
        layout_probe(image, 0x4ba360, 6, reinterpret_cast<std::uintptr_t>(native_placement_close)),
        layout_probe(image, 0x4c0e5e, 6, reinterpret_cast<std::uintptr_t>(complete_scene_ping)),
    };
    manager.install_additional("ping native probes", ping_probes);
    rf::SimulationDispatch pings;
    pings.subscribe(verify_simulation_ping_queue);
    require(rf::SimulationDispatch::queue_ping(2, 3, 1535, 767) == RONMODBASE_SIMULATION_MESSAGE_UNAVAILABLE,
        "Reject pings outside an admitted callback");
    pings.frame(base, ping_game.data());
    require(fixture_pings == 1 && colored_queue_checked,
        "Issue the deferred stock ping and reject unavailable RGB without a native fallback");
    require(rf::SimulationDispatch::queue_colored_ping(2, 0x00c800, 1535, 767) ==
        RONMODBASE_SIMULATION_MESSAGE_UNAVAILABLE, "Reject RGB outside an admitted callback");

    const auto conflict = layout_probe(image, 0x4c0e50, 5, reinterpret_cast<std::uintptr_t>(native_placement_close));
    manager.install_additional("changed ping entry", std::span(&conflict, 1));
    ping_entry_available = false;
    pings.frame(base, ping_game.data());
    require(fixture_pings == 1 && manager.remove("changed ping entry") && manager.remove("ping native probes"),
        "Leave a changed ping entry untouched and skip its call");

    rf::CityCaptureDispatch capture;
    const RONModBaseCityCaptureSubscriberV1 veto{sizeof(veto), reject_city_capture, nullptr};
    capture.subscribe("city_policy", veto);
    capture.subscribe_refusal(city_refusal_first);
    capture.subscribe_refusal(city_refusal_next);
    RONModBaseCityCaptureRequestV1 request{sizeof(request), RONMODBASE_CITY_CAPTURE_COMBAT, {}, 2};
    require(!capture.allowed(request, base) && city_refusal_calls == 2 && placement_shown == 13,
            "All observers must see the refusal and the first local message must win");
    request.receiving_player = 1;
    require(!capture.allowed(request, base) && city_refusal_calls == 4 && placement_shown == 13,
            "Refusing another player's capture must leave the local HUD unchanged");

    require(manager.remove("placement tile check") && manager.remove("placement territory check") &&
            manager.remove("placement native probes"), "Failed to uninstall diagnostic hooks together");
    for (const auto offset : {0x806188, 0x8061d0, 0x8061e0, 0x806210, 0x8061e8, 0x806208, 0x8061ec, 0x80620c})
        write(image, offset, static_cast<void*>(nullptr));
}

const void* fixture_ai_build_leader{};
const void* fixture_ai_build_type{};
unsigned fixture_ai_build_calls{}, fixture_ai_queue_calls{};
bool fixture_ai_training{};
unsigned fixture_ai_available_calls{}, fixture_ai_graft_calls{}, fixture_ai_upgrade_calls{};
int fixture_ai_graft_result{304}, fixture_ai_upgrade_result{305};
int fixture_ai_build_availability{4}, fixture_ai_build_money{1}, fixture_ai_build_result{};

int __fastcall native_ai_build_available(const void* leader, void*, int type, int mode) {
    require(leader == fixture_ai_build_leader && type == (fixture_ai_training ? 305 : 447) && mode == 1,
        "Query the real AI Leader and native availability mode");
    ++fixture_ai_available_calls;
    return fixture_ai_build_availability;
}
int __fastcall native_ai_build_can_pay(const void* type, void*, int player, int city, int object, int escrow) {
    require(type == fixture_ai_build_type && player == 0 && city == (fixture_ai_training ? -1 : 1) &&
        object == (fixture_ai_training ? 2000 : -1) && escrow == 0,
        "Check the actual production cost without spending other AI reservations");
    return fixture_ai_build_money;
}
int __fastcall native_ai_build_produce(void* leader, void*, int type, int center, int escrow) {
    require(leader == fixture_ai_build_leader && type == 447 && center == 2000 && escrow == 0,
        "The site selector must receive the exact city center slot and resource mode");
    ++fixture_ai_build_calls;
    return fixture_ai_build_result;
}

int __fastcall native_ai_graft(const void* leader, void*, int line) {
    require(leader == fixture_ai_build_leader && line == 304, "Query the requested base lineage");
    ++fixture_ai_graft_calls;
    return fixture_ai_graft_result;
}
int __fastcall native_ai_upgrade(const void* leader, void*, int type) {
    require(leader == fixture_ai_build_leader && type == 304, "Resolve the current upgraded variant");
    ++fixture_ai_upgrade_calls;
    return fixture_ai_upgrade_result;
}
int __fastcall native_ai_queue(void*, void*, int type, int escrow) {
    require(type == 305 && escrow == 0, "Queue the actual upgraded unit without use of escrow");
    ++fixture_ai_queue_calls;
    return fixture_ai_build_result;
}

__declspec(naked) void complete_ai_graft() {
    __asm {
        pop esi
        pop ebx
        mov esp, ebp
        pop ebp
        jmp native_ai_graft
    }
}
__declspec(naked) void complete_ai_upgrade() {
    __asm {
        pop edi
        pop esi
        pop ebx
        mov esp, ebp
        pop ebp
        jmp native_ai_upgrade
    }
}
__declspec(naked) void complete_ai_queue() {
    __asm {
        mov esp, ebp
        pop ebp
        jmp native_ai_queue
    }
}

__declspec(naked) void complete_ai_available() {
    __asm {
        pop edi
        pop esi
        mov esp, ebp
        pop ebp
        jmp native_ai_build_available
    }
}
__declspec(naked) void complete_ai_can_pay() {
    __asm {
        mov esp, ebp
        pop ebp
        jmp native_ai_build_can_pay
    }
}
__declspec(naked) void complete_ai_produce() {
    __asm {
        mov ecx, ebx
        pop ebx
        mov esp, ebp
        pop ebp
        jmp native_ai_build_produce
    }
}

std::byte* workforce_building{};
std::byte* workforce_unit{};
unsigned workforce_calls{};
int __fastcall workforce_type_predicate(const void*, void*, int, int) { return 0; }
int __fastcall workforce_worker_query(void* unit, void*, int slot, int owner, int mode) {
    require(unit == workforce_unit && slot == 2000 && owner == 0 && mode == 0,
            "The native building counter must query the verified worker and target");
    ++workforce_calls;
    std::memset(static_cast<std::byte*>(unit) + 0xcc, 0x7f, 12);
    return 1;
}
__declspec(naked) void complete_workforce_query() {
    __asm {
        mov ecx, esi
        pop esi
        pop ebx
        mov esp, ebp
        pop ebp
        jmp workforce_worker_query
    }
}
std::byte* fixture_ai_build_mark{};

static_assert(sizeof(RONModBasePlayerEconomyV1) == 60 && sizeof(RONModBaseCityEconomyV1) == 36);
static_assert(sizeof(RONModBaseBuildingWorkforceV1) == 8 && sizeof(RONModBaseBuildingWorkforceV2) == 12);
void verify_economy_snapshot_from_frame() {
    using Dispatch = rf::SimulationDispatch;
    auto* const leader = const_cast<std::byte*>(static_cast<const std::byte*>(fixture_ai_build_leader));
    auto* const image = reinterpret_cast<std::uint8_t*>(leader) - 0xa3a390;
    const auto* const table = *reinterpret_cast<const void* const* const*>(image + 0x809970);
    auto* const city = const_cast<std::byte*>(static_cast<const std::byte*>(table[1]));
    std::array<std::byte, 0x80> saved_city{};
    std::memcpy(saved_city.data(), city, saved_city.size());
    const auto old_encrypted = *reinterpret_cast<const void* const*>(leader + 0x6eb8);
    const auto old_mark = *reinterpret_cast<const int*>(leader + 0x408);
    std::array<std::byte, 0xf8> encrypted{};
    constexpr std::array<std::int32_t, 6> income{31, -31, 160, -160, INT32_MIN, INT32_MAX};
    constexpr std::array<std::int32_t, 6> caps{1600, 3200, -16, 0, 4800, 6400};
    for (unsigned i = 0; i < 6; ++i) {
        write(encrypted.data(), 0x94 + i * 4, income[i] ^ 0x90236);
        write(encrypted.data(), 0x30 + i * 4, caps[i] ^ 0x1281);
        write(city, 0x6c + i, static_cast<std::uint8_t>(250 + i));
    }
    write(city, 4, std::uint16_t{0x11});
    write(city, 0x5a, std::uint8_t{255});
    write(leader, 0x6eb8, encrypted.data());
    const auto before = encrypted;
    RONModBasePlayerEconomyV1 header{};
    std::uint32_t count{};
    require(Dispatch::read_player_economy_snapshot(0, &header, nullptr, 0, &count) ==
            RONMODBASE_SIMULATION_UNITS_OK && count == 1 && header.city_slot_limit == 2 &&
            header.has_stored_rates && std::ranges::equal(header.income_fixed16, income) &&
            std::ranges::equal(header.resource_cap_fixed16, caps),
        "Economy query preserves signed raw rates and the exclusive city slot bound");
    std::array<RONModBaseCityEconomyV1, 2> rows{};
    std::memset(rows.data(), 0xa5, sizeof rows);
    const auto untouched = rows;
    require(Dispatch::read_player_economy_snapshot(0, &header, rows.data(), 0, &count) ==
            RONMODBASE_SIMULATION_UNITS_BUFFER_TOO_SMALL && count == 1 && header.has_stored_rates &&
            std::memcmp(rows.data(), untouched.data(), sizeof rows) == 0,
        "An insufficient city buffer reports the current header without partial rows");
    require(Dispatch::read_player_economy_snapshot(0, &header, rows.data(), 2, &count) ==
            RONMODBASE_SIMULATION_UNITS_OK && count == 1 && rows[0].city_slot == 1 &&
            rows[0].idle_citizens == 255 && rows[0].cached_resources[0] == 250 &&
            rows[0].cached_resources[5] == 255 && rows[0].flags == 0x11 &&
            std::memcmp(&rows[1], &untouched[1], sizeof rows[1]) == 0 && encrypted == before,
        "Sparse city slots, unsigned cached bytes and caller buffer tail remain intact");
    write(leader, 0x408, 3);
    require(Dispatch::read_player_economy_snapshot(0, &header, nullptr, 0, &count) ==
            RONMODBASE_SIMULATION_UNITS_OK && header.city_slot_limit == 2 && count == 1,
        "Clamp the high-water mark to the validated descriptor length");
    write(leader, 0x408, old_mark);
    write(leader, 0x6eb8, static_cast<void*>(nullptr));
    require(Dispatch::read_player_economy_snapshot(0, &header, nullptr, 0, &count) ==
            RONMODBASE_SIMULATION_UNITS_OK && !header.has_stored_rates &&
            std::ranges::all_of(header.income_fixed16, [](auto value) { return !value; }) &&
            std::ranges::all_of(header.resource_cap_fixed16, [](auto value) { return !value; }),
        "Distinguish a missing stored economy block from an available zero balance");
    for (const int change : {0, 1, 2}) {
        if (change == 0) write(city, 4, std::uint16_t{0x10});
        if (change == 1) { write(city, 4, std::uint16_t{0x11}); write(city, 0x5e, std::int8_t{1}); }
        if (change == 2) { write(city, 0x5e, std::int8_t{0}); write(city, 6, std::int16_t{0}); }
        require(Dispatch::read_player_economy_snapshot(0, &header, nullptr, 0, &count) ==
                RONMODBASE_SIMULATION_UNITS_OK && !count,
            "Do not publish inactive, foreign or mismatched city records");
    }
    write(image, 0x809964, -1);
    require(Dispatch::read_player_economy_snapshot(0, &header, rows.data(), 2, &count) ==
            RONMODBASE_SIMULATION_UNITS_UNAVAILABLE && !count && !header.city_slot_limit,
        "Reject an invalid city descriptor and clear the header");
    write(image, 0x809964, 2);
    require(Dispatch::read_player_economy_snapshot(8, &header, nullptr, 0, &count) ==
            RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT && !count &&
            Dispatch::read_player_economy_snapshot(0, nullptr, nullptr, 0, &count) ==
            RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT &&
            Dispatch::read_player_economy_snapshot(0, &header, nullptr, 0, nullptr) ==
            RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT,
        "Economy output pointers and regular owner are mandatory");
    std::memcpy(city, saved_city.data(), saved_city.size());
    write(leader, 0x6eb8, old_encrypted);
}

void __stdcall check_ai_city_construction(const RONModBaseSimulationFrameV1*) {
    verify_economy_snapshot_from_frame();
    const auto request = rf::SimulationDispatch::produce_ai_city_building;
    const RONModBaseGarrisonObjectV1 center{0, 2000, 200};
    auto stale = center;
    ++stale.object_uid;
    require(request(&stale, 1, 447) == RONMODBASE_AI_CITY_BUILDING_CITY_MISSING &&
            request(&center, 0, 447) == RONMODBASE_AI_CITY_BUILDING_CITY_MISSING && !fixture_ai_build_calls,
        "Stale generations and mismatched city slots must be rejected before native calls");
    write(fixture_ai_build_mark, 0, 3000);
    require(request(&center, 1, 447) == RONMODBASE_AI_CITY_BUILDING_NO_ROOM && !fixture_ai_build_calls,
        "A full building list must not enter the native routine that can pay before allocation");
    write(fixture_ai_build_mark, 0, 2001);
    {
        const auto saved_building = [&] {
            std::array<std::byte, 0xdc> value;
            std::memcpy(value.data(), workforce_building, value.size());
            return value;
        }();
        std::array<std::byte, 0xe4> saved_unit;
        std::memcpy(saved_unit.data(), workforce_unit, saved_unit.size());
        std::array<std::uintptr_t, 25> type_vtable{};
        type_vtable[0x60 / 4] = reinterpret_cast<std::uintptr_t>(workforce_type_predicate);
        std::array<std::uintptr_t, 2> type{reinterpret_cast<std::uintptr_t>(type_vtable.data()), 447};
        write(workforce_building, 0x18, type.data());
        write(workforce_building, 0x28, std::int16_t{-1});
        write(workforce_building, 0x70, std::int16_t{0});
        write(workforce_building, 0x80, std::int8_t{5});
        write(workforce_unit, 0x92, std::int16_t{-1});
        std::array<std::byte, 12> cursor{};
        std::memcpy(cursor.data(), workforce_unit + 0xcc, cursor.size());
        RONModBaseBuildingWorkforceV1 result{};
        require(rf::SimulationDispatch::read_building_workforce(&center, &result) == RONMODBASE_READ_GARRISON_OK &&
                result.capacity == 5 && result.workers == 1 && workforce_calls == 1 &&
                !std::memcmp(cursor.data(), workforce_unit + 0xcc, cursor.size()),
                "Native worker counting must retain the complete original order cursor");
        write(workforce_building, 0x80, std::int8_t{-1});
        require(rf::SimulationDispatch::read_building_workforce(&center, &result) == RONMODBASE_READ_GARRISON_OK &&
                !result.capacity && result.workers == 1 && workforce_calls == 2,
                "Preserve the z38 signed-capacity clamp and native worker result");
        write(workforce_building, 0x70, std::int16_t{-1});
        require(rf::SimulationDispatch::read_building_workforce(&center, &result) == RONMODBASE_READ_GARRISON_OK &&
                !result.workers && workforce_calls == 2, "An empty native gathering chain returns zero workers");
        write(workforce_building, 0x70, std::int16_t{0});
        write(workforce_unit, 0x92, std::int16_t{0});
        require(rf::SimulationDispatch::read_building_workforce(&center, &result) == RONMODBASE_READ_GARRISON_INVALID_CHAIN &&
                !result.capacity && !result.workers && workforce_calls == 2,
                "Reject a gathering cycle before invoking the native counter");
        write(workforce_unit, 0x92, std::int16_t{-1});
        write(workforce_building, 0x28, std::int16_t{2000});
        require(rf::SimulationDispatch::read_building_workforce(&center, &result) == RONMODBASE_READ_GARRISON_INVALID_CHAIN &&
                !result.capacity && !result.workers && workforce_calls == 2,
                "Reject an invalid contained-unit chain before native counting");
        require(rf::SimulationDispatch::read_building_workforce(&stale, &result) == RONMODBASE_READ_GARRISON_CONTAINER_MISSING &&
                !result.capacity && !result.workers, "Reject stale building identities without workforce output");
        write(workforce_building, 0x28, std::int16_t{-1});
        RONModBaseBuildingWorkforceV2 associated{};
        require(rf::SimulationDispatch::read_building_workforce_v2(&center, &associated) == RONMODBASE_READ_GARRISON_OK &&
                associated.city_slot == 1 && associated.workforce.workers == 1 && !associated.workforce.capacity,
            "The additive workforce query preserves V1 counters and reports the native city association");
        write(workforce_building, 0x72, std::int16_t{-1});
        require(rf::SimulationDispatch::read_building_workforce_v2(&center, &associated) == RONMODBASE_READ_GARRISON_OK &&
                associated.city_slot == -1, "Preserve the absence of a building city association");
        require(rf::SimulationDispatch::read_building_workforce_v2(&stale, &associated) == RONMODBASE_READ_GARRISON_CONTAINER_MISSING &&
                !associated.city_slot && !associated.workforce.workers && !associated.workforce.capacity,
            "The additive workforce query clears all output on stale identity");
        write(workforce_building, 0x10, static_cast<std::uint32_t>(-768) ^ 0x63637);
        write(workforce_building, 0x54, 123);
        write(workforce_building, 0x82, std::uint8_t{0});
        std::uint32_t building_count{};
        require(rf::SimulationDispatch::read_simulation_buildings(0, 447, nullptr, 0, &building_count) ==
                RONMODBASE_SIMULATION_UNITS_OK && !building_count &&
                rf::SimulationDispatch::read_building_workforce(&center, &result) ==
                RONMODBASE_READ_GARRISON_NOT_BUILDING && !result.workers,
            "The original building and workforce readers keep their mapped-only contracts");
        require(rf::SimulationDispatch::read_building_workforce_v2(&center, &associated) ==
                RONMODBASE_READ_GARRISON_OK && associated.workforce.workers == 1 && associated.city_slot == -1,
            "The extended workforce reader counts exact active buildings outside the world");
        RONModBaseSimulationBuildingV1 building_row{};
        const auto snapshot = rf::SimulationDispatch::read_simulation_buildings_v2;
        require(snapshot(0, 447, RONMODBASE_SIMULATION_BUILDINGS_INCLUDE_OFF_MAP, nullptr, 0, &building_count) ==
                RONMODBASE_SIMULATION_UNITS_OK && building_count == 1 &&
                snapshot(0, 447, RONMODBASE_SIMULATION_BUILDINGS_INCLUDE_OFF_MAP, &building_row, 0, &building_count) ==
                RONMODBASE_SIMULATION_UNITS_BUFFER_TOO_SMALL && !building_row.active,
            "The additive enumeration reports off-map buildings without partial buffer writes");
        require(snapshot(0, 447, RONMODBASE_SIMULATION_BUILDINGS_INCLUDE_OFF_MAP, &building_row, 1, &building_count) ==
                RONMODBASE_SIMULATION_UNITS_OK && building_count == 1 && building_row.identity.object_slot == 2000 &&
                building_row.world_x == -768 && building_row.hits == 123 && building_row.type_index == 447,
            "Copy an off-map building using the original coordinate decoder and native hit-point getter");
        require(snapshot(0, 447, 2, nullptr, 0, &building_count) ==
                RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT && !building_count &&
                snapshot(0, 447, 0, nullptr, 0, &building_count) == RONMODBASE_SIMULATION_UNITS_OK && !building_count,
            "Unknown flags fail and zero flags retain the old selection");
        std::memcpy(workforce_building, saved_building.data(), saved_building.size());
        std::memcpy(workforce_unit, saved_unit.data(), saved_unit.size());
    }
    fixture_ai_build_availability = 2;
    require(request(&center, 1, 447) == RONMODBASE_AI_CITY_BUILDING_TYPE_UNAVAILABLE && !fixture_ai_build_calls,
        "A locked type must not reach the native build routine");
    fixture_ai_build_availability = 4;
    fixture_ai_build_money = 0;
    require(request(&center, 1, 447) == RONMODBASE_AI_CITY_BUILDING_CANNOT_PAY && !fixture_ai_build_calls,
        "Unaffordable production must not mutate the city");
    fixture_ai_build_money = 1;
    require(request(&center, 1, 447) == RONMODBASE_AI_CITY_BUILDING_CREATED && fixture_ai_build_calls == 1,
        "Native success should map to created");
    fixture_ai_build_result = 1;
    require(request(&center, 1, 447) == RONMODBASE_AI_CITY_BUILDING_NATIVE_REFUSAL && fixture_ai_build_calls == 2,
        "A native refusal should remain distinguishable from the preflight checks");
}

void __stdcall check_ai_unit_training(const RONModBaseSimulationFrameV1*) {
    RONModBaseAiUnitTrainingV1 training{};
    require(rf::SimulationDispatch::read_ai_unit_training(0, 304, &training) == RONMODBASE_SIMULATION_UNITS_OK &&
        training.type_index == 305 && training.queued == 4 && training.controlled_population == 150 && training.available,
        "Expose the current upgrade, exact queue counter and weighted population");
    RONModBaseAiPopulationV1 population{};
    require(rf::SimulationDispatch::read_ai_population(0, &population) == RONMODBASE_SIMULATION_UNITS_OK &&
            population.cap == 500 && population.controlled_population == 150 && population.effective_population == 167,
        "Keep weighted current population distinct from the native production estimate and cap");
    RONModBasePlayerUnitBudgetV1 budget{};
    require(rf::SimulationDispatch::read_player_unit_budget(0, &budget) == RONMODBASE_SIMULATION_UNITS_OK &&
            budget.live_slots == 1 && budget.free_slots == 1998 &&
            budget.queued_slots == 12 && budget.queued_population == 8,
        "Count the active unit and reusable slot while excluding a timed slot and charging full queued squad costs");
    RONModBaseAiUnitTrainingV2 weighted{};
    require(rf::SimulationDispatch::read_ai_unit_training_v2(0, 304, &weighted) == RONMODBASE_SIMULATION_UNITS_OK &&
            weighted.unit.type_index == 305 && weighted.population_cost == 2 && weighted.unit_slots == 3,
        "Read weighted costs from the current upgrade, not the base family");
    static_assert(sizeof(RONModBaseAiUnitTrainingV1) == 16 && sizeof(RONModBaseAiUnitTrainingV2) == 24 &&
        sizeof(RONModBaseAiUnitTrainingV3) == 32);
    RONModBaseAiUnitTrainingV3 raw{};
    for (const int code : {4, 2, 0, -7}) {
        fixture_ai_build_availability = code;
        const auto calls = fixture_ai_available_calls;
        const auto grafts = fixture_ai_graft_calls;
        const auto upgrades = fixture_ai_upgrade_calls;
        require(rf::SimulationDispatch::read_ai_unit_training_v3(0, 304, &raw) == RONMODBASE_SIMULATION_UNITS_OK &&
            raw.availability_queried == 1 && raw.native_availability == code &&
            raw.unit.unit.available == static_cast<std::uint32_t>(code == 4) && raw.unit.unit.type_index == 305 &&
            raw.unit.population_cost == weighted.population_cost && raw.unit.unit_slots == weighted.unit_slots &&
            fixture_ai_available_calls == calls + 1 && fixture_ai_graft_calls == grafts + 1 &&
            fixture_ai_upgrade_calls == upgrades + 1,
            "V3 retains signed availability without adding any native query or changing weighted data");
    }
    fixture_ai_build_availability = 4;
    for (const bool invalid_graft : {true, false}) {
        fixture_ai_graft_result = invalid_graft ? -1 : 304;
        fixture_ai_upgrade_result = invalid_graft ? 305 : -1;
        const auto calls = fixture_ai_available_calls;
        const auto upgrades = fixture_ai_upgrade_calls;
        require(rf::SimulationDispatch::read_ai_unit_training_v3(0, 304, &raw) == RONMODBASE_SIMULATION_UNITS_OK &&
            raw.unit.unit.type_index == -1 && raw.availability_queried == 0 && raw.native_availability == 0 &&
            fixture_ai_available_calls == calls && fixture_ai_upgrade_calls == upgrades + (invalid_graft ? 0u : 1u),
            "A missing variant or upgrade does not fabricate a native availability result");
    }
    fixture_ai_graft_result = 304;
    fixture_ai_upgrade_result = 305;
    const auto calls = fixture_ai_available_calls;
    require(rf::SimulationDispatch::read_ai_unit_training(0, 304, &raw.unit.unit) == RONMODBASE_SIMULATION_UNITS_OK &&
        rf::SimulationDispatch::read_ai_unit_training_v2(0, 304, &raw.unit) == RONMODBASE_SIMULATION_UNITS_OK &&
        fixture_ai_available_calls == calls + 2, "V1 and V2 retain one native availability call each");
    raw.native_availability = 99;
    raw.availability_queried = 99;
    require(rf::SimulationDispatch::read_ai_unit_training_v3(8, 304, &raw) == RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT &&
        raw.availability_queried == 0 && raw.native_availability == 0 && raw.unit.unit.type_index == -1 &&
        fixture_ai_available_calls == calls + 2 &&
        rf::SimulationDispatch::read_ai_unit_training_v3(0, 304, nullptr) == RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT,
        "Invalid V3 requests clear their result without entering native code");
    const auto read_trainers = rf::SimulationDispatch::read_ai_trainers;
    RONModBaseAiTrainerV1 candidate{};
    candidate.identity.object_slot = -1;
    std::uint32_t count{};
    require(read_trainers(0, 447, &candidate, 0, &count) == RONMODBASE_SIMULATION_UNITS_BUFFER_TOO_SMALL &&
            count == 1 && candidate.identity.object_slot == -1, "Do not fill a short trainer buffer");
    require(read_trainers(0, 447, &candidate, 1, &count) == RONMODBASE_SIMULATION_UNITS_OK && count == 1 &&
            candidate.identity.object_slot == 2000 && candidate.identity.object_uid == 200 &&
            candidate.queued == 3 && candidate.capacity == 8,
        "Report the exact completed trainer's live queue and capacity");
    require(rf::SimulationDispatch::raise_ai_air_weight(0, 768) == RONMODBASE_SIMULATION_UNITS_OK &&
        rf::SimulationDispatch::raise_ai_air_weight(0, 512) == RONMODBASE_SIMULATION_UNITS_OK,
        "Compose weight floors in the same live simulation frame");
    const RONModBaseGarrisonObjectV1 trainer{0, 2000, 200};
    auto stale = trainer;
    ++stale.object_uid;
    require(rf::SimulationDispatch::queue_ai_unit_training(&stale, 305) == RONMODBASE_AI_UNIT_TRAINING_TRAINER_MISSING,
        "Reject a trainer with a reused slot");
    fixture_ai_build_money = 0;
    require(rf::SimulationDispatch::queue_ai_unit_training(&trainer, 305) == RONMODBASE_AI_UNIT_TRAINING_CANNOT_PAY &&
        !fixture_ai_queue_calls, "Do not enter the native queue when only reserved funds would cover the cost");
    fixture_ai_build_money = 1;
    fixture_ai_build_result = 0;
    require(rf::SimulationDispatch::queue_ai_unit_training(&trainer, 305) == RONMODBASE_AI_UNIT_TRAINING_QUEUED &&
        fixture_ai_queue_calls == 1, "Expose native queue success as one accepted order");
    fixture_ai_build_result = 1;
    require(rf::SimulationDispatch::queue_ai_unit_training(&trainer, 305) == RONMODBASE_AI_UNIT_TRAINING_NATIVE_REFUSAL &&
        fixture_ai_queue_calls == 2, "Leave native trainer refusal visible");
}

int unit_limit_messages;
std::string unit_limit_text;

void __fastcall show_unit_limit_notice(void*, void*, void*, int a, int b) {
    require(a == 0 && b == 0, "Place the unit-slot warning in the local message window");
    unit_limit_text = placement_message;
    ++unit_limit_messages;
}

void verify_unit_slot_notifications(rf::HookManager& manager, std::uint8_t* image, std::byte* objects,
    void (*preflight)(safetyhook::Context&)) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    std::array<std::byte, 0x900> game{};
    std::array<std::byte, 0x300> console{};
    constexpr std::array globals{0x806180,0x806188,0x8061e8,0x8061ec,0x806208,0x806210};
    std::array<std::uintptr_t, globals.size()> saved{};
    for (std::size_t i = 0; i < globals.size(); ++i)
        saved[i] = *reinterpret_cast<const std::uintptr_t*>(image + globals[i]);
    write(image, 0x806180, console.data());
    write(image, 0x806188, objects);
    write(image, 0x8061e8, game.data());
    write(image, 0x8061ec, game.data());
    write(image, 0x806208, console.data());
    write(image, 0x806210, console.data());
    write(game.data(), 0x558, 1);
    write(game.data(), 0x44 + 0x30, std::uint16_t{1});
    write(game.data(), 0x550, 1200);
    const auto leader = image + 0xa3a390;
    const auto old_flags = *reinterpret_cast<const unsigned*>(leader);
    const auto old_owner = *reinterpret_cast<const unsigned*>(leader + 8);
    write(leader, 0, 5u);
    write(leader, 8, 0u);
    const auto old_mark = *reinterpret_cast<const int*>(objects + 0x15c);
    write(objects, 0x15c, 2000);

    const auto plans = rf::unit_slot_room::notification_plans();
    const std::array display{
        layout_probe(image, 0x61d660, 6, reinterpret_cast<std::uintptr_t>(native_placement_string)),
        layout_probe(image, 0x3e9a50, 5, reinterpret_cast<std::uintptr_t>(show_unit_limit_notice)),
        layout_probe(image, 0x61cf40, 6, reinterpret_cast<std::uintptr_t>(native_placement_close)),
    };
    manager.install_additional("unit slot notification fixture", plans);
    manager.install_additional("unit slot message fixture", display);
    rf::unit_slot_room::attach_notifications(base);
    const auto observe = reinterpret_cast<void(*)(safetyhook::Context&)>(plans[0].destination);

    const auto failure = std::numeric_limits<std::uintptr_t>::max();
    std::array<std::uintptr_t, 7> frame{};
    frame[6] = failure;
    safetyhook::Context ctx{};
    ctx.ebp = reinterpret_cast<std::uintptr_t>(frame.data());
    ctx.eip = base + 0x25e142;
    ctx.eax = 0;
    unit_limit_messages = 0;
    observe(ctx);
    require(!unit_limit_messages, "Successful allocations keep the message window quiet");
    ctx.eax = failure;
    observe(ctx);
    observe(ctx);
    require(unit_limit_messages == 1 && unit_limit_text.find("2000 unit slots") != std::string::npos &&
        ctx.eax == failure && ctx.eip == base + 0x25e142, "Report a local failure once without changing native control flow");
    write(game.data(), 0x844, 900u);
    write(game.data(), 0x820, std::uint8_t{0x10});
    observe(ctx);
    write(game.data(), 0x820, std::uint8_t{0});
    frame[2] = ctx.edi = 1;
    observe(ctx);
    frame[2] = ctx.edi = 0;
    write(leader, 0, 1u);
    observe(ctx);
    write(leader, 0, 5u);
    frame[6] = 4;
    observe(ctx);
    frame[6] = failure;
    write(objects, 0x15c, 1999);
    observe(ctx);
    require(unit_limit_messages == 1, "Suppress replay, foreign, AI, forced and unconfirmed failures");
    write(objects, 0x15c, 2000);
    observe(ctx);
    require(unit_limit_messages == 2, "Allow another warning after 900 graphics ticks");

    const std::array widened_bound{rf::HookRequest{"widen unit limit in the fixture", 0x25e12e, {0xd0,7,0,0},
        rf::HookKind::bytes, nullptr, nullptr, "unit_notice_fixture", "fixture", {0xd1,7,0,0}}};
    manager.install_additional("widened unit limit fixture", widened_bound);
    write(image, 0x8ab300, 2001);
    write(objects, 0x15c, 2001);
    write(game.data(), 0x844, 1800u);
    observe(ctx);
    require(unit_limit_messages == 3 && unit_limit_text.find("2001 unit slots") != std::string::npos,
        "Read and format the current native limit after it changes");
    require(manager.remove("widened unit limit fixture"), "Restore the unit allocator immediate");
    write(image, 0x8ab300, 2000);
    write(objects, 0x15c, 1999);
    write(game.data(), 0x844, 2700u);
    frame[1] = base + 0x22fa03;
    ctx.ecx = 2;
    ctx.edx = reinterpret_cast<std::uintptr_t>(objects);
    preflight(ctx);
    require(unit_limit_messages == 4 && ctx.eip == base + 0x25e68d,
        "Send the same local warning for a whole-squad rejection before the allocator");
    rf::unit_slot_room::attach_notifications(0);
    require(manager.remove("unit slot message fixture") && manager.remove("unit slot notification fixture"),
        "Restore the message probes and allocator observer");
    for (std::size_t i = 0; i < globals.size(); ++i) write(image, globals[i], saved[i]);
    write(leader, 0, old_flags);
    write(leader, 8, old_owner);
    write(objects, 0x15c, old_mark);
}

int object_list_allocations;
int object_list_attempts;
int object_list_fail_attempt;
bool object_list_poison;

struct ObjectListRetirementCheck {
    const void* object_descriptor;
    const void* unit_descriptor;
    void* old_object_table;
    void* old_unit_table;
    unsigned observed{};
};
ObjectListRetirementCheck* object_list_retirement_check;

void* __cdecl allocate_object_list(std::size_t size) {
    if (++object_list_attempts == object_list_fail_attempt) return nullptr;
    auto* pointer = std::calloc(1, size);
    if (pointer) {
        ++object_list_allocations;
        if (object_list_poison) std::memset(pointer, 0xa5, size);
    }
    return pointer;
}

void __cdecl release_object_list(void* pointer) {
    if (auto* check = object_list_retirement_check; check && pointer &&
        (pointer == check->old_object_table || pointer == check->old_unit_table)) {
        void* object_table{};
        void* unit_table{};
        std::memcpy(&object_table, check->object_descriptor, sizeof(object_table));
        std::memcpy(&unit_table, check->unit_descriptor, sizeof(unit_table));
        if (object_table && object_table != check->old_object_table && unit_table && unit_table != check->old_unit_table)
            ++check->observed;
    }
    if (pointer) --object_list_allocations;
    std::free(pointer);
}

int fixture_native_init_calls;
int fixture_native_init_units;
int fixture_native_init_total;
std::uint8_t* fixture_native_init_image;

int __fastcall native_capacity_init_probe(void* objects, void*) noexcept {
    ++fixture_native_init_calls;
    auto* image = fixture_native_init_image;
    std::memcpy(&fixture_native_init_units, image + 0x25e12e, sizeof(int));
    std::memcpy(&fixture_native_init_total, image + 0x25d1a4, sizeof(int));
    auto* const game = *reinterpret_cast<std::byte**>(image + 0x8061ec);
    write(image, 0x8ab2fc, std::array{0, fixture_native_init_units, fixture_native_init_total});
    write(image, 0x8ab2f0, std::array{fixture_native_init_units, fixture_native_init_total, fixture_native_init_total});
    write(game, 0x6c0, fixture_native_init_total);
    write(objects, 0x1f4, 1);
    return 0;
}

void verify_capacity_service_plan_sharing(rf::HookManager& manager, std::uint8_t* image) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    for (const bool capacity_first : {false, true}) {
        auto capacity = rf::object_capacity::FreshInitialization::plans(base, capacity_first);
        auto world = rf::SimulationStateDispatch::world_load_plans(base, !capacity_first);
        std::vector<rf::HookRequest> combined;
        const auto append = [&](auto& plans) { std::ranges::move(plans, std::back_inserter(combined)); };
        if (capacity_first) { append(capacity); append(world); }
        else { append(world); append(capacity); }
        manager.validate(combined);
    }
    rf::object_capacity::FreshInitialization pending;
    require(!pending.attach(base, manager, "capacity group not activated", {15000,3000}) &&
        !rf::object_capacity::FreshInitialization::for_image(base),
        "A reserved capacity service cannot attach before its physical startup group exists");
}

void verify_fresh_capacity_init(rf::HookManager& manager, std::uint8_t* image, std::byte* objects, std::byte* game) {
    using namespace rf::object_capacity;
    constexpr Layout large{15000, 3000};
    constexpr char group[] = "fresh capacity fixture";
    constexpr unsigned native_tail = 0x25ea85;
    constexpr unsigned with_splash = 0x18e064;
    constexpr unsigned without_splash = 0x18e25b;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    auto plans = FreshInitialization::plans(base);
    manager.install_additional(group, plans);

    std::vector<std::uint8_t> native_probe{0x8b,0xe5,0x5d,0xe9,0,0,0,0};
    const auto jump = reinterpret_cast<std::uintptr_t>(native_capacity_init_probe) - (base + native_tail + native_probe.size());
    write(native_probe.data(), 4, jump);
    const auto ret = [&](unsigned rva) {
        return rf::HookRequest{"init path return", rva, {image[rva]}, rf::HookKind::bytes, nullptr, nullptr,
            "object_init_fixture", "fixture", {0xc3}};
    };
    const std::array probes{
        rf::HookRequest{"object init probe", native_tail, {image + native_tail, image + native_tail + native_probe.size()},
            rf::HookKind::bytes, nullptr, nullptr, "object_init_fixture", "fixture", std::move(native_probe)},
        ret(with_splash + 13), ret(without_splash + 13), ret(0x18e19e),
    };
    manager.install_additional("object init probes", probes);
    FreshInitialization init;
    require(init.attach(base, manager, group, large), "Bind the owned byte group before calling either native initialization site");
    fixture_native_init_image = image;
    fixture_native_init_calls = 0;
    const auto run = [&](unsigned site, bool fresh) {
        const WorldInitScope scope{game, fresh};
        using Init = int (__thiscall *)(void*);
        return reinterpret_cast<Init>(base + site)(objects);
    };
    auto capacity = [&](unsigned owner) {
        int count{};
        std::memcpy(&count, objects + 0xc + 0x1c * owner, sizeof count);
        return count;
    };
    const auto saved_top_menu = *reinterpret_cast<const std::uintptr_t*>(image + 0xa3a16c);
    std::array<std::byte, 0x12d0> top_menu{};
    write(image, 0xa3a16c, top_menu.data());
    write(top_menu.data(), 0x12cc, std::uintptr_t{1});
    for (const bool suspending : {false, true}) {
        top_menu[0x12a0] = static_cast<std::byte>(suspending);
        const auto attempts = object_list_attempts;
        require(run(with_splash, true) == 1 && fixture_native_init_calls == 0 &&
                object_list_attempts == attempts && !capacity(0),
            "An opaque suspend functor refuses fresh expansion before allocations even before its flag is set");
    }
    write(image, 0xa3a16c, std::uintptr_t{1});
    require(run(with_splash, true) == 1 && fixture_native_init_calls == 0,
        "An unreadable native menu must refuse expansion without dereferencing its callback");
    write(image, 0xa3a16c, top_menu.data());
    write(top_menu.data(), 0x12cc, std::uintptr_t{});
    object_list_fail_attempt = object_list_attempts + 2;
    require(run(with_splash, true) == 1 && fixture_native_init_calls == 0 &&
        !capacity(0) && !capacity(8) && !object_list_allocations,
        "An allocation failure at the real splash call must return through the native error path");
    object_list_fail_attempt = 0;
    require(run(with_splash, true) == 0 && fixture_native_init_calls == 1 && fixture_native_init_units == large.units &&
        fixture_native_init_total == large.total() && capacity(0) >= large.total() && capacity(8) >= large.total() &&
        capacity(9) >= large.total(), "Activate the test layout before the native initializer is called");
    require(read_live_layout(base, game) == large && !init.live_layout(game),
        "The object initializer alone must not publish the world");
    init.finish_fresh_initialization(game, false);
    require(!init.live_layout(game), "A failed fresh initialization must not publish matching raw limits");
    init.finish_fresh_initialization(game, true);
    require(init.live_layout(game) == large, "Publish the admitted layout after fresh native initialization");

    write(objects, 0x1f4, 0);
    require(run(without_splash, false) == 0 && fixture_native_init_calls == 2 &&
        fixture_native_init_units == 2000 && fixture_native_init_total == 3000,
        "The same owned patch returns to stock for save preinitialization at the second native call");
    require(!init.live_layout(game), "A saved game's temporary stock layout is not a published world");
    write(objects, 0x1f4, 0);
    write(game, 0x821, std::uint8_t{0x10});
    require(run(without_splash, true) == 0 && fixture_native_init_calls == 3 && fixture_native_init_units == 2000,
        "A scenario flag preserves the stock layout even when the outer call is a fresh start");
    write(game, 0x821, std::uint8_t{0});
    write(objects, 0x1f4, 0);
    write(game, 0x820, std::uint8_t{0x10});
    require(run(without_splash, true) == 0 && fixture_native_init_calls == 4 && fixture_native_init_units == 2000,
        "A fresh native replay without an admitted layout preserves the stock partition");
    write(game, 0x820, std::uint8_t{0});
    write(objects, 0x1f4, 0);
    write(image, 0xa3a16c, std::uintptr_t{1});
    require(run(without_splash, false) == 0 && fixture_native_init_calls == 5 && fixture_native_init_units == 2000,
        "A stock-only preinitialization does not introduce a new menu-callback requirement");
    write(image, 0xa3a16c, saved_top_menu);
    fixture_native_init_image = nullptr;
    require(manager.remove("object init probes") && manager.remove(group), "Restore the complete fresh-start adapter");
}

struct SaveLayoutStream {
    void* compressed{};
    std::vector<std::uint8_t> bytes;
    int position{4};
    bool refuse_restore{};
};

int __fastcall save_layout_tell(SaveLayoutStream* stream, void*) noexcept {
    return stream->position;
}

int __fastcall save_layout_seek(SaveLayoutStream* stream, void*, int position, int origin) noexcept {
    if (origin != 0 || position < 0 || static_cast<std::size_t>(position) > stream->bytes.size() ||
        (position == 4 && stream->refuse_restore)) return -1;
    stream->position = position;
    return stream->compressed ? position : 0;
}

int __fastcall save_layout_read(SaveLayoutStream* stream, void*, void* output, int size) noexcept {
    const auto available = stream->bytes.size() - static_cast<std::size_t>(stream->position);
    const auto count = std::min(static_cast<std::size_t>(size), available);
    std::memcpy(output, stream->bytes.data() + stream->position, count);
    stream->position += static_cast<int>(count);
    return static_cast<int>(count);
}

// Enter the final Object::walk_data block with its saved registers and SEH restore slot.
__declspec(naked) void __fastcall invoke_saved_path(void*, void*, std::uintptr_t) {
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 0x10
        mov eax, fs:[0]
        mov [ebp-0xc], eax
        push esi
        push edi
        mov esi, edx
        mov edi, ecx
        jmp dword ptr [ebp+8]
    }
}

__declspec(naked) void __fastcall invoke_unit_movement(void*, void*, std::uintptr_t) {
    __asm {
        push ebp
        mov ebp, esp
        push esi
        push edi
        mov esi, ecx
        mov edi, edx
        jmp dword ptr [ebp+8]
    }
}

__declspec(naked) void __fastcall invoke_unit_registration(void*, void*, std::uintptr_t) {
    __asm {
        push ebp
        mov ebp, esp
        push ebx
        push esi
        push edi
        mov edi, ecx
        mov ebx, edx
        jmp dword ptr [ebp+8]
    }
}

std::uintptr_t registration_image{};
void* __fastcall registration_unit_cast(void* unit, void*) { return static_cast<std::byte*>(unit) + 0x48; }

void finish_registration_fixture(safetyhook::Context& context) {
    context.eip = registration_image + 0x2622a1; // SubObject epilogue after the native table write.
}

// The building saves EDI only between the two reader continuations.
__declspec(naked) void __fastcall invoke_building_reader(void*, void*, std::uintptr_t*) {
    __asm {
        push ebp
        mov ebp, esp
        push ecx
        push ebx
        push esi
        mov esi, ecx
        mov ebx, edx
        mov eax, [ebp+8]
        cmp dword ptr [eax+4], 0
        je early_return
        push edi
        lea edi, [esi+70h]
    early_return:
        jmp dword ptr [eax]
    }
}

// SEC_IMAGE does not reliably rebase the view. Use the verified EE file's HIGHLOW entries
// for the order constructors, deleting destructors, factory, jump table and virtual calls.
void relocate_order_fixture(std::uint8_t* image, const std::vector<std::uint8_t>& disk) {
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(disk.data() +
        reinterpret_cast<const IMAGE_DOS_HEADER*>(disk.data())->e_lfanew);
    const auto directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    const auto* sections = IMAGE_FIRST_SECTION(nt);
    const auto raw = [&](DWORD rva, DWORD size) {
        for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
            const auto& section = sections[i];
            const auto offset = rva - section.VirtualAddress;
            if (offset >= section.SizeOfRawData || size > section.SizeOfRawData - offset) continue;
            const auto start = section.PointerToRawData + offset;
            require(start <= disk.size() && size <= disk.size() - start, "Order fixture exceeds original file");
            return disk.data() + start;
        }
        throw std::runtime_error("Missing order fixture section");
    };
    const auto* cursor = raw(directory.VirtualAddress, directory.Size);
    const auto* const end = cursor + directory.Size;
    while (cursor < end) {
        const auto* block = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(cursor);
        require(static_cast<std::size_t>(end - cursor) >= sizeof(*block) &&
                block->SizeOfBlock >= sizeof(*block) && block->SizeOfBlock <= static_cast<DWORD>(end - cursor),
                "Invalid relocation block in order fixture");
        const auto* entry = reinterpret_cast<const WORD*>(block + 1);
        cursor += block->SizeOfBlock;
        for (; reinterpret_cast<const std::uint8_t*>(entry) < cursor; ++entry) {
            if ((*entry >> 12) != IMAGE_REL_BASED_HIGHLOW) continue;
            const auto rva = block->VirtualAddress + (*entry & 0xfff);
            const bool table = rva >= 0x7474f0 && rva < 0x74a140;
            if (!table && !(rva >= 0x7ed70 && rva < 0x88c00) &&
                !(rva >= 0x330550 && rva < 0x330ac0) && rva != 0x1bef2) continue;
            std::uint32_t operand{};
            std::memcpy(&operand, raw(rva, 4), 4);
            if (table && (operand < 0x47ed70 || operand >= 0x488c00)) continue;
            relocate_fixture_operand(image, rva, operand);
        }
    }
}

struct NativeFieldOutput {
    virtual void transfer(const std::uint8_t* begin, const std::uint8_t* end) {
        bytes.insert(bytes.end(), begin, end);
    }
    int loading{};
    std::vector<std::uint8_t> bytes;
};

std::vector<std::uint8_t> save_order_list(std::uintptr_t base, void* list) {
    NativeFieldOutput output;
    using Save = void(__thiscall*)(void*, NativeFieldOutput*);
    reinterpret_cast<Save>(base + 0x330270)(list, &output);
    return std::move(output.bytes);
}

std::vector<std::uint8_t> original_order_pair(std::uintptr_t base, int type) {
    using Factory = std::byte*(__fastcall*)(int);
    const auto create = reinterpret_cast<Factory>(base + 0x330550);
    alignas(4) std::array<std::byte, 0x18> list{};
    alignas(4) std::array<std::byte, 16> first{}, second{};
    auto* const think = create(27);
    auto* const other = create(type);
    require(think && other, "Native factory refused a supported order");
    think[4] = other[4] = std::byte{0x71};
    write(first.data(), 0, second.data());
    write(first.data(), 4, second.data());
    write(first.data(), 8, think);
    first[12] = std::byte{9};
    write(second.data(), 0, first.data());
    write(second.data(), 4, first.data());
    write(second.data(), 8, other);
    second[12] = std::byte{7};
    write(list.data(), 16, 2);
    write(list.data(), 20, second.data());
    auto bytes = save_order_list(base, list.data());
    using Destroy = void*(__thiscall*)(void*, unsigned);
    for (auto* order : {think, other}) (**reinterpret_cast<Destroy**>(order))(order, 1);
    require(bytes.size() > 15 && bytes[4] == 27 && bytes[10] == type, "Native order identifiers must round-trip");
    return bytes;
}

struct SavedObjectCallProbe {
    void* objects{};
    void* walker{};
    std::uint8_t* image{};
    int units{};
    int total{};
    unsigned calls{};
    std::span<const rf::HookRequest> expected_partition;
    bool partition_matches{};
    unsigned cleanup_calls{};
    bool cleanup_state_clear{};
};
SavedObjectCallProbe saved_object_call_probe;

void __fastcall capture_saved_object_call(void* objects, void*, void* walker) noexcept {
    auto& probe = saved_object_call_probe;
    probe.objects = objects;
    probe.walker = walker;
    std::memcpy(&probe.units, probe.image + 0x25e12e, sizeof(int));
    std::memcpy(&probe.total, probe.image + 0x25d1a4, sizeof(int));
    probe.partition_matches = !probe.expected_partition.empty() &&
        std::ranges::all_of(probe.expected_partition, [&](const auto& site) {
            return std::memcmp(probe.image + site.rva, site.expected.data(), site.expected.size()) == 0;
        });
    ++probe.calls;
}

void __fastcall capture_saved_walker_cleanup(const std::byte* string, void*) noexcept {
    ++saved_object_call_probe.cleanup_calls;
    saved_object_call_probe.cleanup_state_clear = *reinterpret_cast<const int*>(string + 0xc8) == -1;
}

// Match the native walker's frame and saved registers; its cleanup restores SEH and returns with RET 4.
__declspec(naked) void __fastcall invoke_rejected_object_call(void*, void*, std::uintptr_t) {
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 0xcc
        mov eax, fs:[0]
        mov [ebp-0xc], eax
        mov dword ptr [ebp-4], 0
        push ebx
        push esi
        push edi
        mov ebx, ecx
        jmp dword ptr [ebp+8]
    }
}

// The outer do_load frame saves these registers at different offsets than the inner walker.
__declspec(naked) int __fastcall invoke_rejected_load_return(void*, void*, std::uintptr_t) {
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 0x10
        mov [ebp-8], ebx
        mov [ebp-0xc], esi
        mov [ebp-0x10], edi
        mov esi, ecx
        jmp dword ptr [ebp+8]
    }
}

// Preserve EBX as the outer walker does; execute its actual PUSH/CALL and both continuations.
__declspec(naked) void invoke_saved_object_call(void*, std::uintptr_t) {
    __asm {
        push ebx
        mov ebx, [esp+8]
        call dword ptr [esp+12]
        pop ebx
        ret
    }
}

void verify_reserved_load_storage(rf::HookManager& manager, std::uint8_t* image, std::byte* objects, std::byte* game,
                                  std::string_view group, rf::object_capacity::Layout saved) {
    using namespace rf::object_capacity;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    constexpr Layout requested{2000, 6000}, target{15000, 5500};
    const SaveLayoutProbe probe{SaveLayoutStatus::ready, saved, static_cast<unsigned>(saved.total())};
    auto* unit_lists = image + 0x80aeb0;
    std::array<std::uint8_t, 0x1c * 10> saved_unit_lists{};
    std::memcpy(saved_unit_lists.data(), unit_lists, saved_unit_lists.size());
    std::fill(unit_lists, unit_lists + saved_unit_lists.size(), std::uint8_t{0});
    for (unsigned owner = 0; owner < 10; ++owner) write(unit_lists, owner * 0x1c, base + 0x741d00);
    auto* old_view = static_cast<void**>(allocate_object_list(2 * sizeof(void*)));
    require(old_view != nullptr, "Prepare a native unit view for the saved world");
    old_view[0] = game;
    write(unit_lists, 4, 1);
    write(unit_lists, 8, 2);
    write(unit_lists, 0x10, old_view);

    const auto read_table = [](const void* block, std::size_t offset) {
        void** table{};
        std::memcpy(&table, static_cast<const std::byte*>(block) + offset, sizeof(table));
        return table;
    };
    auto* old_object_table = read_table(objects, 0x14);
    const auto old_count = object_list_allocations;
    LoadStorage prepared;
    object_list_fail_attempt = object_list_attempts + 20;
    require(!prepared.reserve(base, probe, requested) && object_list_allocations == old_count &&
        read_table(objects, 0x14) == old_object_table && read_table(unit_lists, 0x10) == old_view,
        "An exhausted last Units reservation leaves every existing native table unchanged");
    object_list_fail_attempt = 0;
    require(manager.rewrite_byte_group(group, "object_capacity_operands", operand_plan(saved, {})),
        "Start the native load fixture with the stock instruction layout");
    const auto plans = LoadTransition::plans(base);
    manager.install_additional("saved layout hooks", plans);
    const auto finish_call = [&](unsigned rva) {
        return rf::HookRequest{"object call return", rva, {image[rva]}, rf::HookKind::bytes, nullptr, nullptr,
            "object_call_fixture", "fixture", {0xc3}};
    };
    const std::array call_probes{
        layout_probe(image, 0x2541e0, 5, reinterpret_cast<std::uintptr_t>(capture_saved_object_call)),
        layout_probe(image, 0x61cf40, 6, reinterpret_cast<std::uintptr_t>(capture_saved_walker_cleanup)),
        finish_call(0x1a2c8d), finish_call(0x1a2d7e),
    };
    manager.install_additional("saved object call fixture", call_probes);
    saved_object_call_probe = {};
    saved_object_call_probe.image = image;
    // This native pre-call MOV lies outside the hook span and needs the mapped-image relocation.
    const auto saved_objects_operand = *reinterpret_cast<const std::uint32_t*>(image + 0x1a2c79);
    relocate_fixture_operand(image, 0x1a2c79, 0xc0618c);
    FreshInitialization layout_owner;
    require(layout_owner.attach(base, manager, group, requested), "Share the lifetime of the fresh and saved layout owner");
    std::array<std::byte, 0x18> loader{};
    invoke_saved_object_call(loader.data(), base + 0x1a2c77);
    require(saved_object_call_probe.calls == 1 && saved_object_call_probe.objects == objects &&
            saved_object_call_probe.walker == loader.data() && saved_object_call_probe.units == 2000 &&
            saved_object_call_probe.total == 3000,
        "An unbound output call preserves native this/stack arguments and takes the output continuation");
    safetyhook::Context walker{};
    walker.ebx = reinterpret_cast<std::uintptr_t>(loader.data());
    walker.eip = base + 0x1a2c8d;
    const auto invoke_hook = [&](unsigned index, safetyhook::Context& context) {
        reinterpret_cast<void(*)(safetyhook::Context&)>(plans[index].destination)(context);
    };
    {
        const auto saved_top_menu = *reinterpret_cast<const std::uintptr_t*>(image + 0xa3a16c);
        std::array<std::byte, 0x12d0> top_menu{};
        write(top_menu.data(), 0x12cc, std::uintptr_t{1});
        write(image, 0xa3a16c, top_menu.data());
        const auto attempts = object_list_attempts;
        LoadTransition blocked;
        require(!blocked.begin(layout_owner, loader.data(), probe) && object_list_attempts == attempts &&
                read_table(objects, 0x14) == old_object_table && read_table(unit_lists, 0x10) == old_view,
            "An opaque menu callback refuses wide save admission before reserving or replacing either native table");
        write(image, 0xa3a16c, saved_top_menu);
    }
    {
        LoadTransition playing;
        require(playing.begin(layout_owner, loader.data(), probe), "Reserve before the native load state changes");
        require(playing.start_reconstruction(), "Enter the actual rejected world-reconstruction scope");
        write(loader.data(), 4, 1);
        write(game, 0x558, 1);
        write(game, 0x55c, 1);
        const auto calls_before_rejection = saved_object_call_probe.calls;
        const auto cleanup_before_rejection = saved_object_call_probe.cleanup_calls;
        const auto seh_before_rejection = __readfsdword(0);
        const auto refresh_before_rejection = *reinterpret_cast<const int*>(image + 0x806254);
        invoke_rejected_object_call(loader.data(), nullptr, base + 0x1a2c77);
        require(saved_object_call_probe.calls == calls_before_rejection &&
                saved_object_call_probe.cleanup_calls == cleanup_before_rejection + 1 &&
                saved_object_call_probe.cleanup_state_clear && __readfsdword(0) == seh_before_rejection,
            "The installed rejection skips Objects, runs the native walker epilogue and restores its SEH chain");
        require(read_table(objects, 0x14) == old_object_table && read_table(unit_lists, 0x10) == old_view,
            "An executed pre-object refusal retains both existing native table addresses");
        require(invoke_rejected_load_return(loader.data(), nullptr, base + 0x1a6e9b) == 6 &&
                *reinterpret_cast<const int*>(game + 0x558) == 0 &&
                *reinterpret_cast<const int*>(game + 0x55c) == 0,
            "The installed outer result hook returns native error 6 and disables the incomplete world");
        write(image, 0x806254, refresh_before_rejection);
        const auto stock_operands = operand_plan({}, {});
        require(!playing.completed() &&
            std::ranges::all_of(stock_operands, [&](const auto& site) {
                return std::memcmp(image + site.rva, site.expected.data(), site.expected.size()) == 0;
            }), "Refuse to change object bounds while the native game loop can still run");
        write(game, 0x558, 0);
        write(loader.data(), 4, 0);
        walker.eip = base + 0x1a2c8d;
    }
    {
        LoadTransition load;
        const auto attempts = object_list_attempts;
        require(!load.begin(layout_owner, loader.data(), probe, Layout{target.units - 1, target.buildings + 1}) &&
            object_list_attempts == attempts, "Reject an embedded save whose unit boundary differs from the archive");
        object_list_poison = true;
        require(load.begin(layout_owner, loader.data(), probe, target) &&
            object_list_allocations == old_count + 20 && read_table(objects, 0x14) == old_object_table &&
            read_table(unit_lists, 0x10) == old_view, "Reserve both table sets before the native walker begins");
        object_list_poison = false;
        require(load.start_reconstruction(), "Start native reconstruction of the bound world");
        require(!layout_owner.active_layout(), "A same-thread callback must not observe a committed layout during native load");
        const auto prefix_layout = operand_plan({}, {});
        require(std::ranges::all_of(prefix_layout, [&](const auto& site) {
                return std::memcmp(image + site.rva, site.expected.data(), site.expected.size()) == 0;
            }), "Prefix callbacks retain the previous instruction layout until entering Objects::walk_data");
        bool admitted_concurrent{};
        bool inspected_concurrent{};
        std::thread concurrent([&] {
            LoadTransition other;
            std::array<std::byte, 12> other_loader{};
            inspected_concurrent = layout_owner.active_layout().has_value();
            admitted_concurrent = other.begin(layout_owner, other_loader.data(), probe);
        });
        concurrent.join();
        require(!admitted_concurrent && !inspected_concurrent && object_list_allocations == old_count + 20,
            "A concurrent native load cannot inspect a committed layout or reserve a second set of tables");
        invoke_hook(0, walker);
        require(!load.completed() && walker.eip == base + 0x1a2c8d,
            "The same walker on output must leave instructions and buffers alone");
        write(loader.data(), 4, 1);
        // Game::walk_data replaces the loader's 1 with the saved loading value, normally 0.
        write(game, 0x55c, 0);
        const auto allocations = object_list_attempts;
        object_list_fail_attempt = allocations + 1;
        ObjectListRetirementCheck retirement{objects + 0x14, unit_lists + 0x10, old_object_table, old_view};
        object_list_retirement_check = &retirement;
        const auto entry_operands = operand_plan(saved, saved);
        saved_object_call_probe.expected_partition = entry_operands;
        const auto native_calls = saved_object_call_probe.calls;
        invoke_saved_object_call(loader.data(), base + 0x1a2c77);
        object_list_retirement_check = nullptr;
        require(saved_object_call_probe.calls == native_calls + 1 && saved_object_call_probe.objects == objects &&
                saved_object_call_probe.walker == loader.data() && saved_object_call_probe.units == saved.units &&
                saved_object_call_probe.total == saved.total() && saved_object_call_probe.partition_matches,
            "The installed hook and trampoline pass this and walker once with the saved partition already active");
        require(retirement.observed == 2, "Publish both native views before either old table reaches game free");
        require(load.completed() && walker.eip == base + 0x1a2c8d && object_list_attempts == allocations,
            "Publish the widened layout and both table sets before the native rebuild without another allocation");
        require(!layout_owner.live_layout(game) && load.commit_reconstruction() && !layout_owner.live_layout(game),
            "Even an accepted layout stays hidden until the writer leaves the scope");
        object_list_fail_attempt = 0;
    }
    require(manager.remove("saved object call fixture"), "Restore the native object-call destination and continuations");
    saved_object_call_probe = {};
    DWORD operand_protection{};
    require(VirtualProtect(image + 0x1a2c79, sizeof(saved_objects_operand), PAGE_EXECUTE_WRITECOPY, &operand_protection),
        "Prepare restoration of the fixture-only relocation");
    write(image, 0x1a2c79, saved_objects_operand);
    DWORD ignored_protection{};
    require(VirtualProtect(image + 0x1a2c79, sizeof(saved_objects_operand), operand_protection, &ignored_protection) &&
            FlushInstructionCache(GetCurrentProcess(), image + 0x1a2c79, sizeof(saved_objects_operand)),
        "Restore the original pre-call relocation bytes and protection");
    require(layout_owner.active_layout() == target, "Native load releases the writer and publishes the committed layout");
    const auto* main = read_table(objects, 0x14);
    const auto* local_view = read_table(unit_lists, 0x10);
    require(main != old_object_table && local_view != old_view && main[saved.units] == game && local_view[0] == game &&
        !main[target.total() - 1] && !local_view[target.units - 1] && !read_table(unit_lists, 0x1c + 0x10) &&
        object_list_allocations == 6,
        "Keep native object IDs and view references, zero new slots and free all unused reservations");
    require(read_table(unit_lists, 8 * 0x1c + 0x10) && read_table(unit_lists, 9 * 0x1c + 0x10),
        "The native rebuild must have preallocated unit views for both existing neutral tables");
    require(read_live_layout(base, game) == target && !read_live_layout(base, game + 4),
        "Report the actual unit and building limits only for the current initialized world");
    write(game, 0x6c0, saved.total());
    require(!read_live_layout(base, game), "A serialized total from the previous load phase does not describe the live layout");
    write(game, 0x6c0, target.total());
    {
        LoadTransition preflight;
        const SaveLayoutProbe second{SaveLayoutStatus::ready, target, static_cast<unsigned>(target.total())};
        require(preflight.begin(layout_owner, loader.data(), second),
            "Reserve a candidate load without starting the native walker");
    }
    require(layout_owner.live_layout(game) == target, "A preflight refusal preserves the previous publication");
    {
        LoadTransition damaged;
        const SaveLayoutProbe second{SaveLayoutStatus::ready, target, static_cast<unsigned>(target.total())};
        require(damaged.begin(layout_owner, loader.data(), second), "Admit the verified prefix for a subsequent load");
        require(damaged.start_reconstruction(), "Start the native load before simulating a late failure");
        invoke_hook(0, walker);
        write(unit_lists, 0, std::uintptr_t{0});
        invoke_hook(1, walker);
        require(!damaged.completed() && walker.eip == base + 0x1a356a && object_list_allocations == 6,
            "Return from the walker using its native cleanup when a late descriptor is incompatible");
        write(unit_lists, 0, base + 0x741d00);
        std::array<std::uintptr_t, 5> saved_registers{13,17,19,0,0};
        safetyhook::Context outer{};
        outer.esi = reinterpret_cast<std::uintptr_t>(loader.data());
        outer.ebp = reinterpret_cast<std::uintptr_t>(&saved_registers[4]);
        write(game, 0x558, 1);
        write(game, 0x55c, 1);
        const auto restore_refresh = *reinterpret_cast<const int*>(image + 0x806254);
        invoke_hook(2, outer);
        require(outer.eax == 6 && outer.ebx == 19 && outer.esi == 17 && outer.edi == 13 &&
            outer.eip == base + 0x1a6f96 && *reinterpret_cast<const int*>(game + 0x558) == 0 &&
            *reinterpret_cast<const int*>(game + 0x55c) == 0,
            "Return the native load error using the saved registers and inactive world state");
        write(image, 0x806254, restore_refresh);
        require(!damaged.commit_reconstruction(), "A failed walker cannot be committed");
    }
    require(read_live_layout(base, game) == target && !layout_owner.live_layout(game) &&
            !layout_owner.active_layout() && !layout_owner.matches_active_layout(game),
        "A rejected world may still have matching bounds but is unavailable to replay and recovery");
    {
        LoadTransition damaged;
        const SaveLayoutProbe second{SaveLayoutStatus::ready, target, static_cast<unsigned>(target.total())};
        require(damaged.begin(layout_owner, loader.data(), second), "Admit the prefix before checking the list stream");
        walker.eip = base + 0x254284;
        invoke_hook(0, walker);
        walker.edi = 9;
        walker.esi = reinterpret_cast<std::uintptr_t>(objects + 4);
        const auto inspect = std::ranges::find(plans, 0x254284u, &rf::HookRequest::rva);
        require(inspect != plans.end(), "Reserve the shared object-list check");
        invoke_hook(static_cast<unsigned>(inspect - plans.begin()), walker);
        require(walker.eip == base + 0x2543ac, "Refuse an unbound list stream through the Objects walker epilogue");
        invoke_hook(1, walker);
        require(!damaged.completed() && walker.eip == base + 0x1a356a,
            "An object-list refusal must bypass the native unit-view reconstruction");
    }
    require(object_list_allocations == 6, "An object-list refusal releases its reserved buffers");

    const std::array stream_probes{
        layout_probe(image, 0x63a5a0, 5, reinterpret_cast<std::uintptr_t>(save_layout_tell)),
        layout_probe(image, 0x63a560, 5, reinterpret_cast<std::uintptr_t>(save_layout_seek)),
        layout_probe(image, 0x63a650, 5, reinterpret_cast<std::uintptr_t>(save_layout_read)),
    };
    manager.install_additional("object allocation stream", stream_probes);
    const auto invoke_at = [&](unsigned rva, safetyhook::Context& context) {
        const auto hook = std::ranges::find(plans, rva, &rf::HookRequest::rva);
        require(hook != plans.end() && hook->destination, "Find the installed allocation callback");
        context.eip = base + rva;
        invoke_hook(static_cast<unsigned>(hook - plans.begin()), context);
    };
    auto* const list = objects + 4;
    std::array<std::byte, 0x1c> saved_descriptor;
    std::memcpy(saved_descriptor.data(), list, saved_descriptor.size());
    for (const bool no_table : {true, false}) {
        SaveLayoutStream wire;
        wire.bytes.resize(36);
        write(wire.bytes.data(), 4, 3u);
        write(wire.bytes.data(), 8, 3u);
        std::fill_n(wire.bytes.data() + 15, 3, std::uint8_t{1});
        write(wire.bytes.data(), 30, 3u);
        write(loader.data(), 0x14, &wire);
        std::array<void*, 3> slots{game, reinterpret_cast<void*>(1), reinterpret_cast<void*>(1)};
        {
            LoadTransition allocation;
            const SaveLayoutProbe second{SaveLayoutStatus::ready, target, static_cast<unsigned>(target.total())};
            require(allocation.begin(layout_owner, loader.data(), second, {}, &wire), "Reserve an expanded save allocation");
            write(loader.data(), 4, 1);
            invoke_at(0x1a2c7d, walker);
            walker.edi = 9;
            walker.esi = reinterpret_cast<std::uintptr_t>(list);
            invoke_at(0x254284, walker);
            require(walker.eip == base + 0x254284 && wire.position == 4, "Admit the verified native list and rewind");
            write(list, 4, no_table ? 0 : 3);
            write(list, 8, 3);
            write(list, 0x10, no_table ? nullptr : slots.data());
            invoke_at(0x5d7b5, walker);
            if (no_table) {
                require(walker.eip == base + 0x5d8c8 && *reinterpret_cast<const int*>(list + 8) == 0,
                    "A failed table allocation must leave a coherent empty descriptor");
            } else {
                require(walker.eip == base + 0x5d7b5, "A reserved native pointer table must continue");
                std::array<std::uintptr_t, 2> frame{};
                safetyhook::Context factory{};
                factory.ebp = reinterpret_cast<std::uintptr_t>(frame.data());
                invoke_at(0x245219, factory);
                require(factory.eip == base + 0x245219, "An unrelated factory caller keeps its native error path");
                frame[1] = base + 0x5d853;
                invoke_at(0x245219, factory);
                require(factory.eip == base + 0x2452c0, "Return null through the factory epilogue before the error dialog");
                walker.edi = 1;
                walker.eax = 0;
                invoke_at(0x5d853, walker);
                require(walker.eip == base + 0x5d8c8 && slots[0] == game && !slots[1] && !slots[2],
                    "An instance failure retains constructed objects and clears all pending occupancy markers");
            }
            invoke_at(0x25428d, walker);
            require(walker.eip == base + 0x2543ac, "A native allocation failure must leave the outer object walker");
            invoke_at(0x1a2c83, walker);
            require(walker.eip == base + 0x1a356a && !allocation.completed(),
                "The failed native object load must bypass publication and use the load cleanup");
        }
        std::memcpy(list, saved_descriptor.data(), saved_descriptor.size());
        require(object_list_allocations == 6, "A failed native allocation releases the host reservations");
    }
    for (const bool consume_spare : {false, true}) {
        SaveLayoutStream wire;
        wire.bytes.resize(26);
        write(wire.bytes.data(), 4, 1u);
        write(wire.bytes.data(), 8, 1u);
        wire.bytes[15] = 1;
        write(wire.bytes.data(), 20, 1u);
        write(loader.data(), 0x14, &wire);
        void* transferred{};
        {
            LoadTransition payload;
            const SaveLayoutProbe second{SaveLayoutStatus::ready, target, static_cast<unsigned>(target.total())};
            require(payload.begin(layout_owner, loader.data(), second, {}, &wire), "Reserve an expanded object payload");
            invoke_at(0x1a2c7d, walker);
            walker.edi = 9;
            walker.esi = reinterpret_cast<std::uintptr_t>(list);
            invoke_at(0x254284, walker);
            require(walker.eip == base + 0x254284 && wire.position == 4, "Accept the object-list envelope before payload");
            walker.ecx = reinterpret_cast<std::uintptr_t>(game);
            const auto attempts = object_list_attempts;
            invoke_at(0x5d8ba, walker);
            require(walker.eip == base + 0x5d8ba && object_list_attempts == attempts + 1,
                "Reserve a spare before entering the native object payload");
            safetyhook::Context path{};
            path.esi = walker.ebx;
            path.edi = walker.ecx + 4;
            invoke_at(0x2478bf, path);
            require(!path.eax, "An unrelated object must not receive the spare");
            path.edi = walker.ecx;
            path.eax = 0x1234;
            invoke_at(0x2478bf, path);
            require(path.eax == 0x1234, "A successful native allocation keeps its own storage");
            if (consume_spare) {
                path.eax = 0;
                invoke_at(0x2478bf, path);
                transferred = reinterpret_cast<void*>(path.eax);
                require(transferred, "Supply the spare before the native path can skip the serialized array");
                object_list_fail_attempt = object_list_attempts + 1;
                invoke_at(0x5d8ba, walker);
                object_list_fail_attempt = 0;
                require(walker.eip == base + 0x5d8c8, "Failure to replenish the spare exits before another payload");
                invoke_at(0x25428d, walker);
                require(walker.eip == base + 0x2543ac, "A failed payload leaves the native object walker");
                invoke_at(0x1a2c83, walker);
                require(walker.eip == base + 0x1a356a && !payload.completed(), "Skip rebuilding after the payload refusal");
            }
        }
        require(object_list_allocations == 6 + (consume_spare ? 1 : 0), "Release only unused spare storage");
        if (transferred) release_object_list(transferred);
    }
    relocate_fixture_operand(image, 0x748d9c, 0x41bff0);
    relocate_fixture_operand(image, 0x730c88, 0x43d950);
    relocate_fixture_operand(image, 0x73c530, 0x43d950);
    enum class PathCase { complete, empty, invalid, allocation, short_count, short_header, short_data };
    for (const auto scenario : {PathCase::complete, PathCase::empty, PathCase::invalid, PathCase::allocation,
                                PathCase::short_count, PathCase::short_header, PathCase::short_data}) {
        write(loader.data(), 0, base + (scenario == PathCase::empty ? 0x73c530 : 0x730c88));
        SaveLayoutStream wire;
        wire.bytes.resize(26);
        write(wire.bytes.data(), 4, 1u);
        write(wire.bytes.data(), 8, 1u);
        wire.bytes[15] = 1;
        write(wire.bytes.data(), 20, 1u);
        write(loader.data(), 0x14, &wire);

        LoadTransition path_payload;
        const SaveLayoutProbe second{SaveLayoutStatus::ready, target, static_cast<unsigned>(target.total())};
        require(path_payload.begin(layout_owner, loader.data(), second, {}, &wire), "Accept the wider saved layout");
        invoke_at(0x1a2c7d, walker);
        walker.edi = 9;
        walker.esi = reinterpret_cast<std::uintptr_t>(list);
        invoke_at(0x254284, walker);
        require(walker.eip == base + 0x254284, "Bind the list before reading the path");
        alignas(4) std::array<std::byte, 0x48> object{};
        alignas(4) std::array<std::byte, 0x1c> array{};
        write(object.data(), 0x44, array.data());
        walker.ecx = reinterpret_cast<std::uintptr_t>(object.data());
        invoke_at(0x5d8ba, walker);
        require(walker.eip == base + 0x5d8ba, "Bind the current object before reading its path array");

        wire.position = 26;
        wire.bytes.resize(50, 0x5a);
        const bool empty = scenario == PathCase::empty;
        write(wire.bytes.data(), 26, empty ? 0 : 3);
        write(wire.bytes.data(), 30, scenario == PathCase::invalid ? 2 : 4);
        write(wire.bytes.data(), 34, std::int16_t{-1});
        wire.bytes[36] = 0x12;
        if (scenario == PathCase::short_count) wire.bytes.resize(29);
        if (scenario == PathCase::short_header) wire.bytes.resize(36);
        if (scenario == PathCase::short_data) wire.bytes.resize(48);

        const auto reader_checks = std::array{
            std::pair{0x20cf50u, 0x20d028u}, std::pair{0x1d7eb0u, 0x1d7f26u},
            std::pair{0x242520u, 0x242586u}, std::pair{0x22f2a8u, 0x22f35bu}, std::pair{0x22f322u, 0x22f35au},
        };
        safetyhook::Context reader{};
        reader.esi = walker.ecx;
        reader.edi = reader.ebx = walker.ebx;
        invoke_at(0x20cf50, reader);
        require(reader.eip == base + 0x20cf50, "A healthy load keeps reading the rest of the unit");

        const auto before = object_list_allocations;
        if (scenario == PathCase::allocation) object_list_fail_attempt = object_list_attempts + 1;
        invoke_saved_path(object.data(), loader.data(), base + 0x247910);
        object_list_fail_attempt = 0;
        auto* const data = *reinterpret_cast<void**>(array.data() + 0x10);
        if (scenario == PathCase::complete || empty) {
            invoke_at(0x20cf50, reader);
            require(reader.eip == base + 0x20cf50 && wire.position == (empty ? 30 : 49),
                    "Consume exactly the saved path and leave the next field for the native reader");
            if (empty) {
                require(!data && object_list_allocations == before, "An empty path has only a length");
            } else {
                require(data && !std::memcmp(data, wire.bytes.data() + 37, 12) &&
                        *reinterpret_cast<int*>(array.data() + 4) == 3 &&
                        *reinterpret_cast<int*>(array.data() + 8) == 4 &&
                        *reinterpret_cast<std::int16_t*>(array.data() + 0xc) == -1 &&
                        array[0x14] == std::byte{0x12}, "Restore path data and the native descriptor fields");
                release_object_list(data);
            }
            continue;
        }
        require(!data && !*reinterpret_cast<int*>(array.data() + 8) && object_list_allocations == before,
                "A refused path leaves the descriptor empty and releases any partial data");

        for (const auto& [continuation, exit] : reader_checks) {
            reader.esi = walker.ecx + 4;
            invoke_at(continuation, reader);
            require(reader.eip == base + continuation, "Leave unrelated object readers alone");
            reader.esi = walker.ecx;
            invoke_at(continuation, reader);
            require(reader.eip == base + exit, "Use each native reader epilogue before reading any more fields");
        }
        std::uintptr_t early[]{base + 0x22f2a8, 0};
        invoke_building_reader(object.data(), loader.data(), early);
        invoke_at(0x5d8c3, walker);
        require(walker.eip == base + 0x5d8c8, "Skip the next object after the failed path");
        invoke_at(0x25428d, walker);
        require(walker.eip == base + 0x2543ac, "Return the path failure from the full object walker");
        invoke_at(0x1a2c83, walker);
        require(walker.eip == base + 0x1a356a && !path_payload.completed(), "Skip rebuilding after the path failure");
    }
    require(object_list_allocations == 6, "Release reservations after every path array case");
    relocate_fixture_operand(image, 0x23095f, 0xecd9d4);
    relocate_fixture_operand(image, 0x230966, 0xecd9c4);
    for (const auto operand : {0x72707, 0x7277b}) relocate_fixture_operand(image, operand, 0xc8d9c0);
    for (const auto operand : {0x72710, 0x72784}) relocate_fixture_operand(image, operand, 0xc8d9c8);
    relocate_fixture_operand(image, 0x23099d, 0xac54f0);
    relocate_fixture_operand(image, 0x15e0b4, 0xac5424);
    enum class QueueCase { valid, invalid, missing, short_count, short_item };
    const auto check_queue = [&](int size, QueueCase scenario, void* expected_block = nullptr) {
        SaveLayoutStream wire;
        wire.bytes.resize(26);
        write(wire.bytes.data(), 4, 1u);
        write(wire.bytes.data(), 8, 1u);
        wire.bytes[15] = 1;
        write(wire.bytes.data(), 20, 1u);
        write(loader.data(), 0x14, &wire);
        LoadTransition queue_load;
        const SaveLayoutProbe second{SaveLayoutStatus::ready, target, static_cast<unsigned>(target.total())};
        require(queue_load.begin(layout_owner, loader.data(), second, {}, &wire), "Accept the queue fixture");
        invoke_at(0x1a2c7d, walker);
        walker.edi = 9;
        walker.esi = reinterpret_cast<std::uintptr_t>(list);
        invoke_at(0x254284, walker);
        alignas(4) std::array<std::byte, 0xdc> building{};
        walker.ecx = reinterpret_cast<std::uintptr_t>(building.data());
        invoke_at(0x5d8ba, walker);
        wire.position = 26;
        wire.bytes.resize(31 + size * 18);
        write(wire.bytes.data(), 26, size);
        for (int i = 0; i < size * 18; ++i) wire.bytes[30 + i] = static_cast<std::uint8_t>(i + 1);
        if (scenario == QueueCase::short_count) wire.bytes.resize(29);
        if (scenario == QueueCase::short_item) wire.bytes.resize(29 + size * 18);
        const auto before = object_list_allocations;
        if (scenario == QueueCase::missing) object_list_fail_attempt = object_list_attempts + 1;
        std::uintptr_t frame[]{0, base + 0x22f322};
        safetyhook::Context queue{};
        queue.ebx = walker.ebx;
        queue.esi = walker.ecx + 0x88;
        queue.ebp = reinterpret_cast<std::uintptr_t>(frame);
        invoke_at(0x230610, queue);
        object_list_fail_attempt = 0;
        require(queue.eip == base + 0x23065e, "Exit through the native queue return");
        auto* slots = *reinterpret_cast<std::uint8_t**>(building.data() + 0x8c);
        const auto count = *reinterpret_cast<int*>(building.data() + 0x88);
        if (scenario == QueueCase::valid) {
            if (expected_block) require(slots == expected_block, "Use the supplied pool block");
            require(count == size && wire.position == 30 + size * 18 && (slots != nullptr) == (size > 0),
                    "Consume exactly the queue size and its stored entries");
            for (int i = 0; i < size; ++i) {
                const auto* entry = slots + i * 20;
                require(!std::memcmp(entry, wire.bytes.data() + 30 + i * 18, 18) && !entry[18] && !entry[19],
                        "Preserve every queue item and native padding");
            }
            if (slots) release_object_list(slots);
        } else {
            require(!count && !slots && object_list_allocations == before, "Reject incomplete queue storage");
            std::uintptr_t late[]{base + 0x22f322, 1};
            invoke_building_reader(building.data(), loader.data(), late);
            invoke_at(0x5d8c3, walker);
            require(walker.eip == base + 0x5d8c8, "Stop before another object after a queue refusal");
        }
    };
    for (const int size : {0, 2, 10, 20}) check_queue(size, QueueCase::valid);
    check_queue(3, QueueCase::invalid);
    check_queue(2, QueueCase::missing);
    check_queue(2, QueueCase::short_count);
    check_queue(10, QueueCase::short_item);
    // One recycled node already fills the stack. A second node is about to leave the queue pool.
    auto* const recycler = image + 0x88d9c0;
    auto* const pool = image + 0xacd9c4;
    std::array<std::uint8_t, 16> old_recycler{};
    std::array<std::uint8_t, 0x1c> old_pool{};
    std::memcpy(old_recycler.data(), recycler, old_recycler.size());
    std::memcpy(old_pool.data(), pool, old_pool.size());
    auto** const prior = static_cast<void**>(allocate_object_list(sizeof(void*)));
    auto* const block = allocate_object_list(40);
    require(prior && block, "Prepare a populated building queue pool");
    std::memset(block, 0xa5, 40);
    std::array<void*, 4> previous_node{}, node{};
    prior[0] = previous_node.data();
    node = {node.data(), node.data(), block, nullptr};
    write(recycler, 0, prior);
    write(recycler, 4, 1);
    write(recycler, 8, 1);
    write(pool, 0xc, 1);
    write(pool, 0x10, node.data());
    check_queue(2, QueueCase::missing);
    require(*reinterpret_cast<void***>(recycler) == prior && prior[0] == previous_node.data() &&
            *reinterpret_cast<int*>(pool + 0xc) == 1 && *reinterpret_cast<void**>(pool + 0x10) == node.data(),
            "A failed recycler expansion must retain the queue and the old stack");
    check_queue(2, QueueCase::valid, block);
    auto** const grown = *reinterpret_cast<void***>(recycler);
    require(grown && *reinterpret_cast<int*>(recycler + 4) == 2 && *reinterpret_cast<int*>(recycler + 8) == 2 &&
            grown[0] == previous_node.data() && grown[1] == node.data() &&
            !*reinterpret_cast<int*>(pool + 0xc) && !*reinterpret_cast<void**>(pool + 0x10),
            "Reuse must retire exactly one node and preserve earlier recycled nodes");
    std::memcpy(recycler, old_recycler.data(), old_recycler.size());
    std::memcpy(pool, old_pool.data(), old_pool.size());
    release_object_list(grown);
    require(object_list_allocations == 6, "Release reservations after the building queue cases");
    const auto check_movement = [&](int capacity, int length, int available, bool fail_heap, bool accept) {
        SaveLayoutStream wire;
        wire.bytes.resize(26);
        write(wire.bytes.data(), 4, 1u);
        write(wire.bytes.data(), 8, 1u);
        wire.bytes[15] = 1;
        write(wire.bytes.data(), 20, 1u);
        write(loader.data(), 0x14, &wire);
        write(loader.data(), 0xc, 2);
        LoadTransition movement;
        const SaveLayoutProbe second{SaveLayoutStatus::ready, target, static_cast<unsigned>(target.total())};
        require(movement.begin(layout_owner, loader.data(), second, {}, &wire), "Accept the movement fixture");
        invoke_at(0x1a2c7d, walker);
        walker.edi = 9;
        walker.esi = reinterpret_cast<std::uintptr_t>(list);
        invoke_at(0x254284, walker);
        alignas(4) std::array<std::byte, 0x158> unit{};
        unit[0xb7] = std::byte{0x41};
        walker.ecx = reinterpret_cast<std::uintptr_t>(unit.data());
        invoke_at(0x5d8ba, walker);
        wire.position = 26;
        wire.bytes.resize(26 + 120 + 33, 0x71);
        write(wire.bytes.data(), 26 + 111, capacity);
        write(wire.bytes.data(), 26 + 115, length);
        wire.bytes[26 + 119] = 0xff;
        wire.bytes.resize(26 + available);
        const auto before = object_list_allocations;
        if (fail_heap) object_list_fail_attempt = object_list_attempts + 1;
        invoke_unit_movement(unit.data(), loader.data(), base + 0x20cfbc);
        object_list_fail_attempt = 0;
        auto* const points = *reinterpret_cast<std::uint8_t**>(unit.data() + 0xb8);
        require(unit[0xb7] == std::byte{0x41}, "Keep the byte between fixed fields and movement stack intact");
        if (accept) {
            require(wire.position == 26 + 120 + length * 16 &&
                    !std::memcmp(unit.data() + 0x48, wire.bytes.data() + 26, 111) &&
                    !std::memcmp(unit.data() + 0xbc, wire.bytes.data() + 137, 9) &&
                    (points != nullptr) == (capacity > 0), "Restore the unit and stop before its orders");
            if (points) {
                require(!std::memcmp(points, wire.bytes.data() + 146, length * 16) &&
                        std::all_of(points + length * 16, points + capacity * 16, [](auto byte) { return !byte; }),
                        "Copy live path points and clear the unused capacity");
                release_object_list(points);
            }
        } else {
            require(!points && unit[0x48] == std::byte{} && object_list_allocations == before,
                    "A failed movement read must leave the unit unmodified and release any buffer");
            invoke_at(0x5d8c3, walker);
            require(walker.eip == base + 0x5d8c8, "An incomplete movement block must stop the object loop");
        }
    };
    check_movement(0, 0, 121, false, true);
    check_movement(2, 0, 121, false, true);
    check_movement(3, 2, 153, false, true);
    check_movement(1, 2, 153, false, false);
    check_movement(2, -1, 120, false, false);
    check_movement(2, 2, 119, false, false);
    check_movement(2, 2, 151, false, false);
    check_movement(2, 2, 153, true, false);
    require(object_list_allocations == 6, "Release reservations after the movement cases");
    auto* const order_pool = image + 0x88da90;
    std::array<std::byte, 12> saved_pool{};
    std::memcpy(saved_pool.data(), order_pool, 12);
    const auto check_orders = [&](int type, int available, int fail, bool reuse, bool accept,
                                  const std::vector<std::uint8_t>* original = nullptr) {
        SaveLayoutStream wire;
        wire.bytes.resize(26);
        write(wire.bytes.data(), 4, 1u);
        write(wire.bytes.data(), 8, 1u);
        wire.bytes[15] = 1;
        write(wire.bytes.data(), 20, 1u);
        write(loader.data(), 0x14, &wire);
        write(loader.data(), 0xc, 4);
        LoadTransition orders;
        const SaveLayoutProbe second{SaveLayoutStatus::ready, target, static_cast<unsigned>(target.total())};
        require(orders.begin(layout_owner, loader.data(), second, {}, &wire), "Accept the order fixture");
        invoke_at(0x1a2c7d, walker);
        walker.edi = 9;
        walker.esi = reinterpret_cast<std::uintptr_t>(list);
        invoke_at(0x254284, walker);
        alignas(4) std::array<std::byte, 0x158> unit{};
        walker.ecx = reinterpret_cast<std::uintptr_t>(unit.data());
        invoke_at(0x5d8ba, walker);
        wire.position = 26;
        wire.bytes.resize(126, 0x71);
        auto* const payload = wire.bytes.data() + 26;
        write(payload, 0, type <= 0 ? type : 2);
        write(payload, 4, 27);
        payload[8] = 9;
        write(payload, 10, type);
        payload[14] = 7;
        const bool patrol = type == 17 || type == 22;
        if (patrol) {
            for (auto offset : {20, 35}) {
                write(payload, offset, 1);
                write(payload, offset + 4, 2);
                write(payload, offset + 7 + 4, offset);
            }
            payload[50] = 0x35;
        }
        if (original) {
            wire.bytes.resize(26);
            wire.bytes.insert(wire.bytes.end(), original->begin(), original->end());
        }
        wire.bytes.resize(26 + available);
        alignas(4) std::array<std::byte, 16> recycled{};
        auto* entry = recycled.data();
        write(order_pool, 0, &entry);
        write(order_pool, 4, 1);
        write(order_pool, 8, int(reuse));
        const auto before = object_list_allocations;
        if (fail) object_list_fail_attempt = object_list_attempts + fail;
        invoke_unit_movement(unit.data(), loader.data(), base + 0x20cfdf);
        object_list_fail_attempt = 0;
        auto* const head = *reinterpret_cast<std::byte**>(unit.data() + 0xdc);
        const auto count = *reinterpret_cast<int*>(unit.data() + 0xd8);
        require(*reinterpret_cast<int*>(order_pool + 8) == int(reuse && !(accept && type)),
                "Commit recycled nodes only after the last order succeeds");
        if (accept && type) {
            auto* const first = head ? *reinterpret_cast<std::byte**>(head) : nullptr;
            require(count == 2 && first && (!reuse || first == entry) &&
                    *reinterpret_cast<std::byte**>(first) == head &&
                    *reinterpret_cast<std::byte**>(head + 4) == first &&
                    *reinterpret_cast<std::byte**>(first + 4) == head &&
                    head[12] == std::byte{7} && first[12] == std::byte{9} &&
                    *reinterpret_cast<std::byte**>(unit.data() + 0xd4) == head &&
                    wire.position == 26 + available - 1, "Restore the order ring and stop before the next field");
            if (type == 25 && !original) {
                const auto prior_unit = unit;
                const std::array<const void*, 1> records{unit.data()};
                const auto inspected = rf::ee2024::query_preserving_order_cursors(records, [&] {
                    using GetAction = const void*(__thiscall*)(void*);
                    const auto* action = reinterpret_cast<GetAction>(base + 0x208450)(unit.data());
                    require(action == *reinterpret_cast<const void* const*>(first + 8) &&
                            *reinterpret_cast<const void* const*>(unit.data() + 0xd4) == first,
                            "The real native action lookup must move its current cursor to the tail");
                    return action ? 1 : -1;
                });
                require(inspected == 1 && unit == prior_unit,
                        "Restore the complete unit after an actual native get_action query");
            }
            if (original) require(save_order_list(base, unit.data() + 0xc8) == *original,
                                  "Native writer must reproduce the complete original order pair");
            for (auto* item : {head, first}) {
                auto* const order = *reinterpret_cast<std::byte**>(item + 8);
                if (patrol && item == head && !original) {
                    auto* const root = order - (type == 17 ? 0x60 : 0x5c);
                    require(order[4] == std::byte{0x35} && **reinterpret_cast<int**>(root + 0x14) == 20 &&
                            **reinterpret_cast<int**>(root + 0x30) == 35, "Restore both patrol axes and final flags");
                } else require(order[4] == std::byte{0x71}, "Read native fixed order fields");
                using Destroy = void*(__thiscall*)(void*, unsigned);
                (**reinterpret_cast<Destroy**>(order))(order, 1);
                if (item != entry) release_object_list(item - 4);
            }
        } else {
            require(!count && !head && !*reinterpret_cast<void**>(unit.data() + 0xd4),
                    "Never publish a partial order list");
            if (!accept) {
                invoke_at(0x5d8c3, walker);
                require(walker.eip == base + 0x5d8c8, "An incomplete order must stop the object loop");
            } else require(wire.position == 30, "Only the count is present for an empty list");
        }
        require(object_list_allocations == before, "Release every order and newly allocated node");
    };
    check_orders(0, 5, 0, false, true);
    check_orders(-1, 4, 0, false, false);
    check_orders(5, 15, 0, true, false);
    check_orders(25, 14, 0, true, false);
    check_orders(25, 51, 0, false, false);
    check_orders(25, 53, 0, true, true);
    for (int fail = 1; fail <= 4; ++fail) check_orders(25, 53, fail, false, false);
    check_orders(17, 76, 0, true, true);
    check_orders(22, 72, 0, false, true);
    check_orders(17, 49, 0, true, false);
    check_orders(22, 72, 8, false, false);
    for (int type = 1; type <= 27; ++type) {
        if (type == 5) continue;
        const auto before = object_list_allocations;
        const auto original = original_order_pair(base, type);
        require(object_list_allocations == before, "Release both orders made by the stock writer fixture");
        const auto size = static_cast<int>(original.size());
        check_orders(type, size + 1, 0, true, true, &original);
        for (int cut = 10; cut < size; ++cut)
            check_orders(type, cut, 0, false, false, &original);
        check_orders(type, size, 4, false, false, &original); // Second order's factory allocation.
        if (type != 17 && type != 22) {
            // Fixed walkers may transfer the same field more than once. Use a consistent nonzero pattern.
            auto populated = original;
            std::fill(populated.begin() + 15, populated.end(), std::uint8_t{0x71});
            check_orders(type, size + 1, 0, false, true, &populated);
        }
    }
    std::memcpy(order_pool, saved_pool.data(), 12);

    relocate_fixture_operand(image, 0x6d0b1, 0xb4178c);
    relocate_fixture_operand(image, 0x6d0d6, 0xb22a28);
    relocate_fixture_operand(image, 0x1dbc87, 0xb417a0);
    relocate_fixture_operand(image, 0x1dbc9c, 0xb41798);
    relocate_fixture_operand(image, 0x741798, 0x5e0210);
    relocate_fixture_operand(image, 0x1e04e1, 0xb41798);
    relocate_fixture_operand(image, 0x1e04f8, 0xb22a28);
    relocate_fixture_operand(image, 0x1e0503, 0xac5500);
    const auto save_figures = [&](void* unit) {
        NativeFieldOutput output;
        invoke_unit_movement(unit, &output, base + 0x20cff1);
        return std::move(output.bytes);
    };
    alignas(4) std::array<std::byte, 0x158> source_unit{};
    alignas(4) std::array<std::byte, 0xf0> left{}, right{};
    write(left.data(), 0, image + 0x741798);
    write(right.data(), 0, image + 0x741798);
    std::memset(left.data() + 8, 0x34, 0x9b);
    std::memset(right.data() + 8, 0x79, 0x9b);
    std::array<std::byte*, 5> figures{left.data(), nullptr, right.data()};
    const auto empty_figures = save_figures(source_unit.data());
    write(source_unit.data(), 0xe8, 3);
    write(source_unit.data(), 0xec, 5);
    write(source_unit.data(), 0xf0, std::int16_t{-1});
    write(source_unit.data(), 0xf4, figures.data());
    source_unit[0xf8] = std::byte{0x42};
    const auto sparse = save_figures(source_unit.data());
    require(sparse.size() == 330 && sparse[10] == 2 && sparse[11] == 1 && !sparse[12] && sparse[13] == 1,
            "Stock writer emits presence bytes, repeated capacity and two figure records");
    write(source_unit.data(), 0xec, 3);
    const auto full = save_figures(source_unit.data());
    const auto check_figures = [&](std::vector<std::uint8_t> bytes, int fail, bool accept) {
        SaveLayoutStream wire;
        wire.bytes.resize(26);
        write(wire.bytes.data(), 4, 1u);
        write(wire.bytes.data(), 8, 1u);
        wire.bytes[15] = 1;
        write(wire.bytes.data(), 20, 1u);
        write(loader.data(), 0x14, &wire);
        write(loader.data(), 0xc, 8);
        LoadTransition graphics;
        const SaveLayoutProbe second{SaveLayoutStatus::ready, target, static_cast<unsigned>(target.total())};
        require(graphics.begin(layout_owner, loader.data(), second, {}, &wire), "Accept the figure fixture");
        invoke_at(0x1a2c7d, walker);
        walker.edi = 9;
        walker.esi = reinterpret_cast<std::uintptr_t>(list);
        invoke_at(0x254284, walker);
        alignas(4) std::array<std::byte, 0x158> unit{};
        walker.ecx = reinterpret_cast<std::uintptr_t>(unit.data());
        invoke_at(0x5d8ba, walker);
        wire.position = 26;
        wire.bytes.insert(wire.bytes.end(), bytes.begin(), bytes.end());
        if (accept) wire.bytes.push_back(0x81);
        const auto before = object_list_allocations;
        if (fail) object_list_fail_attempt = object_list_attempts + fail;
        object_list_poison = true;
        invoke_unit_movement(unit.data(), loader.data(), base + 0x20cff1);
        object_list_poison = false;
        object_list_fail_attempt = 0;
        auto** const slots = *reinterpret_cast<std::byte***>(unit.data() + 0xf4);
        if (accept) {
            require(static_cast<std::size_t>(wire.position) + 1 == wire.bytes.size() &&
                    save_figures(unit.data()) == bytes, "Preserve the following field and all serialized figures");
            if (bytes.size() > 4) {
                require(slots && slots[0] && !slots[1] && slots[2] &&
                        (bytes[4] == 3 || (!slots[3] && !slots[4])), "Keep holes and clear unused figure slots");
                for (auto index : {0, 2}) {
                    auto* const guy = slots[index];
                    require(*reinterpret_cast<int*>(guy - 4) == 1 &&
                            *reinterpret_cast<void**>(guy + 4) == image + 0x7417a0 &&
                            !*reinterpret_cast<void**>(guy + 0xdc), "Retain the native vector header and constructor state");
                    reinterpret_cast<void(__thiscall*)(void*)>(base + 0x1e04c0)(guy);
                    release_object_list(guy - 4);
                }
                release_object_list(slots);
            } else require(!slots, "Zero figures require no pointer table");
        } else {
            invoke_at(0x5d8c3, walker);
            require(walker.eip == base + 0x5d8c8 &&
                    std::all_of(unit.begin() + 0xe8, unit.begin() + 0xf9, [](auto b) { return b == std::byte{}; }),
                    "A failed figure read must stop the object loop without publishing a partial table");
        }
        require(object_list_allocations == before, "Release figure storage including incomplete records");
    };
    check_figures(empty_figures, 0, true);
    check_figures(sparse, 0, true);
    check_figures(full, 0, true);
    for (int fail = 1; fail <= 3; ++fail) check_figures(sparse, fail, false);
    for (int cut : {3, 10, 13, 19, 174, 329})
        check_figures({sparse.begin(), sparse.begin() + cut}, 0, false);
    for (int offset : {0, 4, 12, 14, 18}) {
        auto malformed = sparse;
        malformed[offset] = offset == 0 ? 6 : 2;
        check_figures(malformed, 0, false);
    }

    relocate_fixture_operand(image, 0x7426ac, 0x470e90);
    relocate_fixture_operand(image, 0x70ead, 0xac54f0);
    relocate_fixture_operand(image, 0x70ec4, 0xb42168);
    relocate_fixture_operand(image, 0x70a0c, 0xb42168);
    std::uintptr_t gather_frame[]{base + 0x22f322, 1};
    const auto save_gather = [&](void* building) {
        NativeFieldOutput output;
        invoke_building_reader(building, &output, gather_frame);
        return std::move(output.bytes);
    };
    alignas(4) std::array<std::byte, 0xdc> source_building{};
    write(source_building.data(), 0xb8, image + 0x7426a8);
    write(source_building.data(), 0xb4, std::uint16_t{0x4321});
    write(source_building.data(), 0x6c, 345);
    const auto no_points = save_gather(source_building.data());
    std::array<int, 4> coords{12, 34, 56, 78};
    write(source_building.data(), 0x9c, 2);
    write(source_building.data(), 0xa0, 5);
    write(source_building.data(), 0xa4, std::int16_t{-1});
    write(source_building.data(), 0xa8, coords.data());
    source_building[0xac] = std::byte{0x42};
    const auto mining_only = save_gather(source_building.data());
    alignas(4) std::array<std::array<std::byte, 16>, 3> nodes{}, points{};
    for (int i = 0; i < 3; ++i) {
        write(points[i].data(), 0, image + 0x742168);
        write(points[i].data(), 4, 100 + i);
        write(points[i].data(), 8, 200 + i);
        points[i][12] = static_cast<std::byte>(i);
        write(nodes[i].data(), 0, nodes[(i + 2) % 3].data());
        write(nodes[i].data(), 4, nodes[(i + 1) % 3].data());
        write(nodes[i].data(), 8, points[i].data());
        nodes[i][12] = static_cast<std::byte>(10 + i);
    }
    write(source_building.data(), 0xc8, 3);
    write(source_building.data(), 0xcc, nodes[2].data());
    const auto populated_gather = save_gather(source_building.data());
    require(no_points.size() == 14 && mining_only.size() == 37 && populated_gather.size() == 79 &&
            populated_gather[37] == 10 && populated_gather[51] == 11 && populated_gather[65] == 12,
            "Native point writer must preserve point order and metrics");
    auto* const gather_pool = image + 0x88d900;
    std::array<std::byte, 12> prior_gather_pool{};
    std::memcpy(prior_gather_pool.data(), gather_pool, 12);
    const auto check_gather = [&](const std::vector<std::uint8_t>& bytes, int fail, bool accept) {
        SaveLayoutStream wire;
        wire.bytes.resize(26);
        write(wire.bytes.data(), 4, 1u);
        write(wire.bytes.data(), 8, 1u);
        wire.bytes[15] = 1;
        write(wire.bytes.data(), 20, 1u);
        write(loader.data(), 0x14, &wire);
        LoadTransition gather;
        const SaveLayoutProbe second{SaveLayoutStatus::ready, target, static_cast<unsigned>(target.total())};
        require(gather.begin(layout_owner, loader.data(), second, {}, &wire), "Accept the gather fixture");
        invoke_at(0x1a2c7d, walker);
        walker.edi = 9;
        walker.esi = reinterpret_cast<std::uintptr_t>(list);
        invoke_at(0x254284, walker);
        alignas(4) std::array<std::byte, 0xdc> building{};
        walker.ecx = reinterpret_cast<std::uintptr_t>(building.data());
        invoke_at(0x5d8ba, walker);
        wire.position = 26;
        wire.bytes.insert(wire.bytes.end(), bytes.begin(), bytes.end());
        if (accept) wire.bytes.push_back(0x81);
        const auto before = object_list_allocations;
        write(building.data(), 0xb8, image + 0x7426a8);
        write(building.data(), 0xa0, 5);
        write(building.data(), 0xa4, std::int16_t{-1});
        auto* const prior_coords = allocate_object_list(40);
        write(building.data(), 0xa8, prior_coords);
        const auto original = building;
        alignas(4) std::array<std::byte, 16> recycled{};
        auto* entry = recycled.data();
        write(gather_pool, 0, &entry);
        write(gather_pool, 4, 1);
        write(gather_pool, 8, 1);
        if (fail) object_list_fail_attempt = object_list_attempts + fail;
        invoke_building_reader(building.data(), loader.data(), gather_frame);
        object_list_fail_attempt = 0;
        const bool populated = accept && bytes.size() == populated_gather.size();
        require(*reinterpret_cast<int*>(gather_pool + 8) == int(!populated),
                "Only a complete point list may consume the recycled node");
        if (accept) {
            require(static_cast<std::size_t>(wire.position) + 1 == wire.bytes.size() &&
                    save_gather(building.data()) == bytes, "Reproduce the native building tail exactly");
            auto* const data = *reinterpret_cast<void**>(building.data() + 0xa8);
            if (data) release_object_list(data);
            if (populated) {
                auto* item = *reinterpret_cast<std::byte**>(building.data() + 0xcc);
                for (int i = 2; i >= 0; --i) {
                    require(item && item[12] == static_cast<std::byte>(10 + i) && (i == 0) == (item == entry),
                            "Restore three points with the newest at the head");
                    auto* const next = *reinterpret_cast<std::byte**>(item);
                    release_object_list(*reinterpret_cast<void**>(item + 8));
                    if (item != entry) release_object_list(item - 4);
                    item = next;
                }
            }
        } else {
            invoke_at(0x5d8c3, walker);
            require(walker.eip == base + 0x5d8c8 && building == original,
                    "Retain the original building and stop the object loop after a failed gather transfer");
            release_object_list(prior_coords);
        }
        require(object_list_allocations == before, "Release all temporary point and mining storage");
    };
    check_gather(no_points, 0, true);
    check_gather(mining_only, 0, true);
    check_gather(populated_gather, 0, true);
    for (int fail = 1; fail <= 6; ++fail) check_gather(populated_gather, fail, false);
    for (std::size_t cut = 0; cut < populated_gather.size(); ++cut)
        check_gather({populated_gather.begin(), populated_gather.begin() + cut}, 0, false);
    for (int offset : {6, 29, 33}) {
        auto malformed = populated_gather;
        write(malformed.data(), offset, offset == 29 ? -1 : 1);
        check_gather(malformed, 0, false);
    }
    std::memcpy(gather_pool, prior_gather_pool.data(), 12);
    relocate_fixture_operand(image, 0x21a978, 0xc0aeb8);
    relocate_fixture_operand(image, 0x21a97f, 0xc0aeb0);
    relocate_fixture_operand(image, 0x262250, 0xc0aec0);
    const rf::HookRequest registration_end{"finish registration fixture", 0x262266,
        {0x8b,0x06,0xc7,0x45,8,0,0,0,0}, rf::HookKind::mid_hook,
        reinterpret_cast<void*>(finish_registration_fixture), nullptr, "registration_fixture", "fixture"};
    manager.install_additional("registration fixture", std::span{&registration_end, 1});
    for (const int requested_slot : {-2, -1, 15000, 14999, 0}) {
        const int slot = requested_slot == -2 ? 0 : requested_slot;
        const unsigned owner = requested_slot == -2 ? 10 : 8;
        SaveLayoutStream wire;
        wire.bytes.resize(26);
        write(wire.bytes.data(), 4, 1u);
        write(wire.bytes.data(), 8, 1u);
        wire.bytes[15] = 1;
        write(wire.bytes.data(), 20, 1u);
        write(loader.data(), 0x14, &wire);
        LoadTransition registration;
        const SaveLayoutProbe second{SaveLayoutStatus::ready, target, static_cast<unsigned>(target.total())};
        require(registration.begin(layout_owner, loader.data(), second, {}, &wire), "Accept early unit registration");
        invoke_at(0x1a2c7d, walker);
        walker.edi = 9;
        walker.esi = reinterpret_cast<std::uintptr_t>(list);
        invoke_at(0x254284, walker);
        alignas(4) std::array<std::byte, 0x158> unit{};
        unit[9] = static_cast<std::byte>(owner);
        write(unit.data(), 10, static_cast<std::int16_t>(slot));
        walker.ecx = reinterpret_cast<std::uintptr_t>(unit.data());
        invoke_at(0x5d8ba, walker);
        auto* const view = unit_lists + 8 * 0x1c;
        std::array<std::byte, 0x1c> saved_view{};
        std::memcpy(saved_view.data(), view, saved_view.size());
        auto** const registration_prior = static_cast<void**>(allocate_object_list(8));
        registration_prior[0] = game;
        write(view, 4, 1);
        write(view, 8, 2);
        write(view, 16, registration_prior);
        const auto attempts = object_list_attempts;
        safetyhook::Context early{};
        early.edi = reinterpret_cast<std::uintptr_t>(unit.data());
        early.ebx = reinterpret_cast<std::uintptr_t>(loader.data());
        invoke_at(0x26222d, early);
        auto** const table = read_table(view, 16);
        require(object_list_attempts == attempts && table[0] == game,
                "Early publication preserves pointers without another allocation");
        if (owner >= 10 || slot < 0 || slot >= target.units) {
            require(early.eip == base + 0x2622a1 && table == registration_prior, "Reject a signed slot outside the saved layout");
            safetyhook::Context outer{};
            outer.edi = early.edi;
            outer.esi = early.ebx;
            invoke_at(0x247856, outer);
            require(outer.eip == base + 0x24791e, "Unwind Object before its next serialized field");
            invoke_at(0x5d8c3, walker);
            require(walker.eip == base + 0x5d8c8, "Propagate registration failure to the object list");
        } else {
            require(early.eip == base + 0x26222d && (slot == 0 ? table == registration_prior : table != registration_prior),
                    "Keep sufficient storage and publish reserved storage when required");
            std::array<std::uintptr_t, 43> unit_vtable{};
            unit_vtable[0xa8 / 4] = reinterpret_cast<std::uintptr_t>(registration_unit_cast);
            write(unit.data(), 0, unit_vtable.data());
            registration_image = base;
            invoke_unit_registration(unit.data(), loader.data(), base + 0x26222d);
            require(object_list_attempts == attempts && *reinterpret_cast<int*>(view + 4) == slot + 1 &&
                    table[slot] == unit.data() + 0x48,
                    "Native registration must store the adjusted unit pointer without allocation");
        }
        release_object_list(table);
        std::memcpy(view, saved_view.data(), saved_view.size());
    }
    {
        const auto before = object_list_allocations;
        SaveLayoutStream wire;
        wire.bytes.resize(26);
        write(wire.bytes.data(), 4, 1u);
        write(wire.bytes.data(), 8, 1u);
        wire.bytes[15] = 1;
        write(wire.bytes.data(), 20, 1u);
        write(loader.data(), 0x14, &wire);
        write(loader.data(), 0, base + 0x730c88);
        LoadTransition combined;
        const SaveLayoutProbe second{SaveLayoutStatus::ready, target, static_cast<unsigned>(target.total())};
        require(combined.begin(layout_owner, loader.data(), second, {}, &wire) &&
                combined.start_reconstruction(), "Begin the combined early and final publication case");
        invoke_at(0x1a2c7d, walker);
        walker.edi = 9;
        walker.esi = reinterpret_cast<std::uintptr_t>(list);
        invoke_at(0x254284, walker);
        alignas(4) std::array<std::byte, 0x158> unit{};
        unit[9] = std::byte{};
        write(unit.data(), 10, std::int16_t{14999});
        std::array<std::uintptr_t, 43> unit_vtable{};
        unit_vtable[0xa8 / 4] = reinterpret_cast<std::uintptr_t>(registration_unit_cast);
        write(unit.data(), 0, unit_vtable.data());
        walker.ecx = reinterpret_cast<std::uintptr_t>(unit.data());
        invoke_at(0x5d8ba, walker);
        auto** const prior_table = read_table(unit_lists, 16);
        const auto prior_length = *reinterpret_cast<int*>(unit_lists + 4);
        const auto prior_capacity = *reinterpret_cast<int*>(unit_lists + 8);
        const auto prior_first = prior_table[0];
        write(unit_lists, 4, 1);
        write(unit_lists, 8, 2);
        registration_image = base;
        const auto attempts = object_list_attempts;
        object_list_fail_attempt = attempts + 1;
        invoke_unit_registration(unit.data(), loader.data(), base + 0x26222d);
        auto** const early_table = read_table(unit_lists, 16);
        require(early_table != prior_table && early_table[0] == prior_first &&
                early_table[14999] == unit.data() + 0x48, "Register into the early replacement table");
        invoke_at(0x25428d, walker);
        invoke_at(0x1a2c83, walker);
        require(combined.completed() && combined.commit_reconstruction() && object_list_attempts == attempts &&
                read_table(unit_lists, 16) == early_table && early_table[0] == prior_first &&
                early_table[14999] == unit.data() + 0x48 &&
                *reinterpret_cast<int*>(unit_lists + 4) == 15000 &&
                *reinterpret_cast<int*>(unit_lists + 8) == target.units,
                "Final publication retains the early table and native registration without allocating");
        object_list_fail_attempt = 0;
        // The fixture unit is local. Leave the persistent native view with its previous live entries.
        early_table[14999] = nullptr;
        write(unit_lists, 4, prior_length);
        write(unit_lists, 8, prior_capacity);
        require(object_list_allocations == before,
                "Final publication releases every unused reservation and retires the prior unit table once");
    }
    require(manager.remove("registration fixture"), "Restore the native registration continuation");
    require(manager.remove("object allocation stream"), "Restore native stream probes");
    require(manager.remove("saved layout hooks"), "Restore the loader hooks and return guards");
    for (unsigned owner = 0; owner < 10; ++owner) release_object_list(read_table(unit_lists, owner * 0x1c + 0x10));
    std::memcpy(unit_lists, saved_unit_lists.data(), saved_unit_lists.size());
}

void verify_gather_worker_chain() {
    alignas(4) std::array<std::byte, 0xe4> first{}, second{};
    first[9] = second[9] = std::byte{3};
    write(first.data(), 0xa, std::int16_t{0});
    write(second.data(), 0xa, std::int16_t{1});
    write(first.data(), 0x92, std::int16_t{1});
    write(second.data(), 0x92, std::int16_t{-1});
    const std::array<const void*, 2> units{first.data(), second.data()};
    unsigned calls{};
    const auto lookup = [&](int slot) { ++calls; return units[slot]; };
    auto found = rf::ee2024::collect_gather_workers(3, 0, 2, lookup);
    require(found && std::ranges::equal(*found, units), "Preserve the complete native gathering chain order");
    calls = 0;
    write(second.data(), 0x92, std::int16_t{0});
    require(!rf::ee2024::collect_gather_workers(3, 0, 2, lookup) && calls == 2,
            "Reject a gathering cycle before revisiting either unit");
    write(second.data(), 0x92, std::int16_t{2});
    require(!rf::ee2024::collect_gather_workers(3, 0, 2, lookup),
            "Reject a next index beyond the verified owner table");
    write(second.data(), 0x92, std::int16_t{-1});
    second[9] = std::byte{4};
    require(!rf::ee2024::collect_gather_workers(3, 0, 2, lookup), "Reject a foreign owner on the gathering chain");
    second[9] = std::byte{3};
    write(second.data(), 0xa, std::int16_t{0});
    require(!rf::ee2024::collect_gather_workers(3, 0, 2, lookup), "Reject an inconsistent unit slot");
    write(second.data(), 0xa, std::int16_t{1});
    require(!rf::ee2024::collect_gather_workers(3, 0, 2, [&](int slot) {
        return slot ? nullptr : units[0];
    }), "Reject a missing record from the verified lookup");
    calls = 0;
    found = rf::ee2024::collect_gather_workers(3, -1, 2, lookup);
    require(found && found->empty() && !calls, "An empty chain must not query a unit");
    require(!rf::ee2024::collect_gather_workers(8, 0, 2, lookup) &&
            !rf::ee2024::collect_gather_workers(0, 0, 32769, lookup),
            "Reject unsupported owners or an impossible per-owner unit capacity");
}

void verify_order_cursor_preservation() {
    alignas(4) std::array<std::byte, 0xe4> first{}, second{};
    std::fill(first.begin(), first.end(), std::byte{0x35});
    std::fill(second.begin(), second.end(), std::byte{0x71});
    const auto prior_first = first, prior_second = second;
    const std::array<const void*, 2> units{first.data(), second.data()};
    const auto changed = [&] {
        std::fill(first.begin() + 0xcc, first.begin() + 0xd8, std::byte{0});
        std::fill(second.begin() + 0xcc, second.begin() + 0xd8, std::byte{0xff});
    };
    const auto result = rf::ee2024::query_preserving_order_cursors(units, [&] { changed(); return 2; });
    require(result == 2 && first == prior_first && second == prior_second,
            "A successful query restores all three cursor fields on every supplied unit");
    const auto negative = rf::ee2024::query_preserving_order_cursors(units, [&] { changed(); return -1; });
    require(!negative && first == prior_first && second == prior_second,
            "An unavailable native result must still restore every cursor");
    const auto thrown = rf::ee2024::query_preserving_order_cursors(units, [&]() -> int {
        changed(); throw std::runtime_error("query refused");
    });
    require(!thrown && first == prior_first && second == prior_second,
            "A thrown query must restore the cursor before reporting unavailable");
    bool invoked{};
    const std::array<const void*, 2> missing{first.data(), nullptr};
    require(!rf::ee2024::query_preserving_order_cursors(missing, [&] { invoked = true; return 0; }) && !invoked,
            "A missing record must be rejected before the native query");
}

void verify_object_list_storage(rf::HookManager& manager, std::uint8_t* image) {
    using namespace rf::object_capacity;
    constexpr Layout saved{15000, 3000}, expanded{15000, 5000};
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    relocate_fixture_operand(image, 0x230955, 0xecd9d0);
    for (const auto operand : {0x726e7, 0x7275b}) relocate_fixture_operand(image, operand, 0xc8d9c8);
    for (const auto operand : {0x726ed, 0x72761}) relocate_fixture_operand(image, operand, 0xc8d9c4);
    for (const auto operand : {0x20cf51, 0x1d7eb1, 0x242521, 0x22f2a9, 0x247857})
        relocate_fixture_operand(image, operand, 0xc06378);
    std::array<std::byte, 0x200> objects{};
    std::array<std::byte, 0x830> game{};
    constexpr std::array globals{0x80618c,0x806190,0x806198,0x8061ec};
    std::array<std::uintptr_t, globals.size()> saved_globals{};
    for (std::size_t i = 0; i < globals.size(); ++i)
        std::memcpy(&saved_globals[i], image + globals[i], sizeof(std::uintptr_t));
    auto* starts = reinterpret_cast<int*>(image + 0x8ab2fc);
    auto* ends = reinterpret_cast<int*>(image + 0x8ab2f0);
    std::array<int, 3> saved_starts{}, saved_ends{};
    std::copy_n(starts, 3, saved_starts.begin());
    std::copy_n(ends, 3, saved_ends.begin());
    write(image, 0x80618c, objects.data());
    write(image, 0x806190, ends);
    write(image, 0x806198, starts);
    write(image, 0x8061ec, game.data());
    std::array<std::uint8_t, 8> saved_flags{};
    for (unsigned owner = 0; owner < saved_flags.size(); ++owner) {
        auto& flags = image[0xa3a390 + 0x6eec * owner];
        saved_flags[owner] = flags;
        flags = owner == 0 ? 1 : 0;
    }

    const auto import = [&](unsigned rva, std::uintptr_t replacement) {
        const auto* raw = reinterpret_cast<const std::uint8_t*>(&replacement);
        return rf::HookRequest{"object list allocator", rva, {image + rva, image + rva + sizeof(replacement)},
            rf::HookKind::bytes, nullptr, nullptr, "object_list_fixture", "fixture", {raw, raw + sizeof(replacement)}};
    };
    const std::array heap{
        import(0x6c5424, reinterpret_cast<std::uintptr_t>(std::memset)),
        import(0x6c54f0, reinterpret_cast<std::uintptr_t>(allocate_object_list)),
        import(0x6c5500, reinterpret_cast<std::uintptr_t>(release_object_list))
    };
    manager.install_additional("object list heap", heap);
    constexpr char operand_group[] = "object list layout";
    manager.install_additional(operand_group, operand_plan({}, saved));
    const auto building_end_operand = [&] {
        int value{};
        std::memcpy(&value, image + 0x25d1a4, sizeof value);
        return value;
    };
    const auto table = [&](unsigned owner) {
        void** data{};
        std::memcpy(&data, objects.data() + 0x14 + 0x1c * owner, sizeof data);
        return data;
    };
    const auto length = [&](unsigned owner) {
        int count{};
        std::memcpy(&count, objects.data() + 8 + 0x1c * owner, sizeof count);
        return count;
    };
    for (unsigned owner = 0; owner < 10; ++owner) {
        write(objects.data(), 4 + 0x1c * owner, base + 0x7437e4);
    }

    auto* original = static_cast<void**>(allocate_object_list(3000 * sizeof(void*)));
    require(original != nullptr, "Prepare a closed stock list for the game heap fixture");
    write(objects.data(), 8, 3000);
    write(objects.data(), 0xc, 3000);
    write(objects.data(), 0x14, original);
    ListStorage transaction;
    object_list_fail_attempt = object_list_attempts + 2;
    require(!transaction.prepare_fresh(base, saved) && table(0) == original && !table(8) && !table(9) &&
        object_list_allocations == 1, "An allocation failure in a neutral list leaves the old layout intact");
    object_list_fail_attempt = 0;
    require(transaction.prepare_fresh(base, saved) && table(0) == original && !table(8) && !table(9),
        "The fresh-stage allocations must remain private until commit");
    write(objects.data(), 0x1f4, 1);
    require(!transaction.commit() && table(0) == original && object_list_allocations == 1,
        "An object-manager change invalidates the prepared storage without publishing it");
    write(objects.data(), 0x1f4, 0);
    require(transaction.prepare_fresh(base, saved) && transaction.commit() && table(0) != original && table(8) &&
        table(9) && !table(1) && length(0) == 3000 && length(8) == 0 && object_list_allocations == 3,
        "Reserve just the active player and neutral lists, leaving logical lengths to native initialization");

    // Recreate the state after the save walker. The native IDs of the two objects stay fixed.
    write(objects.data(), 0x1f4, 1);
    write(game.data(), 0x6c0, saved.total());
    starts[0] = 0;
    starts[1] = ends[0] = saved.units;
    starts[2] = ends[1] = ends[2] = saved.total();
    write(objects.data(), 8, saved.total());
    write(objects.data(), 0x15c, 1);
    write(objects.data(), 0x184, saved.units + 1);
    write(objects.data(), 0x1ac, saved.total());
    table(0)[0] = objects.data();
    table(0)[saved.units] = game.data();
    release_object_list(table(8));
    auto* reusable = static_cast<void**>(allocate_object_list(expanded.total() * sizeof(void*)));
    require(reusable != nullptr, "Prepare a retained neutral table with sufficient reserved capacity");
    write(objects.data(), 8 + 0x1c * 8, 2);
    write(objects.data(), 0xc + 0x1c * 8, expanded.total());
    write(objects.data(), 0x14 + 0x1c * 8, reusable);
    reusable[2] = game.data();
    auto* before_load = table(0);
    require(!transaction.prepare_loaded(base, saved, {16000, 5000}), "Never renumber buildings on a saved layout");
    object_list_fail_attempt = object_list_attempts + 2;
    require(!transaction.prepare_loaded(base, saved, expanded) && table(0) == before_load && table(8) == reusable &&
        ends[1] == saved.total() && building_end_operand() == saved.total() &&
        length(8) == 2 && reusable[2] == game.data() && object_list_allocations == 3,
        "A failed late allocation leaves the old IDs, neutral storage and range metadata intact");
    object_list_fail_attempt = 0;

    require(transaction.prepare_loaded(base, saved, expanded), "Stage all loaded lists before the layout write");
    require(manager.rewrite_byte_group(operand_group, "object_capacity_operands", operand_plan(saved, expanded)) &&
        transaction.commit(), "Publish the widened instructions and staged storage in the same quiescent fixture");
    require(table(0) != before_load && table(0)[0] == objects.data() && table(0)[saved.units] == game.data() &&
        !table(0)[expanded.total() - 1] && !table(1) && table(8) == reusable && !reusable[2] &&
        length(0) == expanded.total() && length(8) == expanded.total() && length(9) == expanded.total(),
        "Preserve saved slots, clear the new tail and leave missing player tables absent");
    int total{}, neutral_building_mark{}, neutral_wall_mark{};
    std::memcpy(&total, game.data() + 0x6c0, sizeof total);
    std::memcpy(&neutral_building_mark, objects.data() + 0x184 + 9 * sizeof(int), sizeof neutral_building_mark);
    std::memcpy(&neutral_wall_mark, objects.data() + 0x1ac + 9 * sizeof(int), sizeof neutral_wall_mark);
    require(starts[1] == saved.units && ends[0] == saved.units && starts[2] == total &&
        ends[1] == total && ends[2] == total && total == expanded.total() && building_end_operand() == total &&
        neutral_building_mark == saved.units && neutral_wall_mark == total && object_list_allocations == 3,
        "Publish one coherent boundary and release only the replaced game-heap buffers");
    verify_reserved_load_storage(manager, image, objects.data(), game.data(), operand_group, expanded);
    for (unsigned owner = 0; owner < 10; ++owner) release_object_list(table(owner));
    require(!object_list_allocations && manager.remove(operand_group),
        "Release the mock save storage and restore the instruction group");
    objects.fill(std::byte{0});
    for (unsigned owner = 0; owner < 10; ++owner) write(objects.data(), 4 + 0x1c * owner, base + 0x7437e4);
    verify_capacity_service_plan_sharing(manager, image);
    verify_fresh_capacity_init(manager, image, objects.data(), game.data());
    for (unsigned owner = 0; owner < 10; ++owner) release_object_list(table(owner));
    require(!object_list_allocations && manager.remove("object list heap"),
        "Release the mock fresh storage and restore the allocator IAT");
    for (std::size_t i = 0; i < globals.size(); ++i) write(image, globals[i], saved_globals[i]);
    std::copy(saved_starts.begin(), saved_starts.end(), starts);
    std::copy(saved_ends.begin(), saved_ends.end(), ends);
    for (unsigned owner = 0; owner < saved_flags.size(); ++owner)
        image[0xa3a390 + 0x6eec * owner] = saved_flags[owner];
}

SaveLayoutStream make_save_layout_prefix(int version, rf::object_capacity::Layout layout, int serialized_total) {
    SaveLayoutStream stream;
    auto& bytes = stream.bytes;
    const auto append = [&](int value) {
        for (unsigned shift = 0; shift < 32; shift += 8)
            bytes.push_back(static_cast<std::uint8_t>(static_cast<unsigned>(value) >> shift));
    };
    const auto text = [&](std::u16string_view value) {
        append(static_cast<int>(value.size()));
        for (const auto c : value) {
            bytes.push_back(static_cast<std::uint8_t>(c));
            bytes.push_back(static_cast<std::uint8_t>(c >> 8));
        }
    };
    const auto game_info = [&](std::u16string_view title, unsigned active_player) {
        bytes.push_back(0x42);
        text(title);
        bytes.resize(bytes.size() + 54);
        for (unsigned player = 0; player != 8; ++player) {
            const auto active = player == active_player || player == 7;
            bytes.insert(bytes.end(), {0x69, static_cast<std::uint8_t>(active), 0x80});
            if (active) {
                bytes.resize(bytes.size() + 57);
                text(u"Player");
            }
        }
        if (version == 16) bytes.resize(bytes.size() + 8, 0xaf);
        text(u"scenario");
        text(u"directory");
        text(u"mod path");
        if (version == 16) bytes.resize(bytes.size() + 8, 0xea);
        text(u"package");
    };
    append(version);
    game_info(u"(Version)", 0);
    const auto console = bytes.size();
    for (const auto decoy : {0, 2000, 3000, 2000, 3000, 3000}) append(decoy);
    bytes.resize(console + 158);
    for (const auto boundary : {0, layout.units, layout.total(), layout.units, layout.total(), layout.total()})
        append(boundary);
    bytes.push_back(0x9d);
    game_info(u"Second GameInfo", 5);
    bytes.resize(bytes.size() + 0x170);
    append(serialized_total);
    bytes.resize(bytes.size() + 0x20); // Remainder of Game.frame..balance after num_objects.
    append(256); // BitMask<256>::bits and size are serialized before the 32-byte payload.
    append(32);
    bytes.resize(bytes.size() + 32);
    return stream;
}

std::uintptr_t saved_world_fixture_image;
void (*saved_world_fixture_check)(safetyhook::Context&);
void (*saved_world_fixture_finish)(safetyhook::Context&);
void (*saved_world_fixture_exit)(safetyhook::Context&);
void (*saved_world_fixture_cells)(safetyhook::Context&);
bool saved_world_fixture_entered_native_world;
bool saved_world_fixture_rejected_cleanly;
bool saved_world_fixture_changed_axes;
int saved_world_fixture_allocation_result;
unsigned saved_world_fixture_init_calls;
unsigned saved_world_fixture_finished_reads;
unsigned saved_world_fixture_closes;

void __fastcall fixture_saved_world_marker(void* loader, void*, const void*) {
    auto* stream = *reinterpret_cast<SaveLayoutStream**>(static_cast<std::byte*>(loader) + 0x14);
    ++stream->position;
}

void __fastcall fixture_saved_world_axes(void* loader, void*, void* first, void* last) {
    auto* stream = *reinterpret_cast<SaveLayoutStream**>(static_cast<std::byte*>(loader) + 0x14);
    const auto length = static_cast<std::byte*>(last) - static_cast<std::byte*>(first);
    require(length == 8, "The native World walker must read both axes before the guarded allocation");
    std::memcpy(first, stream->bytes.data() + stream->position, length);
    stream->position += length;
    if (saved_world_fixture_changed_axes) write(first, 0, unsigned{65536 + 70});
}

int __fastcall fixture_saved_world_init(void* world, void*, unsigned width, unsigned height) {
    ++saved_world_fixture_init_calls;
    require(width == *static_cast<unsigned*>(world) && height == static_cast<unsigned*>(world)[1],
            "The native call must pass both admitted axes");
    if (saved_world_fixture_allocation_result == 1) {
        safetyhook::Context allocation{};
        allocation.esi = reinterpret_cast<std::uintptr_t>(world);
        saved_world_fixture_cells(allocation);
        require(allocation.eip == saved_world_fixture_image + 0x2b7a96,
                "The saved World allocator must arm the reservation checks");
    }
    return saved_world_fixture_allocation_result;
}

void __fastcall fixture_saved_world_close(void*, void*) { ++saved_world_fixture_closes; }

void fixture_saved_world_continuation(safetyhook::Context& context) {
    ++saved_world_fixture_finished_reads;
    context.eip = saved_world_fixture_image + 0x2b6064;
}

int __fastcall fixture_saved_world_load(void* loader, void*, SaveLayoutStream* stream) {
    auto* const game = *reinterpret_cast<std::byte**>(saved_world_fixture_image + 0x8061ec);
    write(loader, 4, 1);
    write(loader, 0x14, stream);
    write(game, 0x558, 0);
    write(game, 0x55c, 1);
    safetyhook::Context walker{};
    walker.ebx = reinterpret_cast<std::uintptr_t>(loader);
    walker.eip = saved_world_fixture_image + 0x1a2dae;
    saved_world_fixture_check(walker);
    if (walker.eip == saved_world_fixture_image + 0x1a2dae) {
        saved_world_fixture_entered_native_world = stream->position == 4;
        const std::array vtable{reinterpret_cast<std::uintptr_t>(fixture_saved_world_axes),
                                reinterpret_cast<std::uintptr_t>(fixture_saved_world_marker)};
        auto& current_vtable = *static_cast<std::uintptr_t*>(loader);
        const auto native_vtable = std::exchange(current_vtable, reinterpret_cast<std::uintptr_t>(vtable.data()));
        using Walk = void(__stdcall*)(void*, int);
        reinterpret_cast<Walk>(saved_world_fixture_image + 0x2b5cf0)(loader, -1);
        current_vtable = native_vtable;
        walker.eip = saved_world_fixture_image + 0x1a2dbb;
        saved_world_fixture_finish(walker);
        if (walker.eip == saved_world_fixture_image + 0x1a2dbb) return 0;
    }
    std::array<std::uintptr_t, 5> saved_registers{0x345, 0x234, 0x123, 0, 0};
    safetyhook::Context returning{};
    returning.ebp = reinterpret_cast<std::uintptr_t>(&saved_registers.back());
    returning.esi = reinterpret_cast<std::uintptr_t>(loader);
    saved_world_fixture_exit(returning);
    int loading{}, playing{};
    std::memcpy(&loading, game + 0x55c, sizeof loading);
    std::memcpy(&playing, game + 0x558, sizeof playing);
    saved_world_fixture_rejected_cleanly = walker.eip == saved_world_fixture_image + 0x1a356a &&
        returning.eip == saved_world_fixture_image + 0x1a6f96 && returning.eax == 6 &&
        returning.ebx == 0x123 && returning.esi == 0x234 && returning.edi == 0x345 && !playing && !loading;
    return static_cast<int>(returning.eax);
}

unsigned hidden_button_notifications{};
void __fastcall hidden_button_notice(void*, void*, std::uintptr_t) { ++hidden_button_notifications; }
void verify_hidden_button_timer(std::uint8_t* image) {
    // Pre-load Console hide clears visibility. Timer delivery instead checks
    // enabled flags, so an invisible parent alone does not close this edge.
    using Tick = void (__thiscall *)(void*, int);
    const auto tick = reinterpret_cast<Tick>(image + 0x125e20);
    const auto old_capture = *reinterpret_cast<void* const*>(image + 0xa334f4);
    const auto old_nonclient_capture = *reinterpret_cast<void* const*>(image + 0xa334f0);
    for (const auto offset : {0x125ced, 0x125cf6}) relocate_fixture_operand(image, offset, 0xe334f4);
    relocate_fixture_operand(image, 0x125cfc, 0xe334f0);
    std::array<void*, 0x2a8 / sizeof(void*)> parent_methods{};
    for (const auto slot : {0x29c, 0x2a0, 0x2a4})
        parent_methods[slot / sizeof(void*)] = reinterpret_cast<void*>(hidden_button_notice);
    std::array<void*, 0xe0 / sizeof(void*)> button_methods{};
    button_methods[0xdc / sizeof(void*)] = image + 0x125cc0;
    std::array<std::byte, 0x78> parent{}, other_capture{};
    std::array<std::byte, 0x328> button{};
    write(parent.data(), 0, parent_methods.data());
    write(button.data(), 0, button_methods.data());
    write(button.data(), 0x74, parent.data());
    write(button.data(), 0x278, -1);
    write(image, 0xa334f4, other_capture.data());
    hidden_button_notifications = 0;
    const auto run = [&](int parent_flags, int button_flags, unsigned expected) {
        write(parent.data(), 8, parent_flags);
        write(button.data(), 8, button_flags);
        write(button.data(), 0x318, 0);
        tick(button.data(), 2);
        require(hidden_button_notifications == expected,
            "Native repeat dispatch distinguishes disabled parents from hidden parents");
    };
    run(0, 1, 3);
    run(8, 1, 3);
    run(16, 1, 3);
    run(1, 1, 6);
    run(0, 0, 9);
    require(*reinterpret_cast<void* const*>(image + 0xa334f4) == other_capture.data(),
        "A different existing mouse capture does not stop the native timer path");
    write(image, 0xa334f4, old_capture);
    write(image, 0xa334f0, old_nonclient_capture);
}

std::uint8_t* timer_fixture_image{};
std::byte* timer_fixture_record{};
unsigned timer_fixture_calls{}, timer_fixture_flushes{}, timer_fixture_running_mask{};
bool timer_fixture_callback_valid{};
void __cdecl timer_fixture_callback(int id) {
    ++timer_fixture_calls;
    if (std::to_integer<unsigned>(timer_fixture_record[0x2c]))
        timer_fixture_running_mask |= 1u << (timer_fixture_calls - 1);
    timer_fixture_callback_valid = timer_fixture_callback_valid && id == 42 &&
        *reinterpret_cast<const int*>(timer_fixture_image + 0xa335bc) == 0x3f &&
        *reinterpret_cast<void* const*>(timer_fixture_record + 0xc) == reinterpret_cast<void*>(timer_fixture_callback);
}
void __fastcall timer_fixture_flush(void*, void*) {
    ++timer_fixture_flushes;
    using Deliver = void (__thiscall *)(void*, std::uintptr_t);
    reinterpret_cast<Deliver>(timer_fixture_image + 0x149bf0)(nullptr,
        reinterpret_cast<std::uintptr_t>(timer_fixture_record));
}
void verify_timer_stop_quiescence(std::uint8_t* image) {
    using Stop = void (__thiscall *)(void*);
    const auto stop = reinterpret_cast<Stop>(image + 0x1382e0);
    const auto close = reinterpret_cast<Stop>(image + 0x138360);
    for (const auto offset : {0x138305, 0x138334}) relocate_fixture_operand(image, offset, 0xe335a0);
    for (const auto offset : {0x13832d, 0x138346}) relocate_fixture_operand(image, offset, 0xe335bc);
    relocate_fixture_operand(image, 0x149c1c, 0xe335ac);
    const auto old_graphics = *reinterpret_cast<void* const*>(image + 0xa335a0);
    const auto old_modal = *reinterpret_cast<void* const*>(image + 0xa335ac);
    const auto old_tasks = *reinterpret_cast<const int*>(image + 0xa335bc);
    std::array<void*, 0x204 / sizeof(void*)> methods{};
    methods[0x200 / sizeof(void*)] = reinterpret_cast<void*>(timer_fixture_flush);
    const void* graphics = methods.data();
    std::array<std::byte, 0x30> timer{}, other{};
    timer_fixture_image = image; timer_fixture_record = timer.data();
    timer_fixture_calls = timer_fixture_flushes = timer_fixture_running_mask = 0;
    timer_fixture_callback_valid = true;
    write(image, 0xa335a0, &graphics);
    write(image, 0xa335ac, static_cast<void*>(nullptr));
    write(image, 0xa335bc, 0);
    write(timer.data(), 0xc, reinterpret_cast<void*>(timer_fixture_callback));
    write(timer.data(), 0x18, 42);
    write(timer.data(), 0x20, 1);
    write(timer.data(), 0x2c, true);
    stop(timer.data());
    require(timer_fixture_flushes == 1 && timer_fixture_calls == 1 && timer_fixture_running_mask == 1 && timer_fixture_callback_valid &&
            !std::to_integer<unsigned>(timer[0x2c]) && !*reinterpret_cast<const int*>(image + 0xa335bc),
        "Stopping a periodic timer dispatches a queued callback before returning and clears task flags afterward");
    stop(timer.data());
    require(timer_fixture_flushes == 2 && timer_fixture_calls == 2 && timer_fixture_running_mask == 1 && timer_fixture_callback_valid,
        "An already stopped periodic timer still flushes and the native timer handler does not test running");
    write(timer.data(), 0x2c, true);
    close(timer.data());
    require(timer_fixture_flushes == 3 && timer_fixture_calls == 3 && timer_fixture_running_mask == 5 && timer_fixture_callback_valid &&
            !*reinterpret_cast<void* const*>(timer.data() + 0xc) &&
            !*reinterpret_cast<const int*>(timer.data() + 4) &&
            *reinterpret_cast<const int*>(timer.data() + 0x24) == 5,
        "Closing a timer clears its callback only after the synchronous native flush");
    write(timer.data(), 0xc, reinterpret_cast<void*>(timer_fixture_callback));
    write(timer.data(), 4, 1);
    write(timer.data(), 0x2c, true);
    stop(timer.data());
    require(timer_fixture_flushes == 3 && timer_fixture_calls == 3 && !std::to_integer<unsigned>(timer[0x2c]),
        "The one-shot flag excludes the periodic flush branch");
    write(timer.data(), 4, 0);
    write(timer.data(), 0x2c, true);
    write(image, 0xa335ac, other.data());
    stop(timer.data());
    require(timer_fixture_flushes == 4 && timer_fixture_calls == 3,
        "An explicit different modal timer filters delivery but does not suppress the flush");
    write(image, 0xa335a0, old_graphics);
    write(image, 0xa335ac, old_modal);
    write(image, 0xa335bc, old_tasks);
    timer_fixture_image = nullptr; timer_fixture_record = nullptr;
}

std::byte* saved_group_target{};
const std::byte* saved_group_source{};
std::array<std::pair<std::size_t, std::size_t>, 7> saved_group_ranges{};
unsigned saved_group_calls{};
bool saved_group_read_valid{};
void __fastcall read_saved_group_fields(void*, void*, void* first, void* last) {
    const auto start = reinterpret_cast<std::uintptr_t>(first);
    const auto finish = reinterpret_cast<std::uintptr_t>(last);
    const auto base = reinterpret_cast<std::uintptr_t>(saved_group_target);
    if (start < base || finish < start || finish - base > 0x9d4 || saved_group_calls >= saved_group_ranges.size()) {
        saved_group_read_valid = false;
        return;
    }
    const auto offset = start - base, size = finish - start;
    saved_group_ranges[saved_group_calls++] = {offset, size};
    std::memcpy(first, saved_group_source + offset, size);
}

void verify_group_load_before_objects(std::uint8_t* image) {
    using Walk = void (__thiscall *)(void*, void*);
    const auto walk = reinterpret_cast<Walk>(image + 0x308400);
    const std::array methods{reinterpret_cast<void*>(read_saved_group_fields)};
    struct Reader { const void* methods; int input; } reader{methods.data(), 1};
    for (const int members : {0, 1, 128}) {
        std::array<std::byte, 0x9d4> source{}, target{}, expected{};
        source.fill(std::byte{0x5a});
        target.fill(std::byte{0xcc});
        expected = target;
        write(source.data(), 0xc, members);
        write(source.data(), 0x4a, std::uint8_t{0});
        for (int member = 0; member < members; ++member)
            write(source.data(), 0x8cc + member * 2,
                static_cast<std::int16_t>(member == 0 ? 14999 : 32767 - member));
        saved_group_source = source.data(); saved_group_target = target.data();
        saved_group_calls = 0; saved_group_read_valid = true;
        walk(target.data(), &reader);
        const std::array<std::pair<std::size_t, std::size_t>, 7> expected_ranges{{
            {4, 0x48}, {0x8cc, members * 2u}, {0x4c, members * 4u}, {0x24c, members * 4u},
            {0x44c, members * 4u}, {0x64c, members * 4u}, {0x84c, static_cast<std::size_t>(members)}}};
        const unsigned calls = members ? 7 : 1;
        require(saved_group_read_valid && saved_group_calls == calls &&
                std::equal(expected_ranges.begin(), expected_ranges.begin() + calls, saved_group_ranges.begin()),
            "Native group load transfers only its fixed header and six bounded member arrays");
        for (unsigned index = 0; index < calls; ++index) {
            const auto [offset, size] = expected_ranges[index];
            std::memcpy(expected.data() + offset, source.data() + offset, size);
        }
        require(target == expected, "Preserve stored high unit IDs without resolving the old object/unit tables");
    }
    saved_group_source = nullptr; saved_group_target = nullptr;
}

void verify_saved_world_load(rf::HookManager& manager, std::uint8_t* image) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto plans = rf::SimulationStateDispatch::world_load_plans(base);
    const auto callback = [&](unsigned rva) {
        const auto plan = std::ranges::find(plans, rva, &rf::HookRequest::rva);
        require(plan != plans.end() && plan->destination, "Find the saved World fixture callback");
        return reinterpret_cast<void(*)(safetyhook::Context&)>(plan->destination);
    };
    relocate_fixture_operand(image, 0x2b5cf6, 0xa8d003);
    relocate_fixture_operand(image, 0x2b5d0c, 0xc06378);
    relocate_fixture_operand(image, 0x2b5d1d, 0xc06188);
    saved_world_fixture_image = base;
    saved_world_fixture_check = callback(0x1a2dae);
    saved_world_fixture_finish = callback(0x1a2dbb);
    saved_world_fixture_exit = callback(0x1a6e9b);
    const auto allocations = rf::map_size_profiles::WorldAllocationScope::plans();
    saved_world_fixture_cells = reinterpret_cast<void(*)(safetyhook::Context&)>(allocations.front().destination);
    manager.install_additional("saved world validation", plans);
    std::array probes{
        layout_probe(image, 0x63a5a0, 5, reinterpret_cast<std::uintptr_t>(save_layout_tell)),
        layout_probe(image, 0x63a560, 5, reinterpret_cast<std::uintptr_t>(save_layout_seek)),
        layout_probe(image, 0x63a650, 5, reinterpret_cast<std::uintptr_t>(save_layout_read)),
        layout_probe(image, 0x1a6e30, 5, reinterpret_cast<std::uintptr_t>(fixture_saved_world_load)),
        layout_probe(image, 0x2b76f0, 5, reinterpret_cast<std::uintptr_t>(fixture_saved_world_init)),
        layout_probe(image, 0x2b7b50, 5, reinterpret_cast<std::uintptr_t>(fixture_saved_world_close)),
        rf::HookRequest{"observe first saved World list", 0x2b5d65, {0x51,0x56,0x8d,0x8f,0x80,0,0,0},
            rf::HookKind::mid_hook, reinterpret_cast<void*>(fixture_saved_world_continuation), nullptr,
            "world_layout_fixture", "fixture"},
    };
    manager.install_additional("saved world validation fixture", probes);

    alignas(4) std::array<std::byte, 0x824> game{};
    alignas(4) std::array<std::byte, 0x18> loader{};
    alignas(4) std::array<unsigned, 2> world{};
    alignas(4) std::array<std::byte, 0x14> strings{};
    const auto saved_game = *reinterpret_cast<void**>(image + 0x8061ec);
    const auto saved_world = *reinterpret_cast<void**>(image + 0x806188);
    const auto saved_strings = *reinterpret_cast<void**>(image + 0x806378);
    const auto saved_table = *reinterpret_cast<void**>(image + 0x8ab3ac);
    const auto saved_center = *reinterpret_cast<void**>(image + 0x8ae5fc);
    const auto saved_refresh = *reinterpret_cast<int*>(image + 0x806254);
    write(image, 0x8061ec, game.data());
    write(image, 0x806188, world.data());
    write(image, 0x806378, strings.data());
    write(image, 0x8ab3ac, base);
    write(image, 0x8ae5fc, base + 49152u * 4);
    write(loader.data(), 0, base + 0x730c88);
    write(game.data(), 0x25, std::uint8_t{14});
    write(game.data(), 0x26, std::uint8_t{6});

    rf::map_size_profiles::Dispatch profiles;
    const std::array claimed{RONModBaseMapSizeProfileV1{14, 6, 150, 0}};
    require(profiles.attach(base, claimed), "Publish the admitted saved map profile in the fixture");
    const rf::SimulationStateDispatch state;
    const auto check = [&](unsigned width, unsigned height, bool admit, bool fail_rewind = false, bool truncated = false) {
        SaveLayoutStream stream;
        stream.compressed = &stream;
        stream.bytes.resize(truncated ? 12 : 13);
        stream.bytes[4] = 0x29;
        write(stream.bytes.data(), 5, width);
        if (!truncated) write(stream.bytes.data(), 9, height);
        stream.refuse_restore = fail_rewind;
        saved_world_fixture_entered_native_world = false;
        saved_world_fixture_rejected_cleanly = false;
        saved_world_fixture_init_calls = 0;
        saved_world_fixture_finished_reads = 0;
        saved_world_fixture_closes = 0;
        const auto result = state.load(loader.data(), &stream, base);
        const bool allow = admit && !saved_world_fixture_allocation_result && !saved_world_fixture_changed_axes;
        const bool passed = saved_world_fixture_entered_native_world == admit &&
            (allow ? result == 0 && stream.position == 13 : result == 6 && saved_world_fixture_rejected_cleanly);
        if (!passed)
            std::cerr << "Saved world fixture " << width << "x" << height << ", allow=" << allow << ", status=" << result
                      << ", entered=" << saved_world_fixture_entered_native_world
                      << ", cleanup=" << saved_world_fixture_rejected_cleanly << ", cursor=" << stream.position << '\n';
        require(passed, "Saved world validation took the wrong native path or lost the loader cleanup contract");
        require(saved_world_fixture_init_calls == (admit && !saved_world_fixture_changed_axes ? 1u : 0u) &&
                saved_world_fixture_finished_reads == (allow ? 1u : 0u) &&
                saved_world_fixture_closes == (admit && saved_world_fixture_allocation_result == 1 ? 1u : 0u),
                "A failed saved World must skip terrain reads and close any guarded partial reservation");
    };
    check(70, 90, true);
    check(150, 150, true);
    saved_world_fixture_allocation_result = 1;
    check(150, 150, true);
    saved_world_fixture_allocation_result = 2;
    check(150, 150, true);
    saved_world_fixture_allocation_result = 0;
    saved_world_fixture_changed_axes = true;
    check(70, 90, true);
    saved_world_fixture_changed_axes = false;
    check(150, 150, true);
    check(150, 149, false);
    check(151, 151, false);
    check(65536 + 70, 70, false);
    check(70, 70, false, true);
    check(70, 70, false, false, true);
    write(game.data(), 0x26, std::uint8_t{1});
    check(150, 150, false);
    write(game.data(), 0x26, std::uint8_t{6});
    write(image, 0x8ae5fc, base + 9600u * 4);
    check(150, 150, true);
    write(image, 0x8ae5fc, base + 7000u * 4);
    check(150, 150, false);

    write(image, 0x8061ec, saved_game);
    write(image, 0x806188, saved_world);
    write(image, 0x806378, saved_strings);
    write(image, 0x8ab3ac, saved_table);
    write(image, 0x8ae5fc, saved_center);
    write(image, 0x806254, saved_refresh);
    require(manager.remove("saved world validation fixture") && manager.remove("saved world validation"),
            "Roll back the saved world native guards");
}

__declspec(naked) int __cdecl invoke_scenario_import_probe(void*, const void*, unsigned, int) {
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 0x158
        mov dword ptr [ebp-0x150], 0
        push esi
        mov ecx, [ebp+0x10]
        mov [ebp-0x68], ecx
        mov eax, [ebp+0x14]
        mov esi, [ebp+0x0c]
        call dword ptr [ebp+8]
        pop esi
        mov esp, ebp
        pop ebp
        ret
    }
}

__declspec(naked) void complete_scenario_read_probe() {
    __asm {
        pop eax
        ret
    }
}

void verify_scenario_import_axes(rf::HookManager& manager, std::uint8_t* image) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const rf::BuildIdentity identity{rf::ee2024_hash, rf::ee2024_guid, 1, IMAGE_FILE_MACHINE_I386};
    const auto observation = rf::mod_observation::hooks(identity);
    const auto site = std::ranges::find(observation, "mod_scenario_read", &rf::HookRequest::name);
    require(site != observation.end(), "Missing shared scenario read hook");
    const auto plans = rf::scenario_import::plans(base);
    rf::mod_observation::bind_scenario_guard(rf::scenario_import::check_read);
    manager.install_additional("scenario observation", std::span(&*site, 1));
    manager.install_additional("scenario dimensions", plans);
    const auto continuation = layout_probe(image, 0x5b1628, 6, reinterpret_cast<std::uintptr_t>(complete_scenario_read_probe));
    manager.install_additional("scenario dimensions probe", std::span(&continuation, 1));
    const auto saved_table = *reinterpret_cast<void**>(image + 0x8ab3ac);
    const auto saved_center = *reinterpret_cast<void**>(image + 0x8ae5fc);
    write(image, 0x8ab3ac, base);
    write(image, 0x8ae5fc, base + 49152u * 4);

    rf::map_size_profiles::Dispatch profiles;
    const std::array claimed{RONModBaseMapSizeProfileV1{14, 6, 150, 0}};
    require(profiles.attach(base, claimed), "Publish the admitted scenario axis range in the fixture");
    using Bytes = std::vector<std::uint8_t>;
    const auto chunk = [](unsigned tag, unsigned children, Bytes payload) {
        Bytes bytes(8);
        write(bytes.data(), 0, static_cast<unsigned>(8 + payload.size()));
        write(bytes.data(), 4, static_cast<std::uint16_t>(tag));
        write(bytes.data(), 6, static_cast<std::uint16_t>(children));
        bytes.insert(bytes.end(), payload.begin(), payload.end());
        return bytes;
    };
    const auto append = [](Bytes& bytes, const Bytes& child) {
        bytes.insert(bytes.end(), child.begin(), child.end());
    };
    const auto make = [&](unsigned world_tag, unsigned width, unsigned height, unsigned tile_width, bool truncate_heights) {
        const auto cells = width * height;
        const auto tiles = cells * 16;
        Bytes world_meta(12), tile_meta(12);
        write(world_meta.data(), 0, cells);
        write(world_meta.data(), 4, width);
        write(world_meta.data(), 8, height);
        write(tile_meta.data(), 0, tiles);
        write(tile_meta.data(), 4, tile_width);
        write(tile_meta.data(), 8, height * 4);
        auto world = chunk(0x0f, 0, std::move(world_meta));
        append(world, chunk(0x10, 0, Bytes(cells * 4)));
        auto tile = chunk(0x11, 0, std::move(tile_meta));
        append(tile, chunk(0x12, 0, Bytes(tiles * 2)));
        auto terrain = chunk(world_tag, 2, std::move(world));
        append(terrain, chunk(world_tag == 0x0c ? 0x0e : 0x44, 2, std::move(tile)));
        const auto height_bytes = (width * 4 + 1) * (height * 4 + 1) * 4;
        append(terrain, chunk(0x59, 0, Bytes(height_bytes - (truncate_heights ? 1 : 0))));
        return chunk(0, 1, chunk(2, 3, std::move(terrain)));
    };
    const auto select_length = [&](const Bytes& data, int actual) {
        return invoke_scenario_import_probe(image + 0x5b1622, data.data(),
            static_cast<unsigned>(data.size()), actual);
    };
    const auto check = [&](const Bytes& data, bool allow) {
        const auto length = static_cast<int>(data.size());
        require(select_length(data, length) == (allow ? length : 0),
                "Scenario guard did not select the expected native ChunkRead length");
    };

    for (const auto format : {0x0cU, 0x43U, 0x58U}) check(make(format, 70, 90, 280, false), true);
    check(make(0x58, 150, 90, 600, false), true);
    check(make(0x58, 151, 90, 604, false), false);
    check(make(0x58, 70, 90, 360, false), false);
    check(make(0x58, 70, 90, 280, true), false);
    auto malformed = make(0x58, 70, 90, 280, false);
    write(malformed.data(), 8 + 8 + 8 + 8 + 4, 65536 + 70u);
    check(malformed, false);
    const auto valid = make(0x58, 70, 90, 280, false);
    auto oversized_child = valid;
    write(oversized_child.data(), 16, static_cast<unsigned>(oversized_child.size()));
    check(oversized_child, false);
    require(select_length(valid, static_cast<int>(valid.size()) - 1) == 0 &&
            select_length(valid, -1) == 0, "A short or failed native read must leave ChunkRead unopened");

    write(image, 0x8ae5fc, base + 7000u * 4);
    check(make(0x58, 150, 90, 600, false), false);
    write(image, 0x8ab3ac, saved_table);
    write(image, 0x8ae5fc, saved_center);
    require(manager.remove("scenario dimensions probe") && manager.remove("scenario dimensions") &&
            manager.remove("scenario observation"), "Roll back the shared scenario import site and guard");
    rf::mod_observation::bind_scenario_guard(nullptr);
}

void verify_save_layout_probe(rf::HookManager& manager, std::uint8_t* image) {
    using namespace rf::object_capacity;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const std::array stream_probes{
        layout_probe(image, 0x63a5a0, 5, reinterpret_cast<std::uintptr_t>(save_layout_tell)),
        layout_probe(image, 0x63a560, 5, reinterpret_cast<std::uintptr_t>(save_layout_seek)),
        layout_probe(image, 0x63a650, 5, reinterpret_cast<std::uintptr_t>(save_layout_read)),
    };
    manager.install_additional("save layout probe", stream_probes);

    auto stock = make_save_layout_prefix(15, {}, 3000);
    const auto older = rf::SimulationStateDispatch::probe_object_layout(&stock, base);
    require(older.selections[0].scenario.directory == L"mod path" &&
        older.legacy_game_info && older.selections[0].scenario.id == 0 && older.selections[0].game.id == 0,
        "Legacy paths are diagnostic history and must not invent a v16 package selection");
    require(older.status == SaveLayoutStatus::ready && older.layout == Layout{} && stock.position == 4,
        "Legacy prefixed save must report the stock tuple and leave the input cursor untouched");

    constexpr Layout large{15000, 3000};
    auto current = make_save_layout_prefix(16, large, large.total());
    current.compressed = &current;
    const auto modern = rf::SimulationStateDispatch::probe_object_layout(&current, base);
    require(modern.status == SaveLayoutStatus::ready && modern.layout == large &&
        modern.declared_total == 18000 && current.position == 4,
        "Follow the structured modern prefix past an earlier decoy; rewind the gzip input");

    require(modern.selections[0].scenario.id == 0xafafafafafafafafULL &&
        modern.selections[0].game.id == 0xeaeaeaeaeaeaeaeaULL &&
        modern.selections[0].scenario.directory == L"mod path" &&
        modern.selections[1].scenario.directory == L"mod path" &&
        modern.selections[1].game.directory == modern.selections[0].game.directory,
        "Preserve both independently serialized native selections while rewinding the stream");
    for (const auto [byte, bit] : std::array<std::pair<unsigned, unsigned>, 6>{{
             {1, 0x02}, {1, 0x08}, {1, 0x10}, {1, 0x40}, {2, 0x02}, {2, 0x08}}}) {
        auto excluded = make_save_layout_prefix(16, large, large.total());
        excluded.bytes[excluded.bytes.size() - 32 + byte] = static_cast<std::uint8_t>(bit);
        const auto result = rf::SimulationStateDispatch::probe_object_layout(&excluded, base);
        require(result.status == SaveLayoutStatus::unsupported_mode && result.layout == large &&
                result.declared_total == static_cast<unsigned>(large.total()) && excluded.position == 4,
            "A wide saved mode excluded by fresh initialization must be refused before native reconstruction");
        auto stock_mode = make_save_layout_prefix(16, {}, 3000);
        stock_mode.bytes[stock_mode.bytes.size() - 32 + byte] = static_cast<std::uint8_t>(bit);
        require(rf::SimulationStateDispatch::probe_object_layout(&stock_mode, base).status == SaveLayoutStatus::ready &&
                stock_mode.position == 4, "Stock layouts retain their native mode admission");
    }
    auto legacy_wide = make_save_layout_prefix(15, large, large.total());
    require(rf::SimulationStateDispatch::probe_object_layout(&legacy_wide, base).status == SaveLayoutStatus::ready &&
            legacy_wide.position == 4, "Legacy wide saves use the same verified fixed-size mode header");
    auto replay_mode = make_save_layout_prefix(16, large, large.total());
    replay_mode.bytes[replay_mode.bytes.size() - 32] = 0x10;
    replay_mode.bytes[replay_mode.bytes.size() - 31] = 1; // Saved scene bit is cleared by native Game::walk_data.
    require(rf::SimulationStateDispatch::probe_object_layout(&replay_mode, base).status == SaveLayoutStatus::ready,
        "An otherwise supported replay/save keeps the admitted partition and ordinary scene-render bit");
    for (const unsigned header : {0, 4}) {
        auto bad_mask = make_save_layout_prefix(16, large, large.total());
        write(bad_mask.bytes.data(), bad_mask.bytes.size() - 40 + header, 0xffffffffu);
        require(rf::SimulationStateDispatch::probe_object_layout(&bad_mask, base).status == SaveLayoutStatus::malformed &&
                bad_mask.position == 4, "Reject an invalid fixed-size semaphore header without consuming the caller's cursor");
    }

    auto inconsistent = make_save_layout_prefix(16, large, 17000);
    const auto mismatch = rf::SimulationStateDispatch::probe_object_layout(&inconsistent, base);
    require(mismatch.status == SaveLayoutStatus::inconsistent_total && mismatch.layout == large &&
        mismatch.declared_total == 17000 && inconsistent.position == 4,
        "A known layout with a contradictory saved total is surfaced without rewriting it");

    current.bytes.pop_back();
    require(rf::SimulationStateDispatch::probe_object_layout(&current, base).status == SaveLayoutStatus::malformed &&
        current.position == 4, "Reject truncation and restore the cursor");
    stock.bytes[0] = 17;
    require(rf::SimulationStateDispatch::probe_object_layout(&stock, base).status == SaveLayoutStatus::unsupported_version &&
        stock.position == 4, "Unknown version must not be interpreted as the current format");
    stock.bytes[0] = 15;
    stock.refuse_restore = true;
    require(rf::SimulationStateDispatch::probe_object_layout(&stock, base).status == SaveLayoutStatus::stream_error,
        "A failed rewind must prevent a native continuation at the wrong cursor");
    auto envelope = [](std::uint32_t length, std::uint32_t capacity,
                       std::initializer_list<std::uint8_t> slots, std::initializer_list<std::uint32_t> types) {
        SaveLayoutStream stream;
        stream.bytes.resize(4);
        const auto append_u32 = [&](std::uint32_t value) {
            for (unsigned shift = 0; shift < 32; shift += 8)
                stream.bytes.push_back(static_cast<std::uint8_t>(value >> shift));
        };
        append_u32(length);
        if (!length) return stream;
        append_u32(capacity);
        stream.bytes.insert(stream.bytes.end(), {0xff, 0xff, 0x20});
        stream.bytes.insert(stream.bytes.end(), slots);
        for (const auto type : types) append_u32(type);
        append_u32(capacity);
        stream.bytes.insert(stream.bytes.end(), {0xff, 0xff});
        return stream;
    };
    const auto probe_list = [&](SaveLayoutStream stream, bool admissible, bool rewinds = true) {
        require(rf::SimulationStateDispatch::verify_saved_object_list(&stream, base, 32768) == admissible &&
                (!rewinds || stream.position == 4), "Check the complete object list envelope and restore its cursor");
    };
    probe_list(envelope(0, 0, {}, {}), true);
    auto valid_list = envelope(6, 32768, {0, 1, 0, 1, 1, 1}, {0, 1, 2, 3});
    probe_list(valid_list, true);
    for (std::size_t length = 4; length < valid_list.bytes.size(); ++length) {
        auto truncated = valid_list;
        truncated.bytes.resize(length);
        probe_list(std::move(truncated), false);
    }
    probe_list(envelope(2, 1, {1, 0}, {0}), false);
    probe_list(envelope(0xffffffffu, 32, {}, {}), false);
    probe_list(envelope(1, 32769, {1}, {0}), false);
    probe_list(envelope(1, 40, {2}, {0}), false);
    probe_list(envelope(1, 40, {1}, {0xffffffffu}), false);
    probe_list(envelope(1, 40, {1}, {4}), false);
    auto conflicting = valid_list;
    write(conflicting.bytes.data(), conflicting.bytes.size() - 6, 30'000u);
    probe_list(std::move(conflicting), false);
    valid_list.refuse_restore = true;
    probe_list(std::move(valid_list), false, false);
    require(manager.remove("save layout probe"), "Restore the three native stream operations");
}

__declspec(naked) void __cdecl invoke_gzip_footer_probe(void*, void*, std::uint32_t) {
    __asm {
        push esi
        mov edx, [esp+8]
        mov esi, [esp+0x0c]
        mov eax, [esp+0x10]
        mov ecx, esi
        call edx
        pop esi
        ret
    }
}

struct GzipSaveProbe {
    struct Member {
        int decoded{};
        std::uint32_t stated_size{};
        int status{1};
        bool has_footer{true};
    };
    void* compressed{};
    void* regular{};
    std::array<std::byte, 0x60> gzip{};
    std::array<Member, 2> members{};
    std::size_t next{};
    int position{4};
    void* footer_code{};
    bool refuse_restore{};
};

int __fastcall gzip_save_tell(GzipSaveProbe* file, void*) noexcept {
    return file->position;
}

int __fastcall gzip_save_seek(GzipSaveProbe* file, void*, int position, int) noexcept {
    if (position && file->refuse_restore) return -1;
    if (!position) {
        file->next = 0;
        write(file->gzip.data(), 0x14, std::uint32_t{});
        write(file->gzip.data(), 0x38, 0);
    }
    file->position = position;
    return position;
}

int __fastcall gzip_save_read(GzipSaveProbe* file, void*, void*, int size) noexcept {
    if (file->next == file->members.size() || file->members[file->next].decoded == 0) return 0;
    const auto member = file->members[file->next++];
    if (size < member.decoded) return -1;
    file->position += member.decoded;
    write(file->gzip.data(), 0x14, static_cast<std::uint32_t>(file->position));
    write(file->gzip.data(), 0x38, member.status);
    if (member.has_footer) invoke_gzip_footer_probe(file->footer_code, file->gzip.data(), member.stated_size);
    return member.decoded;
}

void verify_compressed_save_integrity(rf::HookManager& manager, std::uint8_t* image) {
    using State = rf::SimulationStateDispatch;
    constexpr unsigned header_check = 0x108da0;
    constexpr unsigned footer = 0x10923f;
    constexpr unsigned header_check_return = 0x109244;
    constexpr unsigned finish_read = 0x10928d;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto plans = State::save_stream_integrity_plans();
    manager.validate(plans);
    const auto fixture_return = [image](unsigned site) {
        return rf::HookRequest{"gzip footer fixture return", site, {image[site]}, rf::HookKind::bytes, nullptr,
            nullptr, "gzip_footer_fixture", "fixture", {0xc3}};
    };
    const std::array probes{
        layout_probe(image, 0x63a5a0, 5, reinterpret_cast<std::uintptr_t>(gzip_save_tell)),
        layout_probe(image, 0x63a560, 5, reinterpret_cast<std::uintptr_t>(gzip_save_seek)),
        layout_probe(image, 0x63a650, 5, reinterpret_cast<std::uintptr_t>(gzip_save_read)),
        fixture_return(header_check), fixture_return(header_check_return), fixture_return(finish_read),
    };
    manager.install_additional("gzip footer fixtures", probes);
    manager.install_additional("gzip footer check", std::span(plans).subspan(1, 1));
    const auto verify = [&](std::array<GzipSaveProbe::Member, 2> members, bool refuse_restore = false) {
        GzipSaveProbe file{};
        file.compressed = file.gzip.data();
        file.members = members;
        file.footer_code = image + footer;
        file.refuse_restore = refuse_restore;
        const auto accepted = State::verify_capacity_save_stream(&file, base);
        require(!accepted || file.position == 4, "A checked save must resume at the exact original native cursor");
        return accepted;
    };
    require(verify({{{900, 900}, {}}}) && verify({{{900, 900}, {400, 400}}}),
        "A single member and concatenated members must preserve the input position");
    require(!verify({{{900, 901}, {}}}) && !verify({{{900, 900}, {400, 1300}}}),
        "Compare ISIZE with each member rather than with the complete stream");
    require(!verify({{{900, 900, -3}, {}}}) && !verify({{{900, 900, -5, false}, {}}}) &&
            !verify({{{900, 900}, {400, 400, 1, false}}}) && !verify({{{900, 900}, {}}}, true),
        "Refuse a short footer, incomplete inflate stream, unchecked last member and failed rewind");
    GzipSaveProbe plain{};
    require(!State::verify_capacity_save_stream(&plain, base), "Refuse a native stream without an open file");
    plain.regular = &plain;
    require(State::verify_capacity_save_stream(&plain, base) && plain.position == 4,
        "An ordinary native file must retain its stock read path");
    require(manager.remove("gzip footer check") && manager.remove("gzip footer fixtures"),
        "Restore the native gzip footer and stream fixtures");
}

void verify_scenario_export_layout(rf::HookManager& manager, std::uint8_t* image) {
    using namespace rf::object_capacity;
    constexpr unsigned entry = 0x5af2c0;
    constexpr unsigned tail = entry + 5;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    // Stand in for the file writer and return the sum of the this pointer and its three arguments.
    const std::vector<std::uint8_t> continuation{
        0x8b,0x45,0x08, 0x03,0x45,0x0c, 0x03,0x45,0x10, 0x03,0xc1, 0x8b,0xe5, 0x5d, 0xc2,0x0c,0x00
    };
    const rf::HookRequest writer{"scenario writer probe", tail, {image + tail, image + tail + continuation.size()},
        rf::HookKind::bytes, nullptr, nullptr, "scenario_export_fixture", "fixture", continuation};
    manager.install_additional("scenario writer probe", std::span(&writer, 1));
    const auto guard = scenario_export_plan(base);
    manager.install_additional("scenario layout guard", std::span(&guard, 1));

    std::array<std::byte, 0x200> objects{};
    std::array<std::byte, 0x700> game{};
    constexpr std::array globals{0x80618c,0x806190,0x806198,0x8061ec};
    std::array<std::uintptr_t, globals.size()> saved_globals{};
    for (std::size_t i = 0; i < globals.size(); ++i)
        std::memcpy(&saved_globals[i], image + globals[i], sizeof(std::uintptr_t));
    auto* starts = reinterpret_cast<int*>(image + 0x8ab2fc);
    auto* ends = reinterpret_cast<int*>(image + 0x8ab2f0);
    std::array<int, 3> saved_starts{}, saved_ends{};
    std::copy_n(starts, 3, saved_starts.begin());
    std::copy_n(ends, 3, saved_ends.begin());
    write(image, 0x80618c, objects.data());
    write(image, 0x806190, ends);
    write(image, 0x806198, starts);
    write(image, 0x8061ec, game.data());
    write(game.data(), 0x6c0, 3000);
    write(objects.data(), 0x1f4, 1);
    starts[0] = 0;
    starts[1] = ends[0] = 2000;
    starts[2] = ends[1] = ends[2] = 3000;
    const auto old_flags = image[0xa3a390];
    image[0xa3a390] = 1;

    const auto run = [&] {
        using Export = int (__thiscall *)(void*, const void*, const void*, void*);
        return reinterpret_cast<Export>(base + entry)(reinterpret_cast<void*>(2), reinterpret_cast<void*>(3),
                                                       reinterpret_cast<void*>(5), reinterpret_cast<void*>(7));
    };
    require(run() == 17, "The real detour must preserve the exporter ABI when the stock format is safe");
    {
        FreshInitialization capacity;
        require(capacity.attach(base, manager, "scenario layout guard", {}), "Attach the layout owner");
        require(run() == 17, "The exporter accepts the idle stock layout owner");
        {
            LoadTransition load;
            const SaveLayoutProbe stock{SaveLayoutStatus::ready, {}, 3000};
            require(load.begin(capacity, game.data(), stock), "Reserve an object load with unchanged stock bytes");
            require(run() == 1, "A reserved load must exclude export even while the live bounds still match stock");
        }
        require(run() == 17, "The exporter resumes after the load releases ownership");
    }
    write(objects.data(), 0x15c, 2001);
    require(run() == 1, "Reject a mark outside the fixed bitset before calling the exporter");
    write(objects.data(), 0x15c, 2000);
    constexpr Layout larger_buildings{2000, 2000};
    manager.install_additional("scenario capacity fixture", operand_plan({}, larger_buildings));
    require(run() == 1, "Reject instructions that have changed before the new tables are published");
    write(game.data(), 0x6c0, 4000);
    starts[2] = ends[1] = ends[2] = 4000;
    require(run() == 1, "Reject a buildings-only expansion even when the unit bitset still fits");

    constexpr Layout larger_units{2500, 1000};
    require(manager.rewrite_byte_group("scenario capacity fixture", "object_capacity_operands",
        operand_plan(larger_buildings, larger_units)), "Switch the fixture to an expanded unit range");
    write(game.data(), 0x6c0, 3500);
    starts[1] = ends[0] = 2500;
    starts[2] = ends[1] = ends[2] = 3500;
    require(run() == 1 && manager.remove("scenario capacity fixture"), "Reject a fully consistent wide layout");
    write(game.data(), 0x6c0, 3000);
    starts[1] = ends[0] = 2000;
    starts[2] = ends[1] = ends[2] = 3000;
    require(run() == 17 && manager.remove("scenario layout guard") && run() == 17,
        "Resume stock exports and restore the original entry on rollback");
    require(manager.remove("scenario writer probe"), "Restore the byte span after the detour");
    for (std::size_t i = 0; i < globals.size(); ++i) write(image, globals[i], saved_globals[i]);
    std::copy(saved_starts.begin(), saved_starts.end(), starts);
    std::copy(saved_ends.begin(), saved_ends.end(), ends);
    image[0xa3a390] = old_flags;
}

std::array<std::wstring, 2> audio_attempts;
unsigned audio_attempt_count;
bool refuse_xasl;

HMODULE WINAPI observe_audio_open(LPCWSTR path) {
    if (audio_attempt_count < audio_attempts.size()) audio_attempts[audio_attempt_count] = path ? path : L"";
    ++audio_attempt_count;
    const bool alternate = path && std::filesystem::path(path).filename() == L"xasl.dll";
    if (alternate && refuse_xasl) return nullptr;
    return reinterpret_cast<HMODULE>(alternate ? 0x2000 : 0x1000);
}

__declspec(naked) HMODULE __cdecl invoke_audio_loader(const void*, LPCWSTR) {
    __asm {
        mov eax, [esp + 4]
        push dword ptr [esp + 8]
        jmp eax
    }
}

void verify_audio_backend(rf::HookManager& manager, std::uint8_t* image, const std::filesystem::path& exe) {
    constexpr unsigned site = 0x13fc22, slot = 0x88dc3c;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    relocate_fixture_operand(image, site + 2, 0xc8dc3c);
    const auto prefer = rf::audio_backend::plan(base, true);
    const auto stock = rf::audio_backend::plan(base, false);
    const auto entry = reinterpret_cast<std::uintptr_t>(observe_audio_open);
    std::vector<std::uint8_t> target(sizeof(entry));
    write(target.data(), 0, entry);
    const std::array fixture{
        rf::HookRequest{"audio loader fixture", slot, {image + slot, image + slot + sizeof(entry)},
            rf::HookKind::bytes, nullptr, nullptr, {}, {}, std::move(target)},
        rf::HookRequest{"audio loader fixture return", site + 6, {image[site + 6]},
            rf::HookKind::bytes, nullptr, nullptr, {}, {}, {0xc3}},
    };
    manager.install_additional("audio fixture", fixture);
    manager.install_additional("stock audio request", std::span(&stock, 1));
    require(manager.overlapping(site, 6).size() == 1, "The stock audio request owns the native DLL loader span");
    const auto path = std::filesystem::absolute(exe).replace_filename(L"dssl.dll");
    audio_attempt_count = 0;
    require(invoke_audio_loader(image + site, path.c_str()) == reinterpret_cast<HMODULE>(0x1000) &&
            audio_attempt_count == 1 && audio_attempts[0] == path.native(),
            "The original indirect audio loader must keep its argument and return");
    require(manager.remove("stock audio request"), "Release the stock policy guard");
    manager.install_additional("preferred audio request", std::span(&prefer, 1));
    audio_attempt_count = 0;
    require(invoke_audio_loader(image + site, path.c_str()) == reinterpret_cast<HMODULE>(0x2000) &&
            audio_attempt_count == 1 && std::filesystem::path(audio_attempts[0]).filename() == L"xasl.dll",
            "The XASL policy must pass the verified alternate path and preserve the return value");
    refuse_xasl = true;
    audio_attempt_count = 0;
    require(invoke_audio_loader(image + site, path.c_str()) == reinterpret_cast<HMODULE>(0x1000) &&
            audio_attempt_count == 2 && audio_attempts[1] == path.native(),
            "A failed alternate open must return the original loader's result");
    refuse_xasl = false;
    const auto missing = path.parent_path() / L"unavailable-audio-fixture" / path.filename();
    audio_attempt_count = 0;
    require(invoke_audio_loader(image + site, missing.c_str()) == reinterpret_cast<HMODULE>(0x1000) &&
            audio_attempt_count == 1 && audio_attempts[0] == missing.native(),
            "An absent alternate DLL must never be passed to the native loader");
    require(manager.remove("preferred audio request") && manager.remove("audio fixture") &&
            std::equal(prefer.expected.begin(), prefer.expected.end(), image + site),
            "Audio backend rollback must restore the relocated native call");
}

std::uintptr_t texture_fixture_image;
unsigned texture_fallback_calls;
const void* fallback_tileset;
const void* fallback_base_dir;
const void* fallback_texture_name;

void* __fastcall observe_texture_fallback(void* tileset, void*, void* result, const void* directory, const void* name) {
    ++texture_fallback_calls;
    fallback_tileset = tileset;
    fallback_base_dir = directory;
    fallback_texture_name = name;
    using Construct = void* (__thiscall *)(void*, const wchar_t*);
    return reinterpret_cast<Construct>(texture_fixture_image + 0x61edd0)(result, L"native-fallback.tga");
}

__declspec(naked) void fixture_texture_native_tail() {
    __asm {
        mov esp, ebp
        pop ebp
        jmp observe_texture_fallback
    }
}

void verify_texture_paths(rf::HookManager& manager, std::uint8_t* image, const std::filesystem::path& exe) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    texture_fixture_image = base;
    texture_fallback_calls = 0;
    relocate_fixture_operand(image, 0x61edd4, 0xcc2311); // String constructor's module byte.
    const auto hook = rf::XmlPathDispatch::texture_plan();
    const auto continuation = hook.rva + hook.expected.size();
    auto jump = rf::selection_call::bytes(base + continuation, reinterpret_cast<std::uintptr_t>(fixture_texture_native_tail));
    jump.front() = 0xe9;
    const rf::HookRequest probe{"native texture continuation fixture", static_cast<std::uint32_t>(continuation),
        {image + continuation, image + continuation + jump.size()}, rf::HookKind::bytes, nullptr, nullptr, {}, {}, std::move(jump)};
    manager.install_additional("texture continuation fixture", std::span(&probe, 1));
    {
        rf::XmlPathDispatch dispatch;
        const auto texture = std::filesystem::absolute(exe).parent_path() / L"terrain art/tilesets/dirty/sand.tga";
        const RONModBaseXmlPathClaimV1 claim{L"terrain art/tilesets/dirty/fixture.tga", texture.c_str(), nullptr};
        const auto installed = dispatch.claim("mapped texture fixture", std::span(&claim, 1), nullptr, [&] {
            manager.install_additional("tileset path fixture", std::span(&hook, 1));
            return RONMODBASE_HOOK_GROUP_OK;
        }, true);
        require(installed == RONMODBASE_HOOK_GROUP_OK, "Reserve the shared terrain resolver and pin its texture");
        dispatch.attach(base);

        using Construct = void* (__thiscall *)(void*, const wchar_t*);
        using Text = const wchar_t* (__thiscall *)(const void*);
        using Resolve = void* (__thiscall *)(void*, void*, const void*, const void*);
        const auto construct = reinterpret_cast<Construct>(base + 0x61edd0);
        const auto text = reinterpret_cast<Text>(base + 0x61f0a0);
        const auto resolve = reinterpret_cast<Resolve>(base + hook.rva);
        std::array<std::uint32_t, 5> tileset{}, directory{}, name{}, first{}, second{};
        construct(directory.data(), L".\\Terrain Art\\Tilesets\\Dirty\\");
        construct(name.data(), L"FIXTURE.TGA");
        require(resolve(tileset.data(), first.data(), directory.data(), name.data()) == first.data(),
                "The native texture entry must return the caller's String storage");
        require(texture_fallback_calls == 0 && std::filesystem::path(text(first.data())) == texture.lexically_normal(),
                "The native texture entry must resolve an accepted path without entering its trampoline");
        construct(name.data(), L"another-texture.tga");
        require(resolve(tileset.data(), second.data(), directory.data(), name.data()) == second.data() &&
                texture_fallback_calls == 1 && fallback_tileset == tileset.data() &&
                fallback_base_dir == directory.data() && fallback_texture_name == name.data() &&
                std::wstring_view(text(second.data())) == L"native-fallback.tga" &&
                std::filesystem::path(text(first.data())) == texture.lexically_normal(),
                "The trampoline must preserve unmatched arguments and the borrowed first path");
        require(manager.recheck() == 0 && manager.remove("tileset path fixture") &&
                std::equal(hook.expected.begin(), hook.expected.end(), image + hook.rva),
                "Restore the native texture resolver before releasing its pinned data");
    }
    require(manager.remove("texture continuation fixture"), "Restore the native terrain continuation");
    texture_fixture_image = 0;
}

__declspec(naked) std::uint32_t __cdecl invoke_resource_candidate(const void*, std::uint32_t, std::uint32_t) {
    __asm {
        mov ecx, [esp + 8]
        mov edx, [esp + 0ch]
        call dword ptr [esp + 4]
        mov eax, ecx
        ret
    }
}

__declspec(naked) std::uint32_t __cdecl invoke_terrain_candidate(const void*, std::uint32_t, std::uint32_t) {
    __asm {
        mov edx, [esp + 8]
        mov ecx, [esp + 0ch]
        call dword ptr [esp + 4]
        mov eax, edx
        ret
    }
}

__declspec(naked) int __cdecl run_resource_assignment(const void*, int, int) {
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 0xd0
        mov eax, [ebp + 8]
        mov ecx, [ebp + 12]
        mov edx, [ebp + 16]
        mov [ebp - 0x50], ecx
        mov [ebp - 0x54], edx
        mov dword ptr [ebp - 0xd0], 7
        call eax
        mov esp, ebp
        pop ebp
        ret
    }
}

void verify_large_world_resource_assignment(rf::HookManager& manager, std::uint8_t* image) {
    const std::array tails{
        rf::HookRequest{"nearest start fixture result", 0x29138e, {0x8b,0x4d,0x0c,0x81,0xf9,0x1f,0x02,0,0},
                        rf::HookKind::bytes, nullptr, nullptr, {}, {}, {0xb8,0,0,0,0,0xc3,0x90,0x90,0x90}},
        rf::HookRequest{"direct placement fixture result", 0x29153c, {0x8b,0x4d,0x0c,0x8d,0x34,0x76,0x8d,0x3c,0x7f},
                        rf::HookKind::bytes, nullptr, nullptr, {}, {}, {0xb8,1,0,0,0,0xc3,0x90,0x90,0x90}},
    };
    manager.install_additional("regional resource fixture tails", tails);
    const auto test = [&](int width, int count) { return run_resource_assignment(image + 0x29137f, width, count); };
    require(test(100, 7) == 0 && test(495, 7) == 0 && test(100, -1) == 1,
            "The original signed regional resource branch must depend on the count");
    const auto plans = rf::world_generation::large_world_resource_assignment_plans();
    manager.install_additional("regional resource assignment", plans);
    require(test(100, 7) == 0 && test(100, 8) == 0 && test(100, -1) == 1 &&
            test(101, 7) == 1 && test(150, 8) == 1 && test(495, 7) == 1,
            "The claimant must bypass only the nearest-start test on worlds wider than 100");
    require(manager.remove("regional resource assignment") && test(495, 7) == 0 &&
            std::memcmp(image + plans[1].rva, plans[1].expected.data(), plans[1].expected.size()) == 0,
            "Rollback must restore the exact native resource branch");
    require(manager.remove("regional resource fixture tails"), "Restore the regional resource fixture tails");
}

void verify_wide_region_candidates(rf::HookManager& manager, std::uint8_t* image) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto plans = rf::random_ranges::wide_region_candidate_plans(base);
    std::array<rf::HookRequest, 4> tails;
    for (std::size_t index = 0; index < plans.size(); ++index) {
        const auto& plan = plans[index];
        const auto end = static_cast<std::uint32_t>(plan.rva + plan.expected.size());
        const auto length = index < 2 ? 6u : 3u;
        std::vector<std::uint8_t> ret(length, 0x90);
        ret[0] = 0xc3;
        tails[index] = {"candidate iteration fixture return", end, {image + end, image + end + length},
                        rf::HookKind::bytes, nullptr, nullptr, {}, {}, std::move(ret)};
    }
    manager.install_additional("regional candidate fixture returns", tails);
    using Draw = int (__thiscall *)(std::uint32_t*);
    const auto resource_seed = reinterpret_cast<Draw>(image + plans[0].rva);
    const auto terrain_seed = reinterpret_cast<Draw>(image + plans[1].rva);
    const auto resource_step = image + plans[2].rva;
    const auto terrain_step = image + plans[3].rva;
    std::uint32_t seed = 0;
    require(resource_seed(&seed) == 62302 && seed == 0x3c6ef35f &&
            invoke_resource_candidate(resource_step, 1, 200) == 0xb400 &&
            invoke_terrain_candidate(terrain_step, 1, 200) == 0xb400,
            "The original regional sites use a short draw and a 16-bit state");

    auto rival = plans.back();
    rival.owner = "earlier region mod";
    manager.install_additional("earlier region mod", std::span(&rival, 1));
    bool conflicted = false;
    try { manager.install_additional("regional candidate policy", plans); }
    catch (const std::runtime_error&) { conflicted = true; }
    require(conflicted && !manager.has_group("regional candidate policy") &&
            std::ranges::all_of(std::span(plans).first<3>(), [image](const auto& plan) {
                return std::equal(plan.expected.begin(), plan.expected.end(), image + plan.rva);
            }), "An overlap at the final regional search site leaves both seed spans and the other loop unchanged");
    require(manager.remove("earlier region mod"), "Restore the regional conflict fixture");

    const auto mixed = rf::random_ranges::mixed_multiply_high_plans();
    manager.install_additional("regional candidate mixed RNG", mixed);
    manager.install_additional("regional candidate policy", plans);
    std::uint32_t other_seed = 0;
    seed = 0;
    require(resource_seed(&seed) == 506947480 && terrain_seed(&other_seed) == 506947480 &&
            seed == 0x3c6ef35f && other_seed == seed,
            "Both native seed calls use the wide mixed range with exactly one draw");
    for (const auto& [length, period] : std::array{
            std::pair{1u, 2u}, std::pair{100u, 128u}, std::pair{65536u, 131072u}, std::pair{245025u, 262144u}}) {
        std::vector<bool> seen(period + 1);
        auto state = length;
        for (std::uint32_t iteration = 0; iteration < period; ++iteration) {
            require(state && state <= period && !seen[state], "Every state must occur once per native cycle");
            seen[state] = true;
            const auto expected = (((state - 1) * 0x6c078965u + 0x3c6ef35fu) & (period - 1)) + 1;
            const auto next = invoke_resource_candidate(resource_step, state, length);
            require(next == expected && invoke_terrain_candidate(terrain_step, state, length) == next,
                    "Both machine adapters must match the release recurrence in their native register roles");
            state = next;
        }
        require(state == length, "The original repeat check must eventually return to its starting state");
    }
    require(manager.recheck() == 0 && manager.remove("regional candidate policy") &&
            manager.remove("regional candidate mixed RNG") &&
            invoke_resource_candidate(resource_step, 1, 200) == 0xb400 &&
            invoke_terrain_candidate(terrain_step, 1, 200) == 0xb400 &&
            manager.remove("regional candidate fixture returns"),
            "Removing the regional policy restores the original instruction streams");
}

__declspec(naked) int __cdecl invoke_weighted_resource_choice(const void*, std::uint32_t*, const void*) {
    __asm {
        push ebp
        mov ebp, esp
        push ebx
        push esi
        mov ebx, [ebp + 16]
        mov esi, [ebx + 0ch]
        mov ecx, [ebp + 12]
        push offset return_resource_choice
        push 0ffffh
        push 0
        jmp dword ptr [ebp + 8]
    return_resource_choice:
        pop esi
        pop ebx
        pop ebp
        ret
    }
}

__declspec(naked) int __cdecl invoke_weighted_terrain_choice(const void*, std::uint32_t*, const void*) {
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 54h
        mov eax, [ebp + 16]
        mov edx, [eax + 0ch]
        mov [ebp - 54h], edx
        mov edx, [eax + 10h]
        mov [ebp - 50h], edx
        mov ecx, [ebp + 12]
        push offset return_terrain_choice
        push 0ffffh
        push 0
        jmp dword ptr [ebp + 8]
    return_terrain_choice:
        mov esp, ebp
        pop ebp
        ret
    }
}

void verify_weighted_region_choice(rf::HookManager& manager, std::uint8_t* image) {
    constexpr std::size_t region_stride = 0x88;
    std::array<std::array<std::uintptr_t, 3>, 3> nodes{};
    std::array<std::uintptr_t, 5> list{}, regions{};
    std::array<std::array<int, region_stride / sizeof(int)>, 128> table{};
    const auto address = [](const auto& data) { return reinterpret_cast<std::uintptr_t>(data.data()); };
    for (std::size_t index = 0; index < nodes.size(); ++index) {
        nodes[index] = {address(nodes[(index + 1) % nodes.size()]),
                        address(nodes[(index + nodes.size() - 1) % nodes.size()]), index + 1};
    }
    list[3] = nodes.size();
    list[4] = address(nodes.front());
    regions[4] = address(table);
    auto& native_regions = *reinterpret_cast<std::uintptr_t*>(image + 0x8061b8);
    const auto previous_regions = std::exchange(native_regions, address(regions));
    const auto plans = rf::random_ranges::weighted_region_choice_plans(reinterpret_cast<std::uintptr_t>(image));

    const std::array tails{
        rf::HookRequest{"resource cursor fixture result", 0x28f4a2, {0x8b,0x4b,0x10},
                        rf::HookKind::bytes, nullptr, nullptr, {}, {}, {0x8b,0xc6,0xc3}},
        rf::HookRequest{"terrain cursor fixture result", 0x2a81a5, {0x8b,0x55,0xb0,0x85},
                        rf::HookKind::bytes, nullptr, nullptr, {}, {}, {0x8b,0x45,0xf0,0xc3}},
    };
    manager.install_additional("regional weighted choice fixture returns", tails);
    const auto expect = [&](int selected, std::uint32_t next_seed) {
        std::uint32_t resource_seed{}, terrain_seed{};
        const auto resource = invoke_weighted_resource_choice(image + plans[0].rva, &resource_seed, list.data());
        const auto terrain = invoke_weighted_terrain_choice(image + plans[1].rva, &terrain_seed, list.data());
        require(resource == selected && terrain == selected &&
                resource_seed == next_seed && terrain_seed == next_seed,
                "Both native list start sites must select the verified index and consume the expected RNG draw");
    };
    constexpr auto advanced = 0x3c6ef35fu;
    expect(1, advanced);
    const auto mixed = rf::random_ranges::mixed_multiply_high_plans();
    manager.install_additional("regional weighted choice mixed RNG", mixed);

    auto rival = plans.back();
    rival.owner = "earlier region mode";
    manager.install_additional("earlier region mode", std::span(&rival, 1));
    bool conflicted = false;
    try { manager.install_additional("regional weighted choice", plans); }
    catch (const std::runtime_error&) { conflicted = true; }
    require(conflicted && std::equal(plans[0].expected.begin(), plans[0].expected.end(), image + plans[0].rva) &&
            manager.remove("earlier region mode"), "A terrain conflict leaves the resource start unchanged");

    manager.install_additional("regional weighted choice", plans);
    expect(0, 0);
    table[1][0x70 / sizeof(int)] = 20;
    table[3][0x70 / sizeof(int)] = 3;
    expect(0, advanced);
    table[1][0x70 / sizeof(int)] = 1;
    table[3][0x70 / sizeof(int)] = 22;
    expect(2, advanced);
    table[3][0x70 / sizeof(int)] = -1;
    expect(2, advanced);
    nodes[1][0] = 0;
    expect(0, advanced);

    require(manager.recheck() == 0 && manager.remove("regional weighted choice") &&
            manager.remove("regional weighted choice mixed RNG"), "Restore both original region selection sites");
    expect(1, advanced);
    require(manager.remove("regional weighted choice fixture returns"), "Restore the regional choice fixture returns");
    native_regions = previous_regions;
}

std::uintptr_t fixture_map_style_copy;

__declspec(naked) const wchar_t* __cdecl copy_fixture_map_style(
    std::uint32_t, const void*, std::uint32_t, const void*) {
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 20h
        push ebx
        push edi
        mov ebx, [ebp + 0ch]
        mov edi, [ebp + 10h]
        lea ecx, [ebp - 20h]
        xor eax, eax
        mov [ecx], eax
        mov [ecx + 4], eax
        mov [ecx + 8], eax
        mov [ecx + 0ch], eax
        mov [ecx + 10h], eax
        push dword ptr [ebp + 14h]
        jmp dword ptr [fixture_map_style_copy]
    }
}

__declspec(naked) void finish_fixture_map_style_copy() {
    __asm {
        mov eax, [eax]
        pop edi
        pop ebx
        mov esp, ebp
        pop ebp
        ret
    }
}

std::uintptr_t fixture_population_summary_copy;

__declspec(naked) const wchar_t* copy_fixture_population_summary(const void*) {
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 24h
        push ebx
        push edi
        lea ecx, [ebp - 24h]
        xor eax, eax
        mov [ecx], eax
        mov [ecx + 4], eax
        mov [ecx + 8], eax
        mov [ecx + 0ch], eax
        mov [ecx + 10h], eax
        push dword ptr [ebp + 8]
        jmp dword ptr [fixture_population_summary_copy]
    }
}

void verify_category_labels(rf::HookManager& manager, std::uint8_t* image) {
    constexpr auto table_rva = 0xa7fc08u;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    relocate_fixture_operand(image, 0x61edd4, 0xcc2311);
    const auto hook = rf::XmlPathDispatch::category_label_plan();
    const auto continuation = hook.rva + hook.expected.size();
    fixture_map_style_copy = base + hook.rva;
    auto jump = rf::selection_call::bytes(base + continuation,
        reinterpret_cast<std::uintptr_t>(finish_fixture_map_style_copy));
    jump.front() = 0xe9;
    const rf::HookRequest tail{"native combo copy fixture return", static_cast<std::uint32_t>(continuation),
        {image + continuation, image + continuation + jump.size()}, rf::HookKind::bytes, nullptr, nullptr,
        {}, {}, std::move(jump)};
    const auto population_summary = rf::XmlPathDispatch::population_summary_label_plan();
    fixture_population_summary_copy = base + population_summary.rva;
    const std::array tails{tail, layout_probe(image, population_summary.rva +
        static_cast<unsigned>(population_summary.expected.size()), 5,
        reinterpret_cast<std::uintptr_t>(finish_fixture_map_style_copy))};
    manager.install_additional("category label fixture returns", tails);
    auto* const native_table = image + table_rva;
    auto& native_entries = *reinterpret_cast<void**>(native_table + 0x10);
    auto* const previous_entries = native_entries;
    auto* const population_table = image + 0xa80020u;
    auto& population_entries = *reinterpret_cast<void**>(population_table + 0x10);
    auto* const previous_population_entries = population_entries;
    const auto previous_population_count = *reinterpret_cast<unsigned*>(population_table + 4);
    const auto previous_game = *reinterpret_cast<void**>(image + 0x8061ec);
    std::array<std::byte, 0x32> game{};
    write(population_table, 4, 6u);
    write(image, 0x8061ec, game.data());

    using Construct = void* (__thiscall *)(void*, const wchar_t*);
    const auto construct = reinterpret_cast<Construct>(base + 0x61edd0);
    using NativeString = std::array<std::uint32_t, 5>;
    struct Category {
        NativeString name, key;
        NativeString extra;
        std::int32_t data{};
        std::array<std::byte, 0x58 - 3 * sizeof(NativeString) - sizeof(data)> rest;
    };
    static_assert(sizeof(Category) == 0x58 && offsetof(Category, data) == 0x3c);
    std::array<Category, 23> rows{};
    std::array<Category, 6> population{};
    native_entries = rows.data();
    population_entries = population.data();
    construct(population[0].name.data(), L"50");
    construct(population[0].key.data(), L"50 ");
    construct(population[2].name.data(), L"100");
    construct(population[2].key.data(), L"100");
    population[0].data = 50;
    population[2].data = 9999;
    construct(rows[16].name.data(), L"#ICON100New World");
    construct(rows[16].key.data(), L"New World");
    construct(rows[17].name.data(), L"Old World");
    construct(rows[17].key.data(), L"Old World");
    require(std::wstring_view(copy_fixture_map_style(23, native_table, 16, &rows[16])) == L"#ICON100New World",
            "The original native site copies the row text");
    {
        rf::XmlPathDispatch labels;
        unsigned reservations{};
        const auto install = [&] {
            ++reservations;
            manager.install_additional("map style labels fixture", std::span(&hook, 1));
            return RONMODBASE_HOOK_GROUP_OK;
        };
        RONModBaseMapStyleLabelConflictV1 conflict{};
        require(labels.claim_map_label("unavailable", 16, L"New World", L"Unavailable", nullptr, [] {
                    return RONMODBASE_HOOK_GROUP_CONFLICT;
                }) == RONMODBASE_HOOK_GROUP_CONFLICT &&
                labels.claim_map_label("first", 16, L"New World", L"#ICON100Custom - Whole World", nullptr, install) ==
                    RONMODBASE_HOOK_GROUP_OK &&
                labels.claim_map_label("second", 16, L"New World", L"Other", &conflict, install) ==
                    RONMODBASE_HOOK_GROUP_CONFLICT && std::string_view(conflict.owner) == "first" &&
                labels.claim_map_label("neighbor", 17, L"Expected Old World", L"Different style", nullptr, install) ==
                    RONMODBASE_HOOK_GROUP_OK && reservations == 1 && labels.fingerprint("first").empty(),
                "The first claimant wins per style, one adapter is reserved, and local labels are not fingerprinted");
        constexpr auto table = RONMODBASE_CATEGORY_LABEL_POPULATION;
        constexpr auto by_data = RONMODBASE_CATEGORY_LABEL_MATCH_DATA;
        const RONModBaseCategoryLabelV1 earlier{table, 2, nullptr, L"Earlier caption", by_data, 9999};
        const std::array pending{
            RONModBaseCategoryLabelV1{table, 0, nullptr, L"Unlimited", by_data, 9999},
            RONModBaseCategoryLabelV1{table, 2, nullptr, L"Unlimited", by_data, 9999},
        };
        RONModBaseCategoryLabelConflictV1 population_conflict{};
        require(labels.claim_category_labels("earlier", std::span(&earlier, 1), nullptr, install) ==
                    RONMODBASE_HOOK_GROUP_OK &&
                labels.claim_category_labels("batch", pending, &population_conflict, install) ==
                    RONMODBASE_HOOK_GROUP_CONFLICT &&
                population_conflict.candidate_index == 1 && std::string_view(population_conflict.owner) == "earlier" &&
                labels.claim_category_labels("population", std::span(pending).first(1), nullptr, install) ==
                    RONMODBASE_HOOK_GROUP_OK && reservations == 1 && labels.fingerprint("population").empty(),
                "Category claims preserve the first row owner and roll back the entire conflicting batch");
        labels.attach(base);
        manager.install_additional("population summary label fixture", std::span(&population_summary, 1));
        require(std::wstring_view(copy_fixture_population_summary(&population[0])) == L"50",
                "The summary must preserve a population caption with nonmatching live data");
        require(std::wstring_view(copy_fixture_map_style(6, population_table, 0, &population[0])) == L"50" &&
                std::wstring_view(copy_fixture_map_style(6, population_table, 2, &population[2])) == L"Earlier caption",
                "Only a population row with matching live rule data uses the local caption");
        population[0].data = 9999;
        require(std::wstring_view(copy_fixture_map_style(6, population_table, 0, &population[0])) == L"Unlimited" &&
                std::wstring_view(copy_fixture_map_style(5, population_table, 0, &population[0])) == L"50" &&
                std::wstring_view(reinterpret_cast<const wchar_t*>(population[0].key[0])) == L"50 " &&
                std::wstring_view(reinterpret_cast<const wchar_t*>(population[0].name[0])) == L"50" &&
                population[0].data == 9999, "The combo substitution preserves native names, keys and data");
        require(std::wstring_view(copy_fixture_map_style(23, native_table, 16, &rows[16])) ==
                    L"#ICON100Custom - Whole World" &&
                std::wstring_view(copy_fixture_map_style(23, native_table, 17, &rows[17])) == L"Old World" &&
                std::wstring_view(copy_fixture_map_style(22, native_table, 16, &rows[16])) == L"#ICON100New World" &&
                std::wstring_view(copy_fixture_map_style(23, rows.data(), 16, &rows[16])) == L"#ICON100New World" &&
                std::wstring_view(copy_fixture_map_style(23, native_table, 16, &rows[17])) == L"Old World" &&
                std::wstring_view(reinterpret_cast<const wchar_t*>(rows[16].name[0])) == L"#ICON100New World",
                "Only the matching native menu row changes, without editing the table or other callers");
        require(std::wstring_view(copy_fixture_population_summary(&population[0])) == L"Unlimited",
                "Native population summaries also use the accepted local caption");
        write(game.data(), 0x31, std::uint8_t{2});
        require(std::wstring_view(copy_fixture_population_summary(&population[2])) == L"Earlier caption" &&
                std::wstring_view(copy_fixture_population_summary(&population[0])) == L"50",
                "The summary must match the selected population index and the exact native String argument");
        write(population_table, 4, 5u);
        require(std::wstring_view(copy_fixture_population_summary(&population[2])) == L"100",
                "The summary needs the full native population table");
        write(population_table, 4, 6u);
        require(manager.remove("population summary label fixture") &&
                std::wstring_view(copy_fixture_population_summary(&population[2])) == L"100" &&
                std::wstring_view(copy_fixture_map_style(6, population_table, 2, &population[2])) == L"Earlier caption",
                "Removing the summary hook must preserve the separate combo-box service");
        require(manager.recheck() == 0 && manager.remove("map style labels fixture") &&
                std::wstring_view(copy_fixture_map_style(23, native_table, 16, &rows[16])) == L"#ICON100New World",
                "Removing the label hook restores the stock menu copy");
    }
    native_entries = previous_entries;
    population_entries = previous_population_entries;
    write(population_table, 4, previous_population_count);
    write(image, 0x8061ec, previous_game);
    require(manager.remove("category label fixture returns"), "Restore the native caption copy continuations");
    fixture_map_style_copy = 0;
    fixture_population_summary_copy = 0;
}

void verify_object_capacity_operands(rf::HookManager& manager, std::uint8_t* image) {
    using namespace rf::object_capacity;
    constexpr Layout large{15000, 3000}, maximum{31000, 1000}, more_buildings{15000, 17000};
    constexpr char group[] = "object capacity fixture", feature[] = "object_capacity_operands";
    const auto plan = operand_plan({}, large);
    require(plan.size() == 204 && !Layout{31000, 1001}.valid() && !Layout{1000, 1000}.valid(),
        "Generate the inherited layout and BHS validator within the signed object-ID limit");

    relocate_fixture_operand(image, 0x5e3315, 0xe3a390);
    relocate_fixture_operand(image, 0x5e3333, 0xc0618c);
    using ValidateBuilding = int(__fastcall*)(int, int);
    const auto validate = reinterpret_cast<ValidateBuilding>(image + 0x5e3300);
    constexpr auto leaders = 0xa3a390;
    constexpr auto last_leader = leaders + 7 * 0x6eec;
    constexpr auto object_ref = 0x80618c;
    std::uint32_t saved_leader{}, saved_last_leader{};
    const void* saved_objects{};
    std::memcpy(&saved_leader, image + leaders, sizeof(saved_leader));
    std::memcpy(&saved_last_leader, image + last_leader, sizeof(saved_last_leader));
    std::memcpy(&saved_objects, image + object_ref, sizeof(saved_objects));

    // The real BuildData virtual slot +0x10 returns SubObjectData::is_active.
    std::array<const void*, 5> build_vtable{};
    build_vtable[4] = image + 0x6cda0;
    struct BuildingFixture {
        const void* const* table;
        std::uint32_t unused;
        std::uint8_t flags;
    };
    static_assert(offsetof(BuildingFixture, flags) == 8);
    const BuildingFixture active{build_vtable.data(), 0, 1};
    const BuildingFixture inactive{build_vtable.data(), 0, 2};
    // Populate even the ranges that must be rejected to distinguish bounds from null checks.
    std::vector<const BuildingFixture*> slots(32001, &active);
    constexpr auto last_object_list = 0x14 + 7 * 0x1c;
    std::array<std::uint8_t, last_object_list + sizeof(void*)> object_lists{};
    write(object_lists.data(), 0x14, slots.data());
    write(object_lists.data(), last_object_list, slots.data());
    write(image, object_ref, object_lists.data());
    write(image, last_leader, std::uint32_t{3});

    const auto check_validator = [&](Layout layout) {
        const auto first = layout.units;
        const auto last = layout.total() - 1;
        slots[first + 1] = nullptr;
        slots[first + 2] = &inactive;
        write(image, leaders, std::uint32_t{3});
        require(validate(0, first - 1) == 0 && validate(0, first) == 1 && validate(0, first + 999) == 1 &&
                validate(0, first + 1000) == (layout.buildings > 1000) &&
                validate(0, last) == 1 && validate(0, last + 1) == 0 && validate(7, last) == 1,
            "The native BHS validator should admit exactly the active regular player's building partition");
        require(validate(0, first + 1) == 0 && validate(0, first + 2) == 0 &&
                validate(-1, first) == 0 && validate(8, first) == 0 &&
                validate(0, (std::numeric_limits<int>::min)()) == 0 &&
                validate(0, (std::numeric_limits<int>::max)()) == 0,
            "The native BHS validator should retain null, inactive, owner and unsigned index gates");
        for (const auto flags : {0u, 1u, 2u}) {
            write(image, leaders, flags);
            require(validate(0, first) == 0, "Both native Leader status bits are required");
        }
        slots[first + 1] = slots[first + 2] = &active;
    };
    check_validator({});

    const auto& late = plan.back();
    auto rival = late;
    rival.owner = "other_mod";
    rival.feature_id = "fixture_rival";
    manager.install_additional("other_mod", std::span(&rival, 1));
    bool conflicted = false;
    try { manager.install_additional(group, plan); }
    catch (const std::runtime_error&) { conflicted = true; }
    require(conflicted && !manager.has_group(group) &&
        std::memcmp(image + plan.front().rva, plan.front().expected.data(), plan.front().expected.size()) == 0,
        "An earlier reservation at the last operand prevents every write");
    require(manager.remove("other_mod"), "Restore the earlier reservation");

    // Change the new operand after preparation so activation has to undo prior writes.
    const auto building_bound = std::ranges::find(plan, 0x5e332bu, &rf::HookRequest::rva);
    require(building_bound != plan.end(), "The capacity plan must own the complete BHS upper bound instruction");
    auto* const width_byte = image + building_bound->rva + 1;
    const auto original_width_byte = *width_byte;
    const auto write_width_byte = [&](std::uint8_t value) {
        DWORD previous{}, discarded{};
        require(VirtualProtect(width_byte, 1, PAGE_EXECUTE_WRITECOPY, &previous),
            "Could not change the prepared BHS fixture byte");
        *width_byte = value;
        require(VirtualProtect(width_byte, 1, previous, &discarded) &&
                FlushInstructionCache(GetCurrentProcess(), width_byte, 1),
            "Could not publish the changed BHS fixture byte");
    };
    manager.prepare(group, plan);
    const auto foreign_byte = static_cast<std::uint8_t>(original_width_byte ^ 1);
    write_width_byte(foreign_byte);
    bool changed = false;
    try { manager.activate(); }
    catch (const std::runtime_error&) { changed = true; }
    const auto retained_foreign_byte = *width_byte;
    write_width_byte(original_width_byte);
    require(changed && retained_foreign_byte == foreign_byte && !manager.has_group(group),
        "Activation must refuse a changed BHS bound while retaining the other writer's byte");
    for (const auto& instruction : plan)
        require(std::equal(instruction.expected.begin(), instruction.expected.end(), image + instruction.rva),
            "Activation failure must restore the complete original capacity instruction set");
    check_validator({});

    manager.install_additional(group, plan);
    const auto check = [&](Layout layout) {
        const auto expected = operand_plan({}, layout);
        for (const auto& site : expected)
            require(std::memcmp(image + site.rva, site.replacement.data(), site.replacement.size()) == 0,
                "Every complete instruction must match the installed layout");
    };
    const auto read = [&](std::uint32_t rva) {
        std::int32_t value{};
        std::memcpy(&value, image + rva, sizeof(value));
        return value;
    };
    check(large);
    check_validator(large);
    require(read(0x25e12e) == 15000 && read(0x25ed2f) == 72000 && read(0x31f5a2) == -29999,
        "Cross-check native unit, byte-stride and signed command operands");
    require(manager.rewrite_byte_group(group, feature, operand_plan(large, maximum)), "Retarget to maximum unit IDs");
    check(maximum);
    check_validator(maximum);
    require(manager.rewrite_byte_group(group, feature, operand_plan(maximum, more_buildings)),
        "Change the unit/building partition even when the total stays constant");
    check(more_buildings);
    check_validator(more_buildings);
    require(read(0x5e3267) == 31999 && read(0x25e12e) == 15000 && manager.recheck() == 0,
        "Verify both the total and unit boundaries in the updated live group");
    require(manager.remove(group), "Restore the stock instruction group");
    check({});
    check_validator({});
    write(image, object_ref, saved_objects);
    write(image, leaders, saved_leader);
    write(image, last_leader, saved_last_leader);
}

__declspec(naked) void invoke_carrier_queue(void*, int, int, std::uintptr_t) {
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 0x10
        push ebx
        push edi
        mov ebx, [ebp+8]
        mov edi, [ebp+0xc]
        mov eax, [ebp+0x10]
        mov [ebp-0x10], eax
        jmp dword ptr [ebp+0x14]
    }
}

__declspec(naked) void finish_carrier_queue() {
    __asm {
        pop edi
        pop ebx
        mov esp, ebp
        pop ebp
        ret
    }
}

__declspec(naked) void __stdcall invoke_building_queue(const std::uintptr_t*) {
    __asm {
        // Model the queue caller's locals and the already established Build::finished frame.
        push ebp
        mov ebp, esp
        sub esp, 0x30
        mov eax, fs:[0]
        mov [ebp-0xc], eax
        mov dword ptr [ebp-0x20], 0
        push ebx
        push esi
        push edi
        mov edx, [ebp+8]
        mov ebx, [edx]
        mov esi, 1
        mov edi, [edx+4]
        push edi
        push dword ptr [edx+8]
        push ebp
        mov ebp, esp
        push ebx
        push esi
        push edi
        jmp dword ptr [edx+0xc]
    }
}

__declspec(naked) void count_building_training() {
    __asm {
        inc dword ptr [ecx+0x9c]
        xor eax, eax
        ret 4
    }
}

__declspec(naked) void count_building_unqueue() {
    __asm {
        cmp dword ptr [esp+4], 1
        jne unexpected_arguments
        cmp dword ptr [esp+8], 0
        jne unexpected_arguments
        inc dword ptr [ecx+0x98]
        ret 8
    unexpected_arguments:
        mov dword ptr [ecx+0x98], -1
        ret 8
    }
}

void verify_training_slot_queues(rf::HookManager& manager, std::uint8_t* image, std::byte* objects, int end) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto plans = rf::unit_slot_room::carrier_queue_plans();
    manager.install_additional("carrier room fixture", plans);
    const auto finish = reinterpret_cast<std::uintptr_t>(finish_carrier_queue);
    const std::array returns{layout_probe(image, 0x2112e1, 8, finish),
                             layout_probe(image, 0x2114c6, 7, finish)};
    manager.install_additional("carrier room fixture returns", returns);

    alignas(4) std::array<std::byte, 0xa2> carrier{};
    alignas(4) std::array<std::byte, 0x30c> definition{};
    alignas(4) std::array<std::byte, 0x14> types{};
    const std::array entries{definition.data()};
    write(types.data(), 4, static_cast<int>(entries.size()));
    write(types.data(), 0x10, entries.data());
    const auto prior_types = *reinterpret_cast<void**>(image + 0x8061fc);
    const auto prior_mark = *reinterpret_cast<int*>(objects + 0x15c);
    write(image, 0x8061fc, types.data());
    const auto check = [&](int mark, int members, int type) {
        write(objects, 0x15c, mark);
        write(definition.data(), 0x308, members);
        write(carrier.data(), 0xa0, std::int16_t{2});
        write(carrier.data(), 0x64, 120);
        invoke_carrier_queue(carrier.data(), type, 20, base + 0x2112d3);
        return std::pair{*reinterpret_cast<const std::int16_t*>(carrier.data() + 0xa0),
            *reinterpret_cast<const int*>(carrier.data() + 0x64)};
    };
    constexpr std::pair keep{std::int16_t{2}, 100}, consume{std::int16_t{1}, 0};
    require(check(end, 1, 0) == keep && check(end - 1, 2, 0) == keep,
            "The native slot retry must retain the queued aircraft and roll back exactly one training tick");
    require(check(end - 1, 1, 0) == consume && check(end - 2, 2, 0) == consume && check(end, 1, -1) == consume,
            "Admitted slots and unverified types must keep the original completion path");

    const auto building = rf::unit_slot_room::building_queue_plans();
    manager.install_additional("building room fixture", building);
    const auto train = layout_probe(image, 0x22f9b0, 5, reinterpret_cast<std::uintptr_t>(count_building_training));
    manager.install_additional("building training probe", std::span{&train, 1});

    alignas(4) std::array<std::byte, 0xa0> building_data{};
    std::array<std::uintptr_t, 0x1c8 / sizeof(void*) + 1> building_vtable{};
    building_vtable.back() = reinterpret_cast<std::uintptr_t>(count_building_unqueue);
    write(building_data.data(), 0, building_vtable.data());
    write(building_data.data(), 8, std::uint8_t{1});
    const auto building_result = [&](std::uintptr_t caller, int mark, int members, int type = 0) {
        write(objects, 0x15c, mark);
        write(definition.data(), 0x308, members);
        write(building_data.data(), 0x98, 0);
        write(building_data.data(), 0x9c, 0);
        const std::array args{reinterpret_cast<std::uintptr_t>(building_data.data()), static_cast<std::uintptr_t>(type),
                              base + caller, base + 0x228660};
        invoke_building_queue(args.data());
        return std::pair{*reinterpret_cast<const int*>(building_data.data() + 0x9c),
                         *reinterpret_cast<const int*>(building_data.data() + 0x98)};
    };
    constexpr std::pair waiting{0, 0}, trained{1, 1};
    for (const auto caller : {0x21ec1d, 0x21ed8f}) {
        require(building_result(caller, end, 1) == waiting &&
                building_result(caller, end - 1, 2) == waiting,
                "The installed hook must return through the native queue without training or removing the order");
        const std::array retry{reinterpret_cast<std::uintptr_t>(building_data.data()), std::uintptr_t{0},
                               base + caller, base + 0x228660};
        write(objects, 0x15c, end - 2);
        invoke_building_queue(retry.data());
        require(*reinterpret_cast<const int*>(building_data.data() + 0x9c) == 1 &&
                *reinterpret_cast<const int*>(building_data.data() + 0x98) == 1,
                "The same building must train and remove the waiting order when enough room becomes available");
        require(building_result(caller, end - 1, 1) == trained &&
                building_result(caller, end, 1, -1) == trained,
                "The queue must reach native training and removal for admitted or unverified inputs");
    }

    const auto keep_building = reinterpret_cast<void(*)(safetyhook::Context&)>(building.front().destination);
    const auto building_path = [&](std::uintptr_t caller, int mark, int members, int type = 0) {
        write(objects, 0x15c, mark);
        write(definition.data(), 0x308, members);
        std::array<std::uintptr_t, 3> frame{0, base + caller, static_cast<std::uintptr_t>(type)};
        safetyhook::Context ctx{};
        ctx.ebx = reinterpret_cast<std::uintptr_t>(carrier.data());
        ctx.ebp = reinterpret_cast<std::uintptr_t>(frame.data());
        ctx.eip = base + 0x228665;
        keep_building(ctx);
        return ctx.eip - base;
    };
    require(building_path(0x21ec1e, end, 1) == 0x228665,
            "An unverified caller must leave the building training call reachable");
    require(manager.remove("building training probe") && manager.remove("building room fixture"),
            "Restore the building training probe, hook and guards");

    write(objects, 0x15c, prior_mark);
    write(image, 0x8061fc, prior_types);
    require(manager.remove("carrier room fixture returns") && manager.remove("carrier room fixture"),
            "Restore both native carrier training paths");
}

void verify_unit_slot_room(rf::HookManager& manager, std::uint8_t* image) {
    constexpr int end = 2000;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    std::array<std::byte, 0x200> objects{}, blocked{}, reusable{}, unit_data{};
    std::vector<const void*> entries(end, blocked.data()), units(end, unit_data.data());
    entries[0] = reusable.data();
    write(blocked.data(), 8, std::uint8_t{1});
    write(reusable.data(), 0, base + 0x7417d0);
    write(reusable.data(), 0x8e, std::int16_t{-1});
    write(unit_data.data(), 0x8e, std::int16_t{1});
    relocate_fixture_operand(image, 0x7417e8, 0x41e0e0);
    write(objects.data(), 8, end);
    write(objects.data(), 0xc, end);
    write(objects.data(), 0x14, entries.data());
    write(objects.data(), 0x15c, end - 1);

    const auto old_objects = *reinterpret_cast<const std::uintptr_t*>(image + 0x80618c);
    const auto old_end = *reinterpret_cast<const int*>(image + 0x8ab300);
    std::array<std::byte, 0x1c> saved_units{};
    std::memcpy(saved_units.data(), image + 0x80aeb0, saved_units.size());
    write(image, 0x80618c, objects.data());
    write(image, 0x8ab300, end);
    write(image, 0x80aeb4, end);
    write(image, 0x80aeb8, end);
    write(image, 0x80aec0, units.data());

    const auto plans = rf::unit_slot_room::plans(base);
    manager.install_additional("unit slot room fixture", plans);
    require(!manager.overlapping(0x25e119, 6).empty(), "Reserve the shared native squad hook");
    const auto preflight = reinterpret_cast<void(*)(safetyhook::Context&)>(plans[0].destination);
    std::array<std::uintptr_t, 34> frame{};
    frame[1] = base + 0x22fa03;
    constexpr auto negative_index = std::numeric_limits<std::uint32_t>::max();
    const auto run = [&](std::uint32_t count, std::uint32_t forced = std::numeric_limits<std::uint32_t>::max()) {
        safetyhook::Context ctx{};
        ctx.eax = forced;
        ctx.ebp = reinterpret_cast<std::uintptr_t>(frame.data());
        ctx.ecx = count;
        ctx.edx = reinterpret_cast<std::uintptr_t>(objects.data());
        ctx.eip = base + 0x25e11f;
        preflight(ctx);
        if (ctx.eip == base + 0x25e68d) {
            require(ctx.ebx == negative_index, "Give the native epilogue a negative index in EBX");
            return true;
        }
        require(ctx.eip == base + 0x25e11f, "Keep the original continuation whenever the preflight permits it");
        return false;
    };
    require(run(2), "A subordinate found via the separate Units view cannot satisfy the squad allocation");
    write(unit_data.data(), 0x8e, std::int16_t{-1});
    require(!run(2) && run(3), "Count the reusable slot plus exactly one fresh unit slot");
    write(reusable.data(), 0x32, std::uint16_t{1});
    require(run(2) && !run(1) && !run(2, 4), "Skip held entries and preserve single or forced allocations");
    write(image, 0x80aeb4, end - 2);
    require(!run(2), "Keep the original path when the Units view cannot account for every existing slot");
    write(image, 0x80aeb4, end);
    frame[1] = base + 0x59ccf3;
    require(!run(2), "Preserve the unchecked editor caller");

    frame[1] = base + 0x192dc7;
    require(run(2), "A direct native cheat spawn can refuse a whole squad without indexing the result");
    relocate_fixture_operand(image, 0x61316, 0xc0618c);
    auto* const forwarded = frame.data() + 0x28 / sizeof(std::uintptr_t);
    auto* const setup = forwarded + 0x54 / sizeof(std::uintptr_t);
    frame[0] = reinterpret_cast<std::uintptr_t>(forwarded);
    frame[1] = base + 0x61331;
    forwarded[1] = base + 0x211407;
    require(run(2), "A forwarded aircraft-creation caller handles the negative unit index");
    forwarded[1] = base + 0x5e26f3;
    require(run(2), "BHS aircraft creation follows its native skip path when the squad cannot fit");
    forwarded[1] = base + 0x59ccf3;
    require(!run(2), "The shared thunk alone must not admit another caller");
    forwarded[0] = reinterpret_cast<std::uintptr_t>(setup);
    forwarded[1] = base + 0x1abf05;
    setup[1] = base + 0x1ab2fc;
    require(run(2), "The start placement path preserves the native negative branch across both forwarders");
    setup[1] = base + 0x3970f7;
    require(run(2) && !run(2, 4), "Conquest placement handles refusal without changing the forced-slot exception");
    setup[1] = base + 0x59ccf3;
    require(!run(2), "Reject an unverified caller beyond the setup forwarder");
    frame[0] = 0;
    require(!run(2), "Do not follow an unexpected forwarder frame");
    verify_training_slot_queues(manager, image, objects.data(), end);
    frame[1] = base + 0x22fa03;
    verify_unit_slot_notifications(manager, image, objects.data(), preflight);
    require(manager.remove("unit slot room fixture") &&
        std::memcmp(image + 0x25e119, plans[0].expected.data(), plans[0].expected.size()) == 0,
        "Restore the complete native squad hook span");
    write(image, 0x80618c, old_objects);
    write(image, 0x8ab300, old_end);
    std::memcpy(image + 0x80aeb0, saved_units.data(), saved_units.size());
}

void verify_ai_city_construction(rf::HookManager& manager, std::uint8_t* image) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    std::array<std::byte, 0x822> game{};
    std::array<std::byte, 0x138> world{};
    std::array<std::byte, 0x1c> cell{};
    std::array<std::byte, 0x200> objects{};
    std::array<std::byte, 0xdc> center{};
    std::array<std::byte, 0x80> city{};
    std::array<std::byte, 8> type{};
    std::array<std::byte, 0x30c> bomber{}, upgraded_bomber{};
    std::array<std::array<std::byte, 0xe4>, 3> army{};
    std::array<const void*, 3> army_data{};
    const std::array<int, 2> starts{0, 2000}, ends{2000, 3000};
    std::vector<const void*> entries(3000, center.data());
    std::array<const void*, 543> types{};
    const std::array<const void*, 2> cities{nullptr, city.data()};
    types[447] = type.data();
    types[304] = bomber.data();
    types[305] = upgraded_bomber.data();
    auto shared_types = types;

    auto* const leader = image + 0xa3a390;
    fixture_ai_build_leader = leader;
    fixture_ai_build_type = type.data();
    workforce_building = center.data();
    workforce_unit = army[0].data();
    workforce_calls = 0;
    fixture_ai_build_mark = objects.data() + 0x184;
    write(world.data(), 0, 1);
    write(world.data(), 4, 1);
    write(world.data(), 8, 1);
    write(world.data(), 0x134, cell.data());
    write(game.data(), 0x550, 2700);
    write(objects.data(), 8, 3000);
    write(objects.data(), 0xc, 3000);
    write(objects.data(), 0x14, entries.data());
    write(objects.data(), 0x15c, static_cast<int>(army.size()));
    write(objects.data(), 0x184, 2001);
    for (std::size_t slot = 0; slot < army.size(); ++slot) {
        auto* unit = army[slot].data();
        entries[slot] = army_data[slot] = unit;
        write(unit, 8, static_cast<std::uint8_t>(slot == 0));
        write(unit, 0xa, static_cast<std::int16_t>(slot));
        write(unit, 0x18, upgraded_bomber.data());
        write(unit, 0x30, static_cast<std::uint16_t>(10 + slot));
        write(unit, 0x32, static_cast<std::uint16_t>(slot == 2));
        write(unit, 0x82, std::int16_t{-1});
        write(unit, 0x8e, std::int16_t{-1});
    }
    std::array<std::byte, 0x1c> saved_unit_descriptor{};
    std::memcpy(saved_unit_descriptor.data(), image + 0x80aeb0, saved_unit_descriptor.size());
    write(image, 0x80aeb4, static_cast<int>(army.size()));
    write(image, 0x80aeb8, static_cast<int>(army.size()));
    write(image, 0x80aec0, army_data.data());
    write(objects.data(), 0x1f4, 1);
    write(center.data(), 0, base + 0x742174);
    write(center.data(), 8, std::uint8_t{0x25});
    write(center.data(), 0xa, std::int16_t{2000});
    write(center.data(), 0x10, std::uint32_t{0x63637});
    write(center.data(), 0x14, std::uint32_t{0x63637});
    write(center.data(), 0x30, std::uint16_t{200});
    write(center.data(), 0x18, type.data());
    write(center.data(), 0x72, std::int16_t{1});
    write(center.data(), 0x82, std::uint8_t{3});
    write(center.data(), 0x88, 8);
    write(city.data(), 4, std::uint16_t{1});
    write(city.data(), 6, std::int16_t{1});
    write(city.data(), 8, std::int16_t{2000});
    write(type.data(), 0, base + 0x742b94);
    write(type.data(), 4, 447);
    write(bomber.data(), 0, base + 0x741fd4);
    write(bomber.data(), 4, 304);
    write(upgraded_bomber.data(), 0, base + 0x741fd4);
    write(upgraded_bomber.data(), 4, 305);
    write(upgraded_bomber.data(), 0x2f0, 2);
    write(upgraded_bomber.data(), 0x308, 3);

    write(image, 0x806188, world.data());
    write(image, 0x80618c, objects.data());
    write(image, 0x806190, ends.data());
    write(image, 0x806198, starts.data());
    write(image, 0x8061e8, game.data());
    write(image, 0x8061ec, game.data());
    write(image, 0x8061f4, image + 0x80aa90);
    write(image, 0x8061fc, image + 0x80a264);
    std::array<std::byte, 0x1c> saved_build_types{}, saved_unit_types{};
    std::array<std::byte, 0x20> saved_types{};
    std::memcpy(saved_build_types.data(), image + 0x80aa90, saved_build_types.size());
    std::memcpy(saved_unit_types.data(), image + 0x80a264, saved_unit_types.size());
    std::memcpy(saved_types.data(), image + 0xa85dc8, saved_types.size());
    // Match the native Types::Types object and its nested PtrArray<Type> list.
    write(image, 0xa85dc8, image + 0x744660);
    write(image, 0xa85dcc, image + 0x743eec);
    for (const auto offset : {0x80aa90, 0x80a264, 0xa85dcc}) {
        write(image, offset + 4, static_cast<int>(types.size()));
        write(image, offset + 8, static_cast<int>(types.size()));
        write(image, offset + 0x10, offset == 0xa85dcc ? shared_types.data() : types.data());
    }
    write(image, 0x809964, 2);
    write(image, 0x809968, 2);
    write(image, 0x809970, cities.data());
    write(leader, 0, 1);
    write(leader, 8, 0);
    write(leader, 0x408, 2);
    write(leader, 0x79c, 256);
    write(leader, 0x7e4, 500);
    write(leader, 0x940, 150);
    write(leader, 0x9e0, 167);
    write(leader, 0x5a22 + 305 * 2, std::uint16_t{4});
    const auto old_first_building = *reinterpret_cast<const int*>(image + 0x8ab300);
    const auto old_end_building = *reinterpret_cast<const int*>(image + 0x8ab304);
    write(image, 0x8ab300, 2000);
    write(image, 0x8ab304, 3000);

    relocate_fixture_operand(image, 0x742174 + 0x11c, 0x62e740);
    relocate_fixture_operand(image, 0x742174 + 0x4c, 0x472350);
    relocate_fixture_operand(image, 0x742174 + 0xb8, 0x653790);
    relocate_fixture_operand(image, 0x23052d, 0xc0aec0);
    relocate_fixture_operand(image, 0x230551, 0xc0aec0);
    relocate_fixture_operand(image, 0x267574, 0xc061e8);
    relocate_fixture_operand(image, 0x220f46, 0xa892b6);
    relocate_fixture_operand(image, 0x741fd4 + 0x84, 0x667570);
    relocate_fixture_operand(image, 0x742b94 + 0x84, 0x667570);
    const std::array probes{
        layout_probe(image, 0x20888b, 7, reinterpret_cast<std::uintptr_t>(complete_workforce_query)),
        layout_probe(image, 0x2e33a9, 8, reinterpret_cast<std::uintptr_t>(complete_ai_available)),
        layout_probe(image, 0x267578, 6, reinterpret_cast<std::uintptr_t>(complete_ai_can_pay)),
        layout_probe(image, 0x2e140c, 7, reinterpret_cast<std::uintptr_t>(complete_ai_produce)),
        layout_probe(image, 0x2e30f8, 6, reinterpret_cast<std::uintptr_t>(complete_ai_graft)),
        layout_probe(image, 0x2e3149, 10, reinterpret_cast<std::uintptr_t>(complete_ai_upgrade)),
        layout_probe(image, 0x220f4a, 6, reinterpret_cast<std::uintptr_t>(complete_ai_queue)),
    };
    manager.install_additional("city construction probes", probes);
    rf::SimulationDispatch simulation;
    simulation.subscribe(check_ai_city_construction);
    RONModBaseGarrisonObjectV1 id{0, 2000, 200};
    require(rf::SimulationDispatch::produce_ai_city_building(&id, 1, 447) == RONMODBASE_AI_CITY_BUILDING_UNAVAILABLE,
        "Only admitted simulation frames may request construction");
    std::swap(shared_types[447], shared_types[305]);
    const auto reject_mismatched_types = [](void* context, std::int32_t) noexcept {
        const auto* center = static_cast<const RONModBaseGarrisonObjectV1*>(context);
        using Dispatch = rf::SimulationDispatch;
        RONModBaseAiUnitTrainingV1 training{};
        require(Dispatch::produce_ai_city_building(center, 1, 447) == RONMODBASE_AI_CITY_BUILDING_TYPE_UNAVAILABLE &&
                !fixture_ai_build_calls, "Reject a building whose type differs from the shared registry");
        require(Dispatch::read_ai_unit_training(0, 305, &training) == RONMODBASE_SIMULATION_UNITS_UNAVAILABLE &&
                training.type_index == -1, "Reject a unit whose type differs from the shared registry");
        require(Dispatch::queue_ai_unit_training(center, 305) == RONMODBASE_AI_UNIT_TRAINING_TYPE_UNAVAILABLE &&
                !fixture_ai_queue_calls, "An inconsistent unit type must not reach the native queue");
        return true;
    };
    write(game.data(), 0x558, 1);
    require(rf::SimulationDispatch::apply_command(base, rf::SimulationDispatch::command_world(base),
                reject_mismatched_types, &id), "Check mismatched type entries in an admitted simulation frame");
    write(game.data(), 0x558, 0);
    std::swap(shared_types[447], shared_types[305]);
    simulation.frame(base, game.data());
    require(fixture_ai_build_calls == 2, "Run both native construction outcomes");
    fixture_ai_training = true;
    fixture_ai_build_type = upgraded_bomber.data();
    rf::SimulationDispatch training;
    training.subscribe(check_ai_unit_training);
    training.frame(base, game.data());

    static int refused_budgets;
    refused_budgets = 0;
    rf::SimulationDispatch invalid_budget;
    invalid_budget.subscribe([](const RONModBaseSimulationFrameV1*) {
        RONModBasePlayerUnitBudgetV1 budget{};
        budget.free_slots = 1;
        if (rf::SimulationDispatch::read_player_unit_budget(0, &budget) == RONMODBASE_SIMULATION_UNITS_UNAVAILABLE &&
            budget.free_slots == 0) ++refused_budgets;
    });
    write(image, 0x80aeb4, static_cast<int>(army.size()) - 1);
    invalid_budget.frame(base, game.data());
    write(image, 0x80aeb4, static_cast<int>(army.size()));
    write(image, 0x8ab300, 2001);
    invalid_budget.frame(base, game.data());
    write(image, 0x8ab300, 2000);
    const std::array changed_loop{rf::HookRequest{"redirect squad follower loop", 0x25e3c4, {0x60},
        rf::HookKind::bytes, nullptr, nullptr, "unit_budget_fixture", "fixture", {0x61}}};
    manager.install_additional("unit budget fixture", changed_loop);
    invalid_budget.frame(base, game.data());
    require(manager.remove("unit budget fixture"), "Restore the squad follower loop");
    require(refused_budgets == 3, "Reject a truncated Units array, a mismatched cap, and a redirected follower loop");

    require(fixture_ai_queue_calls == 2 && *reinterpret_cast<const int*>(leader + 0x79c) == 768 &&
        manager.remove("city construction probes"), "Use the admitted native production paths and restore their code");
    write(image, 0x8ab300, old_first_building);
    write(image, 0x8ab304, old_end_building);
    std::memcpy(image + 0x80aeb0, saved_unit_descriptor.data(), saved_unit_descriptor.size());
    std::memcpy(image + 0x80aa90, saved_build_types.data(), saved_build_types.size());
    std::memcpy(image + 0x80a264, saved_unit_types.data(), saved_unit_types.size());
    std::memcpy(image + 0xa85dc8, saved_types.data(), saved_types.size());
    for (const auto offset : {0x806188, 0x80618c, 0x806190, 0x806198, 0x8061e8, 0x8061ec, 0x8061f4,
                              0x8061fc, 0x809970})
        write(image, offset, static_cast<void*>(nullptr));
    write(leader, 0, 0);
    write(leader, 0x408, 0);
}

int mountain_scope_result{};
int mountain_any_result{};
unsigned mountain_find_calls{};
int __fastcall fixture_find_mountain(void*, void*, int x, int y, int region, int* distance) {
    require(x == 384 && y == 384 && (region == 11 || region == -1), "Mountain probe passed bad arguments");
    ++mountain_find_calls;
    *distance = region < 0 ? 1152 : 768;
    return region < 0 ? mountain_any_result : mountain_scope_result;
}

int first_work_reason{};
unsigned first_work_attempts{};
unsigned construction_observations{};
RONModBaseConstructionDiagnosticV1 construction_observed{};
int __fastcall fixture_first_work(void*, void*, int x, int y, int owner, int slot, int* capacity) {
    require(x == 384 && y == 384 && owner == 1 && (slot == 2 || slot == -1) && !capacity,
            "The original site validator did not receive pristine arguments");
    ++first_work_attempts;
    return slot == -1 ? 0 : first_work_reason;
}
std::uint32_t __stdcall choose_diagnostic_retry(const RONModBaseConstructionCheckV1*) {
    return RONMODBASE_CONSTRUCTION_RETRY_GATHER;
}
void __stdcall observe_first_work(const RONModBaseConstructionDiagnosticV1* event, char*, std::uint32_t) {
    construction_observed = *event;
    ++construction_observations;
}

void verify_mountain_diagnostics(rf::HookManager& manager, std::uint8_t* image) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const std::array probes{
        layout_probe(image, 0x49cd30, 6, reinterpret_cast<std::uintptr_t>(fixture_find_mountain)),
        layout_probe(image, 0x236a50, 5, reinterpret_cast<std::uintptr_t>(fixture_first_work)),
        layout_probe(image, 0x24354e, 9, reinterpret_cast<std::uintptr_t>(finish_placement_check)),
    };
    manager.install_additional("mountain diagnostic probes", probes);
    const auto array_header = [](void* record, std::size_t offset, const auto& values) {
        write(record, offset + 4, static_cast<int>(values.size()));
        write(record, offset + 8, static_cast<int>(values.size()));
        write(record, offset + 0x10, values.data());
    };

    std::array<std::byte, 0x13c> world{};
    std::array<std::byte, 4 * 28> world_blocks{};
    std::array<std::uint16_t, 4 * 16> tile_flags{};
    write(world.data(), 0, 4);
    write(world.data(), 4, 1);
    write(world.data(), 0x18, 16);
    write(world.data(), 0x1c, 4);
    write(world.data(), 0x134, world_blocks.data());
    write(world.data(), 0x138, tile_flags.data());
    write(world_blocks.data(), 4, std::int16_t{11});
    write(world_blocks.data(), 0xf, std::int8_t{-1});
    write(world_blocks.data(), 28 + 0xf, std::int8_t{2});
    write(world_blocks.data(), 56 + 0x0, std::uint8_t{0x20});
    write(world_blocks.data(), 84 + 0xf, std::int8_t{1});
    for (int i = 0; i < 4; ++i) tile_flags[34 + i * 4] = 2;

    std::array<std::byte, 0x120> mountain{};
    std::array<std::byte, 0xc0> shape{};
    constexpr std::array mountain_vb{0, 0, 12};
    constexpr std::array shape_vb{0, 0, 0, 12};
    write(mountain.data(), 4, mountain_vb.data());
    write(shape.data(), 4, shape_vb.data());
    const std::array<std::uintptr_t, 1> shapes{reinterpret_cast<std::uintptr_t>(shape.data())};
    constexpr std::array anchor{0};
    constexpr std::array types{0};
    constexpr std::array dx{0, 1, 2, 3}, dy{0, 0, 0, 0};
    array_header(mountain.data() + 16, 0x4c, shapes);
    array_header(mountain.data() + 16, 0x68, anchor);
    array_header(mountain.data() + 16, 0x84, anchor);
    array_header(mountain.data() + 16, 0xbc, types);
    write(mountain.data() + 16, 0xa4, 1);
    array_header(shape.data() + 16, 0x74, dx);
    array_header(shape.data() + 16, 0x90, dy);

    std::array<std::byte, 3 * 0x6eec> leaders{};
    write(leaders.data(), 0x6eec + 8, 1);
    write(leaders.data(), 0x6eec + 0x74 + 8, 2);
    // Player 1 calls player 2 an ally, but the reverse relation is neutral.
    constexpr std::array mine_tiles{std::array{2, 2}, std::array{6, 2}};
    std::array<std::byte, 0x20> list{};
    array_header(list.data(), 0, mine_tiles);
    write(image, 0x8061d0, world.data());
    write(image, 0x8061cc, mountain.data());
    write(image, 0x8061e0, leaders.data());
    mountain_scope_result = 0;
    mountain_any_result = 0;
    const auto inspect = [&](const void* selected_list) {
        return rf::inspect_mountain_site(base, 384, 384, 1, selected_list);
    };
    const auto scope = inspect(list.data());
    require(scope.evidence == RONMODBASE_MOUNTAIN_SITE_SAME_REGION && scope.range_index == 0 &&
            scope.clear_rock_blocks == 3 && scope.rock_blocks == 4 && scope.territory_excluded == 1 &&
            scope.first_excluding_owner == 2 && scope.list_entries == 2 &&
            scope.matching_blocks == 1 && scope.list_excluded == 1 && scope.distance == 768,
            "Mountain diagnostic must match forest, territory and mine-list filters");
    write(leaders.data(), 2 * 0x6eec + 0x74 + 4, 2);
    const auto reciprocal = inspect(list.data());
    require(reciprocal.territory_excluded == 0 && reciprocal.matching_blocks == 2,
            "A reciprocal alliance should admit the matching mountain square");
    write(list.data(), 4, 0);
    require(inspect(list.data()).list_excluded == 3 && inspect(nullptr).list_entries == -1,
            "An empty list excludes all eligible squares while an absent list is unknown");
    mountain_scope_result = -1;
    require(inspect(list.data()).evidence == RONMODBASE_MOUNTAIN_SITE_OTHER_REGION,
            "A mountain in another region must be reported independently");
    mountain_any_result = -1;
    require(inspect(list.data()).evidence == RONMODBASE_MOUNTAIN_SITE_NO_RANGE,
            "No range must be distinguished from an unavailable snapshot");
    const auto find_calls = mountain_find_calls;
    write(world_blocks.data(), 4, std::int16_t{-1});
    require(inspect(nullptr).evidence == RONMODBASE_MOUNTAIN_SITE_UNAVAILABLE && mountain_find_calls == find_calls,
            "An invalid region must not be passed to the diagnostic lookup");

    rf::BuildingDispatch construction;
    const RONModBaseConstructionSubscriberV1 retry{sizeof(retry), choose_diagnostic_retry, nullptr};
    construction.subscribe_diagnostic(observe_first_work);
    construction.subscribe_check("test-retry", retry);
    construction.attach();
    const auto plan = construction.check_plan(base);
    manager.install_additional("first-work diagnostic", std::span(&plan, 1));

    std::array<std::byte, 8> build_type{};
    std::array<std::byte, 0x29c> console{};
    std::array<std::byte, 0x204> objects{};
    std::array<std::byte, 0xb8> foundation{};
    const std::array<void*, 3> slots{nullptr, nullptr, foundation.data()};
    write(objects.data(), 0x1f4, 1);
    array_header(objects.data(), 4 + 0x1c, slots);
    write(foundation.data(), 0, base + 0x742174);
    write(foundation.data(), 8, std::uint8_t{1});
    write(foundation.data(), 9, std::uint8_t{1});
    write(foundation.data(), 0x0a, std::int16_t{2});
    write(foundation.data(), 0x18, build_type.data());
    array_header(foundation.data(), 0x98, mine_tiles);
    write(build_type.data(), 4, 419);
    write(console.data(), 0x298, 1);
    write(image, 0x806210, console.data());
    write(image, 0x80618c, objects.data());
    write(world_blocks.data(), 4, std::int16_t{11});
    mountain_scope_result = 0;
    const int args[]{384, 384, 1, 2, 0};
    first_work_reason = 12;
    require(invoke_placement_check(image + 0x243549, build_type.data(), args, 5) == 0 &&
            first_work_attempts == 2 && construction_observations == 1 && construction_observed.local_player &&
            construction_observed.outcome.check.native_reason == 12 && construction_observed.outcome.retry_reason == 0 &&
            construction_observed.outcome.effective_reason == 0 && construction_observed.mountain.matching_blocks == 2,
            "Construction diagnostic must share the original site hook and see the policy result exactly once");
    first_work_reason = 0x2a;
    require(invoke_placement_check(image + 0x243549, build_type.data(), args, 5) == 0x2a &&
            construction_observations == 1, "The native special cases must not produce a false rejection report");
    write(world.data(), 0x20, static_cast<int>(tile_flags.size()));
    for (std::size_t n = 0; n < 3; ++n) {
        write(world_blocks.data(), 28 * n, std::uint8_t{0x20});
        tile_flags[34 + n * 4] = 0x483a;
    }
    write(world_blocks.data(), 84 + 4, std::int16_t{11});
    tile_flags[46] = 0x0038;
    constexpr std::array<std::uint8_t, 4> textures{0, 0, 0, 18};
    RONModBaseGeneratedMountainDiagnosticsV1 ranges{};
    write(shape.data() + 16, 0x94, 1);
    require(!rf::repair_generated_mountain_ranges(base, reinterpret_cast<std::uintptr_t>(world.data()), textures, ranges) &&
        tile_flags[34] == 0x483a, "An inconsistent mountain template must abort before any overgrowth is touched");
    write(shape.data() + 16, 0x94, 4);
    require(rf::repair_generated_mountain_ranges(base, reinterpret_cast<std::uintptr_t>(world.data()), textures, ranges) &&
        ranges.before[RONMODBASE_MOUNTAIN_TEXTURE_COUNT].forest_marked == 1 && ranges.after[18].usable == 1 &&
        ranges.cleared_forest_blocks == 3 && ranges.cleared_tree_tiles == 3 &&
        tile_flags[34] == 0x4802 && tile_flags[46] == 0x0038 &&
        world_blocks[0x13] == std::byte{1},
        "Clean overgrown mountain rock through the native setter, preserve blocking and classify the accessible range");
    require(rf::repair_generated_mountain_ranges(base, reinterpret_cast<std::uintptr_t>(world.data()), textures, ranges) &&
        ranges.before[18].usable == 1 && ranges.cleared_tree_tiles == 0 && ranges.cleared_forest_blocks == 0,
        "A repeated cleanup is idempotent");
    require(manager.remove("first-work diagnostic") && manager.remove("mountain diagnostic probes"),
            "Could not roll back the construction diagnostic fixture");
    for (const auto offset : {0x8061d0, 0x8061cc, 0x8061e0, 0x806210, 0x80618c})
        write(image, offset, static_cast<void*>(nullptr));
}

unsigned edge_canal_clears;
unsigned edge_canal_rebuilds;

void __fastcall count_edge_canal_clear(void*, void*) { ++edge_canal_clears; }
void __fastcall count_edge_canal_rebuild(void*, void*, int) { ++edge_canal_rebuilds; }

void verify_edge_canal_guard(rf::HookManager& manager, std::uint8_t* image) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    for (const auto operand : {0x28b364u, 0x28b3d2u, 0x28b525u, 0x28b64bu, 0x28b786u})
        relocate_fixture_operand(image, operand, 0xc06188);
    const auto plans = rf::world_generation::edge_canal_guard_plans(base);
    const std::array tails{
        rf::HookRequest{"Nile Delta fixture return", 0x296039, {0x8b,0x45,0xe8},
                        rf::HookKind::bytes, nullptr, nullptr, {}, {}, {0xc3,0x90,0x90}},
        rf::HookRequest{"Sea Power fixture return", 0x296616, {0xc7,0x45,0xfc,0xff,0xff,0xff,0xff},
                        rf::HookKind::bytes, nullptr, nullptr, {}, {}, {0xc3,0x90,0x90,0x90,0x90,0x90,0x90}},
        rf::HookRequest{"East Meets West fixture return", 0x296d14, {0x8b,0x45,0xe8},
                        rf::HookKind::bytes, nullptr, nullptr, {}, {}, {0xc3,0x90,0x90}},
        rf::HookRequest{"count native region clear", 0x28b874, {0xe8,0xe7,0x47,0xff,0xff},
                        rf::HookKind::bytes, nullptr, nullptr, {}, {},
                        rf::selection_call::bytes(base + 0x28b874, reinterpret_cast<std::uintptr_t>(count_edge_canal_clear))},
        rf::HookRequest{"count native region rebuild", 0x28b87a, {0xe8,0x71,0x37,0xff,0xff},
                        rf::HookKind::bytes, nullptr, nullptr, {}, {},
                        rf::selection_call::bytes(base + 0x28b87a, reinterpret_cast<std::uintptr_t>(count_edge_canal_rebuild))},
    };
    manager.install_additional("edge canal fixture tails", tails);
    auto& active_world = *reinterpret_cast<std::uintptr_t*>(image + 0x806188);
    const auto previous_world = active_world;
    constexpr int width = 100;
    std::array<std::uint32_t, 0x138 / sizeof(std::uint32_t)> world{};
    const auto live_world = reinterpret_cast<std::uintptr_t>(world.data());
    std::vector<std::array<std::byte, 28>> tiles(width * width);
    const auto tile_storage = reinterpret_cast<std::uintptr_t>(tiles.data());
    const auto reset = [&](int x, int y) {
        world[0] = x;
        world[1] = y;
        world[0x134 / 4] = tile_storage;
        active_world = live_world;
        edge_canal_clears = edge_canal_rebuilds = 0;
        for (auto& tile : tiles) tile.fill(std::byte{});
        for (const auto index : {width, 2 * width, 3 * width, width + 1, 3 * width + 1})
            tiles[index][2] = std::byte{2};
    };
    using Entry = void (__thiscall *)(void*);
    std::uint32_t map{};
    const auto call = [&](const rf::HookRequest& site) { reinterpret_cast<Entry>(image + site.rva)(&map); };
    reset(width, width);
    call(plans.front());
    require(tiles[2 * width + 1][2] == std::byte{2} && edge_canal_clears == 1 && edge_canal_rebuilds == 1,
            "The original generator call widens the canal and rebuilds regions");

    auto rival = plans.back();
    rival.owner = "earlier map mod";
    manager.install_additional("earlier map mod", std::span(&rival, 1));
    bool conflicted = false;
    try { manager.install_additional("edge canal guard fixture", plans); }
    catch (const std::runtime_error&) { conflicted = true; }
    require(conflicted && !manager.has_group("edge canal guard fixture") &&
            std::ranges::all_of(std::span(plans).first<2>(), [image](const auto& plan) {
                return std::equal(plan.expected.begin(), plan.expected.end(), image + plan.rva);
            }), "A conflict at the last generator leaves the other two calls unmodified");
    require(manager.remove("earlier map mod"), "Restore the edge canal conflict fixture");
    manager.install_additional("edge canal guard fixture", plans);

    for (const auto& site : plans) {
        reset(width, width);
        call(site);
        require(tiles[2 * width + 1][2] == std::byte{2} && edge_canal_clears == 1 && edge_canal_rebuilds == 1,
                "Each admitted stock generator call still performs the original terrain and region work");
        for (const auto& [x, y] : std::array{std::pair{101,101}, std::pair{495,495},
                std::pair{100,99}, std::pair{99,100}, std::pair{1,1}}) {
            reset(x, y);
            const auto prior = tiles;
            call(site);
            require(tiles == prior && !edge_canal_clears && !edge_canal_rebuilds,
                    "Ineligible world sizes must skip the whole native canal operation");
        }
        reset(width, width);
        world[0x134 / 4] = 0;
        call(site);
        active_world = 0;
        call(site);
        require(!edge_canal_clears && !edge_canal_rebuilds, "A world or its grid may be unavailable");
    }
    reset(width, width);
    require(manager.recheck() == 0 && manager.remove("edge canal guard fixture"),
            "Restore the original canal call sites");
    call(plans.back());
    require(tiles[2 * width + 1][2] == std::byte{2} && edge_canal_rebuilds == 1,
            "The original last call still edits and rebuilds its regions after rollback");
    active_world = previous_world;
    require(manager.remove("edge canal fixture tails"), "Restore the native test continuations");
}

__declspec(naked) int __cdecl invoke_map_size(const void*, const void*) {
    __asm {
        push edi
        push ebx
        mov edi, [esp + 10h]
        call dword ptr [esp + 0ch]
        pop ebx
        pop edi
        ret
    }
}

__declspec(naked) int __cdecl invoke_sized_world(const void*, void*, int, int) {
    __asm {
        mov eax, [esp + 4]
        mov ecx, [esp + 8]
        push dword ptr [esp + 10h]
        push dword ptr [esp + 10h]
        jmp eax
    }
}

__declspec(naked) int __cdecl invoke_world_buffer_store(const void*, void*, std::uintptr_t) {
    __asm {
        mov edx, [esp + 4]
        mov ecx, [esp + 8]
        mov eax, [esp + 0ch]
        push esi
        mov esi, ecx
        jmp edx
    }
}

unsigned sized_world_calls;
unsigned sized_world_closes;
const void* sized_world_buffer_store;
int __fastcall native_sized_world_probe(void* world, void*, std::uint16_t width, std::uint16_t height) {
    ++sized_world_calls;
    if (sized_world_buffer_store) return invoke_world_buffer_store(sized_world_buffer_store, world, 0);
    return width * 1000 + height;
}

void __fastcall sized_world_close_probe(void*, void*) { ++sized_world_closes; }

std::uintptr_t approved_map_size_game;
char approved_map_size_digest = 'a';

std::uint32_t __stdcall approve_map_size_network(std::uintptr_t game, char* output, std::uint32_t size) noexcept {
    if (game != approved_map_size_game || size != rf::multiplayer_fingerprint::simulation_digest_size) return 0;
    std::memset(output, approved_map_size_digest, size);
    return 1;
}

std::array<int, 2> map_selector_draws{};
unsigned map_selector_draw_count{};

int __fastcall map_selector_draw(void*, void*, int, int) {
    return map_selector_draws[std::min(map_selector_draw_count++, 1u)];
}

void verify_random_map_size_profiles(rf::HookManager& manager, std::uint8_t* image) {
    using namespace rf::map_size_profiles;
    constexpr std::array<std::pair<unsigned, unsigned>, 19> relocations{{
        {0x189cec, 0xc06188}, {0x1ac627, 0xc06188}, {0x1ac635, 0xc06188},
        {0x2a13aa, 0x6a150c}, {0x2a13af, 0xc061ec}, {0x2a13c2, 0xc06184}, {0x2a1402, 0xc06184},
        {0x2a1430, 0xc061ec}, {0x2a1442, 0xc06184}, {0x2a1472, 0xc06184}, {0x2a1497, 0xc061ec},
        {0x2a14b2, 0xc06184}, {0x2a14e2, 0xc06184}, {0x2a150c, 0x6a13ae}, {0x2a1510, 0x6a142f},
        {0x2a1514, 0x6a1496}, {0x2a1518, 0x6a13ae}, {0x2a151c, 0x6a142f}, {0x2a1520, 0x6a1496},
    }};
    for (const auto& [rva, preferred] : relocations) relocate_fixture_operand(image, rva, preferred);
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto guards = Dispatch::random_selector_plans(base);
    manager.install_additional("map size native random selector", guards);

    auto bytes = rf::selection_call::bytes(base + 0x639d70, reinterpret_cast<std::uintptr_t>(map_selector_draw));
    bytes[0] = 0xe9;
    const rf::HookRequest draw{"random selector fixture draw", 0x639d70, {0x55,0x8b,0xec,0x6a,0xff},
        rf::HookKind::bytes, nullptr, nullptr, {}, {}, std::move(bytes)};
    manager.install_additional("map size selector draw", std::span(&draw, 1));
    std::array<std::uint8_t, 0x824> game{};
    auto& native_game = *reinterpret_cast<std::uintptr_t*>(image + 0x8061ec);
    const auto last_game = std::exchange(native_game, reinterpret_cast<std::uintptr_t>(game.data()));
    const auto select = reinterpret_cast<int(__fastcall*)(int)>(image + 0x2a1340);
    for (unsigned style = 0; style < 6; ++style) {
        const int fallback = style % 3 == 2 ? 12 : 6;
        std::uint32_t possible{};
        for (auto team : {0, 2}) {
            game[0x24] = static_cast<std::uint8_t>(team);
            for (int candidate = 6; candidate < 23; ++candidate) {
                map_selector_draws = {candidate - 6, fallback - 6};
                map_selector_draw_count = 0;
                const auto selected = select(static_cast<int>(style));
                if (map_selector_draw_count == 1) {
                    require(selected == candidate, "The native selector keeps the first accepted result");
                    possible |= 1u << selected;
                } else {
                    require(map_selector_draw_count == 2 && selected == fallback,
                            "The native selector must retry a rejected candidate");
                }
            }
        }
        require(possible == RONModBaseMapSizeRandomCandidatesV1(style),
                "Random size coverage must include every native result across team modes");
    }
    native_game = last_game;
    require(manager.recheck() == 0 && manager.remove("map size selector draw") &&
            manager.remove("map size native random selector"), "Restore the stock random selector and RNG entry");

    constexpr Profile random_land{1, 2, 200, 0}, random_water{2, 2, 200, 0};
    unsigned reserves{};
    const auto reserve = [&](bool) {
        ++reserves;
        return std::uint32_t{RONMODBASE_HOOK_GROUP_OK};
    };
    Claims claims;
    require(claims.claim("owner", std::span(&random_land, 1), nullptr, reserve) == RONMODBASE_HOOK_GROUP_UNAVAILABLE &&
            claims.empty() && reserves == 0, "A random size without concrete candidates must not reserve hooks");
    std::vector<Profile> land{random_land};
    const auto land_mask = RONModBaseMapSizeRandomCandidatesV1(1);
    const auto water_mask = RONModBaseMapSizeRandomCandidatesV1(2);
    for (unsigned style = 6; style < 23; ++style) {
        if (land_mask & (1u << style)) land.push_back({style, 2, 200, 0});
    }
    require(claims.claim("owner", land, nullptr, reserve) == RONMODBASE_HOOK_GROUP_OK &&
            claims.profiles().size() == land.size() && reserves == 1,
            "A single reservation can contain a random profile and every same-slot concrete candidate");
    std::vector<Profile> water{random_water};
    for (unsigned style = 6; style < 23; ++style) {
        if (style != 16 && (water_mask & (1u << style))) water.push_back({style, 2, 200, 0});
    }
    require(claims.claim("owner", water, nullptr, reserve) == RONMODBASE_HOOK_GROUP_UNAVAILABLE &&
            reserves == 1 && claims.profiles().size() == land.size(),
            "A water random profile cannot omit Whole World");
    water.push_back({16, 2, 200, 199});
    require(claims.claim("owner", water, nullptr, reserve) == RONMODBASE_HOOK_GROUP_UNAVAILABLE && reserves == 1,
            "A concrete style with a smaller admitted effective axis cannot cover the random size");
    water.back().style_16_cap = 495;
    require(claims.claim("owner", water, nullptr, reserve) == RONMODBASE_HOOK_GROUP_OK &&
            claims.profiles().size() == land.size() + water.size() && reserves == 2,
            "The original Whole World profile completes coverage without scaling the random row");
}

void verify_map_size_profile_claims(const std::filesystem::path& exe) {
    using namespace rf::map_size_profiles;
    Claims claims;
    constexpr Profile first{14, 1, 150, 0}, second{16, 6, 495, 495};
    constexpr Profile rival{14, 1, 200, 0}, invalid{14, 2, 200, 100};
    const std::array originals{second, first};
    const std::array conflicting{Profile{14, 3, 70, 0}, rival};
    unsigned reservations{};
    const auto plan = [&](bool first_claim) { reservations += first_claim; return RONMODBASE_HOOK_GROUP_OK; };
    require(claims.claim("first", originals, nullptr, [](bool) { return RONMODBASE_HOOK_GROUP_CONFLICT; }) ==
                RONMODBASE_HOOK_GROUP_CONFLICT && claims.empty(),
            "A native overlap must leave no size claims published");
    require(claims.claim("first", originals, nullptr, plan) == RONMODBASE_HOOK_GROUP_OK &&
            claims.claim("same", std::span(&first, 1), nullptr, plan) == RONMODBASE_HOOK_GROUP_OK,
            "An identical later claim must share the original profile");
    RONModBaseMapSizeProfilesConflictV1 conflict{};
    require(claims.claim("rival", conflicting, &conflict, plan) == RONMODBASE_HOOK_GROUP_CONFLICT &&
            conflict.profile_index == 1 && std::string_view(conflict.owner) == "first" &&
            claims.claim("invalid", std::span(&invalid, 1), nullptr, plan) == RONMODBASE_HOOK_GROUP_REFUSED &&
            claims.profiles().size() == 2 && reservations == 1 && claims.fingerprint("rival").empty(),
            "Report the original owner without publishing any member of a rejected batch");
    require(claims.fingerprint("first") == "engine:map_size_profile=v1/14/1/150/0\n"
                                           "engine:map_size_profile=v1/16/6/495/495\n",
            "The required inventory must include both profiles in stable style/slot order");

    rf::XmlPathDispatch xml;
    const auto source = (std::filesystem::absolute(exe).parent_path() / L"Data/tilesets.xml").lexically_normal();
    const auto digest = rf::stable_file_sha256(source);
    auto path = RONModBaseXmlPathClaimV1{L"tilesets.xml", source.c_str(), digest.c_str()};
    constexpr Profile free{14, 6, 150, 0};
    RONModBaseMapSizeXmlConflictV1 bundle_conflict{};
    const auto with_xml = [&](Profile candidate, const std::function<std::uint32_t(bool)>& queue,
        rf::XmlPathDispatch::ExistingRoute reuse = rf::XmlPathDispatch::ExistingRoute::conflict) {
        return xml.claim("bundle", std::span(&path, 1), &bundle_conflict.paths, [&] {
            return claims.claim("bundle", std::span(&candidate, 1), &bundle_conflict.profiles, queue);
        }, false, reuse);
    };
    require(with_xml(rival, plan) == RONMODBASE_HOOK_GROUP_CONFLICT &&
            std::string_view(bundle_conflict.profiles.owner) == "first" && !xml.exact_source(source.native()),
            "A different registered size must release the staged XML route");
    require(with_xml(free, [](bool) { return RONMODBASE_HOOK_GROUP_CONFLICT; }) == RONMODBASE_HOOK_GROUP_CONFLICT &&
            !xml.exact_source(source.native()) && claims.profiles().size() == 2,
            "A native aggregate conflict must release the staged XML and size");
    const std::string bad_digest(64, '0');
    path.expected_sha256 = bad_digest.c_str();
    require(with_xml(free, plan) == RONMODBASE_HOOK_GROUP_REFUSED && claims.profiles().size() == 2,
            "Changed asset bytes must leave the size unclaimed");
    path.expected_sha256 = digest.c_str();
    require(with_xml(free, plan) == RONMODBASE_HOOK_GROUP_OK, "Accept the valid XML and free size together");
    require(xml.exact_source(source.native()) && !xml.fingerprint("bundle").empty(),
            "Publish the accepted XML as the exact normalized path");
    require(claims.profiles().size() == 3 && !claims.fingerprint("bundle").empty(),
            "Publish the accepted size in the same reservation");
    constexpr Profile another{13, 6, 140, 0};
    require(with_xml(another, plan) == RONMODBASE_HOOK_GROUP_CONFLICT &&
            std::string_view(bundle_conflict.paths.owner) == "bundle" && claims.profiles().size() == 3,
            "An exclusive XML claim must prevent publication of another map size");
    constexpr auto reuse = rf::XmlPathDispatch::ExistingRoute::same_pinned_source;
    const auto original_inventory = xml.fingerprint("bundle");
    require(with_xml(another, [](bool) { return RONMODBASE_HOOK_GROUP_REFUSED; }, reuse) ==
                RONMODBASE_HOOK_GROUP_REFUSED && claims.profiles().size() == 3 &&
            xml.fingerprint("bundle") == original_inventory,
            "A failed size reservation must preserve the previous pinned XML and publish no profile");
    path.expected_sha256 = nullptr;
    require(with_xml(another, plan, reuse) == RONMODBASE_HOOK_GROUP_CONFLICT &&
            std::string_view(bundle_conflict.paths.owner) == "bundle",
            "A reused XML input must name its exact digest");
    path.expected_sha256 = bad_digest.c_str();
    require(with_xml(another, plan, reuse) == RONMODBASE_HOOK_GROUP_CONFLICT && claims.profiles().size() == 3,
            "A size profile may not reuse a route with a mismatched digest");
    path.expected_sha256 = digest.c_str();
    const auto other_source = source.parent_path() / L"../mapstyles/default.xml";
    path.source_path = other_source.c_str();
    require(with_xml(another, plan, reuse) == RONMODBASE_HOOK_GROUP_CONFLICT &&
            std::string_view(bundle_conflict.paths.owner) == "bundle",
            "Equal declared digests may not change the pinned route's source");
    const auto alias = source.parent_path() / L"." / source.filename();
    path.source_path = alias.c_str();
    const std::array duplicated{path, path};
    require(xml.claim("follower", duplicated, nullptr, [] { return std::uint32_t{RONMODBASE_HOOK_GROUP_OK}; },
                       false, reuse) == RONMODBASE_HOOK_GROUP_REFUSED,
            "Duplicate aliases inside a request must still be rejected");
    require(xml.claim("follower", std::span(&path, 1), nullptr, [&] {
                return claims.claim("follower", std::span(&another, 1), nullptr, plan);
            }, false, reuse) == RONMODBASE_HOOK_GROUP_OK &&
            claims.profiles().size() == 4 && !claims.fingerprint("follower").empty() &&
            xml.fingerprint("follower").empty() && xml.fingerprint("bundle") == original_inventory &&
            xml.exact_source(source.native()),
            "Use the same pinned XML with a new profile and leave route ownership and fingerprints intact");

    constexpr Profile identical_source_elsewhere{13, 2, 200, 0};
    constexpr auto reuse_content = rf::XmlPathDispatch::ExistingRoute::same_content;
    path.source_path = other_source.c_str();
    path.expected_sha256 = bad_digest.c_str();
    require(with_xml(identical_source_elsewhere, plan, reuse_content) == RONMODBASE_HOOK_GROUP_CONFLICT &&
            claims.profiles().size() == 4 && std::string_view(bundle_conflict.paths.owner) == "bundle",
            "A content-aware profile must still reject an earlier route with a different digest");
    path.expected_sha256 = digest.c_str();
    require(xml.claim("content-follower", std::span(&path, 1), nullptr, [&] {
                return claims.claim("content-follower", std::span(&identical_source_elsewhere, 1), nullptr, plan);
            }, false, reuse_content) == RONMODBASE_HOOK_GROUP_OK &&
            claims.profiles().size() == 5 && !claims.fingerprint("content-follower").empty() &&
            xml.fingerprint("content-follower").empty() && xml.fingerprint("bundle") == original_inventory &&
            xml.resolve(path.logical_path, L"stock") == source.wstring() && !xml.exact_source(other_source.native()),
            "A size may reuse the earlier identical XML without opening the alternate path or taking its ownership");
}

void verify_map_size_profiles(rf::HookManager& manager, std::uint8_t* image) {
    using namespace rf::map_size_profiles;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto plans = Dispatch::plans(base);
    manager.validate(plans);
    const auto allocations = WorldAllocationScope::plans();
    manager.validate(allocations);
    relocate_fixture_operand(image, 0x18cdbc, 0xe7fca8);
    relocate_fixture_operand(image, 0x18cdc5, 0xc061ec);
    const std::array tails{
        rf::HookRequest{"computed map size fixture", 0x18ce0b, {0x85,0xf6,0x75,0x2e}, rf::HookKind::bytes,
                        nullptr, nullptr, {}, {}, {0x8b,0xc3,0xc3,0x90}},
        rf::HookRequest{"map size error fixture", 0x18c70e, {0xb8,0x01,0,0,0}, rf::HookKind::bytes,
                        nullptr, nullptr, {}, {}, {0x83,0xc8,0xff,0xc3,0x90}},
        rf::HookRequest{"world allocation success fixture", 0x2b7898, {0xff,0x76,0x14,0x6a,0,0x50}, rf::HookKind::bytes,
                        nullptr, nullptr, {}, {}, {0x5e,0x33,0xc0,0xc3,0x90,0x90}},
        rf::HookRequest{"world allocation error fixture", 0x2b7a96, {0xb8,1,0,0,0}, rf::HookKind::bytes,
                        nullptr, nullptr, {}, {}, {0x6a,1,0x58,0x5e,0xc3}},
        rf::HookRequest{"world allocation close fixture", 0x2b7b50, {0x55,0x8b,0xec,0x51,0x53}, rf::HookKind::bytes,
                        nullptr, nullptr, {}, {}, [&] {
                            auto bytes = rf::selection_call::bytes(base + 0x2b7b50,
                                reinterpret_cast<std::uintptr_t>(sized_world_close_probe));
                            bytes[0] = 0xe9;
                            return bytes;
                        }()},
        rf::HookRequest{"sized world result fixture", 0x18d001, {0x85,0xc0}, rf::HookKind::bytes,
                        nullptr, nullptr, {}, {}, {0xc3,0x90}},
        rf::HookRequest{"sized world init fixture", 0x2b76f0, {0x55,0x8b,0xec,0x6a,0xff}, rf::HookKind::bytes,
                        nullptr, nullptr, {}, {}, [&] {
                            auto bytes = rf::selection_call::bytes(base + 0x2b76f0,
                                reinterpret_cast<std::uintptr_t>(native_sized_world_probe));
                            bytes[0] = 0xe9;
                            return bytes;
                        }()},
    };
    manager.install_additional("map size fixture continuations", tails);
    manager.install_additional("map size fixture", std::span(plans).first<2>());
    manager.install_additional("world allocation fixture", std::span(allocations).first<8>());
    auto& game_pointer = *reinterpret_cast<const void**>(image + 0x8061ec);
    auto& world_pointer = *reinterpret_cast<void**>(image + 0x806188);
    auto& count = *reinterpret_cast<std::uint32_t*>(image + 0xa7fc9c);
    auto& entries = *reinterpret_cast<void**>(image + 0xa7fca8);
    auto& coordinate_begin = *reinterpret_cast<std::uintptr_t*>(image + 0x8ab3ac);
    auto& coordinate_center = *reinterpret_cast<std::uintptr_t*>(image + 0x8ae5fc);

    std::array<std::uint8_t, 0x824> game{};
    alignas(std::uintptr_t) std::array<std::uint8_t, 0x170> world{};
    struct Row { std::array<std::byte, 0x3c> prefix{}; int raw; std::array<std::byte, 0x18> tail{}; };
    static_assert(sizeof(Row) == 0x58);
    constexpr std::array stock{40,50,60,70,80,90,100};
    constexpr std::array raw{100u,150u,200u,70u,300u,400u,495u};
    constexpr std::array expanded{110,166,220,78,330,440,495};
    constexpr std::array halved{56,84,110,40,166,220,248};
    std::array<Row, slot_count> rows{};
    std::array<Profile, 2 * slot_count> wanted{};
    for (unsigned slot = 0; slot < slot_count; ++slot) {
        rows[slot].raw = stock[slot];
        wanted[slot] = {14, slot, raw[slot], 0};
        wanted[slot + slot_count] = {16, slot, raw[slot], 495};
    }
    const auto previous_game = std::exchange(game_pointer, static_cast<const void*>(game.data()));
    const auto previous_world = std::exchange(world_pointer, static_cast<void*>(&world));
    const auto previous_count = std::exchange(count, slot_count);
    const auto previous_entries = std::exchange(entries, static_cast<void*>(rows.data()));
    const auto previous_begin = std::exchange(coordinate_begin, base + 0x8ab3ac);
    const auto previous_center = std::exchange(coordinate_center, coordinate_begin + 49152 * sizeof(std::int32_t));
    const auto choose = [&] { return invoke_map_size(image + 0x18cdb4, game.data()); };
    const auto start = [&](int width, int height) {
        return invoke_sized_world(image + 0x18cffc, &world, width, height);
    };
    Dispatch dispatch;
    const std::array duplicates{wanted[0], wanted[0]};
    require(!dispatch.attach(base, duplicates) && dispatch.attach(base, wanted),
            "An ambiguous registration must leave the empty registry available for a valid group");
    for (unsigned slot = 0; slot < slot_count; ++slot) {
        game[0x26] = static_cast<std::uint8_t>(slot);
        game[0x25] = 14;
        game[0x821] = 0;
        require(choose() == stock[slot], "An unscoped native start keeps the ordinary map size");
        {
            FreshStartScope scope{game.data()};
            require(choose() == static_cast<int>(raw[slot]), "Each ordinary z38 profile has the original raw size");
        }
        game[0x25] = 16;
        {
            FreshStartScope scope{game.data()};
            require(choose() == expanded[slot], "Type 16 must round the scaled axis and clamp at 495");
            sized_world_calls = 0;
            require(start(expanded[slot], expanded[slot]) == expanded[slot] * 1001 && sized_world_calls == 1 &&
                    start(expanded[slot], expanded[slot] + 65536) == 1 && sized_world_calls == 1,
                    "The world initializer must admit the exact full-width arguments before native narrowing");
        }
        game[0x821] = 2;
        {
            FreshStartScope scope{game.data()};
            require(choose() == halved[slot], "The native half-world phase follows the Type 16 cap");
        }
    }
    game[0x821] = 0;
    game[0x25] = 15;
    {
        FreshStartScope scope{game.data()};
        require(choose() == 100, "An unrelated style must keep its native rule data");
    }
    game[0x25] = 16;
    game[0x820] = 0x10;
    {
        FreshStartScope scope{game.data()};
        require(choose() == 100, "A regenerated replay must not silently acquire a new size profile");
    }
    game[0x820] = 4;
    {
        FreshStartScope scope{game.data()};
        require(choose() == -1, "An unchecked network game must not create an alternate world layout");
        Dispatch::bind_network_simulation(approve_map_size_network);
        approved_map_size_game = reinterpret_cast<std::uintptr_t>(game.data());
        require(choose() == 495 && start(495, 495) == 495495,
                "The current network game's verified agreement must admit the matching world size");
        approved_map_size_digest = 'b';
        require(start(495, 495) == 1, "The world initializer must refuse another agreement with the same game pointer");
        approved_map_size_digest = 'a';
        approved_map_size_game = 0;
        require(start(495, 495) == 1 && choose() == -1, "An expired agreement must fail both start checks");
        Dispatch::bind_network_simulation(nullptr);
    }
    game[0x820] = 0;
    for (const auto& guard : std::span(allocations).first<8>()) {
        WorldAllocationScope allocation(base, world.data());
        safetyhook::Context context{};
        context.esi = reinterpret_cast<std::uintptr_t>(world.data());
        reinterpret_cast<void(*)(safetyhook::Context&)>(guard.destination)(context);
        require(allocation.failed() && context.eip == base + 0x2b7a96,
                "Each failed core allocation must reach the native error return");
    }
    {
        std::array<std::uint32_t, 0x228 / 4> borders{};
        auto& world_borders = *reinterpret_cast<std::uintptr_t*>(image + 0x80621c);
        const auto previous_borders = std::exchange(world_borders, reinterpret_cast<std::uintptr_t>(borders.data()));
        const unsigned width = 495;
        std::memcpy(world.data(), &width, sizeof(width));
        const auto check = reinterpret_cast<void(*)(safetyhook::Context&)>(allocations[9].destination);
        const auto verify = [&](std::uintptr_t observed, bool failure) {
            WorldAllocationScope allocation(base, world.data());
            safetyhook::Context context{};
            context.edi = observed;
            check(context);
            require(allocation.failed() == failure && context.eip == (failure ? base + 0x48353e : 0),
                    "A failed native border buffer must use the original error and String cleanup");
        };
        borders[0x20 / 4] = borders[0x24 / 4] = 496 * 496;
        verify(world_borders + sizeof(std::uintptr_t), false);
        require(borders[0x24 / 4] == 496 * 496, "The guard may only touch the native Borders object");
        verify(world_borders, true);
        require(!borders[0x20 / 4] && !borders[0x24 / 4], "Reset cached null border storage so a retry will allocate");
        borders[0x2c / 4] = reinterpret_cast<std::uintptr_t>(world.data());
        borders[0x20 / 4] = 496 * 496 - 1;
        verify(world_borders, true);
        ++borders[0x20 / 4];
        verify(world_borders, false);
        world_borders = previous_borders;
    }
    {
        WorldAllocationScope allocation(base, world.data());
        const auto address = reinterpret_cast<std::uintptr_t>(world.data());
        require(invoke_world_buffer_store(image + 0x2b7892, world.data(), address) == 0 &&
                *reinterpret_cast<std::uintptr_t*>(world.data() + 0x15c) == address && !allocation.failed(),
                "The mapped allocation guard must preserve the native store for a valid buffer");
    }
    {
        FreshStartScope scope{game.data()};
        require(choose() == 495, "The approved profile is restored in a fresh normal start");
        sized_world_buffer_store = image + 0x2b7892;
        sized_world_closes = 0;
        require(start(495, 495) == 1 && sized_world_closes == 1,
                "A mapped native failure must return the original error and close the partial world once");
        sized_world_buffer_store = nullptr;
        {
            FreshStartScope nested{nullptr};
            require(choose() == 100, "An ineligible nested initializer cannot inherit the outer profile");
        }
        coordinate_center = coordinate_begin + 495 * 48 * sizeof(std::int32_t);
        sized_world_calls = 0;
        require(start(495,495) == 1 && !sized_world_calls && choose() == -1,
                "If the last required coordinate index is missing, neither size selection nor world init may proceed");
    }
    game[0x26] = 7;
    require(choose() == -1, "An invalid native array index must go to the original error exit");
    game[0x26] = 6;
    count = 6;
    require(choose() == -1, "An incomplete rules table must be rejected before the array read");
    coordinate_center = previous_center;
    coordinate_begin = previous_begin;
    entries = previous_entries;
    count = previous_count;
    world_pointer = previous_world;
    game_pointer = previous_game;
    require(manager.recheck() == 0 && manager.remove("world allocation fixture") && manager.remove("map size fixture") &&
            manager.remove("map size fixture continuations"), "Restore the stock size and world initialization paths");
}

__declspec(naked) const wchar_t* __cdecl copy_closed_size_label(
    const void*, const void*, const void*, const void*) {
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 4ch
        push ebx
        mov eax, [ebp + 0ch]
        mov [ebp - 10h], eax
        mov ebx, [ebp + 10h]
        lea ecx, [ebp - 4ch]
        xor eax, eax
        mov [ecx], eax
        mov [ecx + 4], eax
        mov [ecx + 8], eax
        mov [ecx + 0ch], eax
        mov [ecx + 10h], eax
        push dword ptr [ebp + 14h]
        jmp dword ptr [ebp + 8]
    }
}

__declspec(naked) void finish_closed_size_label() {
    __asm {
        mov eax, [eax]
        pop ebx
        mov esp, ebp
        pop ebp
        ret
    }
}

__declspec(naked) const wchar_t* __cdecl copy_list_size_label(const void*, const void*, const void*) {
    __asm {
        push ebp
        mov ebp, esp
        push esi
        mov esi, [ebp + 0ch]
        mov edx, [ebp + 10h]
        push 3
        push 2
        push 1
        lea eax, [edx + 24h]
        push eax
        push dword ptr [edx + 18h]
        lea ecx, [esi + 28ch]
        jmp dword ptr [ebp + 8]
    }
}

__declspec(naked) void finish_list_size_label() {
    __asm {
        pop esi
        pop ebp
        ret
    }
}

const wchar_t* __fastcall get_size_label_from_add_item(void*, void*, unsigned, const wchar_t* const* native,
                                                       unsigned r, unsigned g, unsigned b) {
    return r == 1 && g == 2 && b == 3 ? *native : L"changed native color";
}

// Supply a Game::list_rules frame, including its caller, and run the real
// String assignment through the installed loading-screen mid-hook.
__declspec(naked) const wchar_t* __cdecl copy_loading_size_label(const void*, const void*, const void*) {
    __asm {
        push dword ptr [esp + 4]
        push ebp
        mov ebp, esp
        sub esp, 24h
        lea ecx, [ebp - 24h]
        xor eax, eax
        mov [ecx], eax
        mov [ecx + 4], eax
        mov [ecx + 8], eax
        mov [ecx + 0ch], eax
        mov [ecx + 10h], eax
        mov eax, [ebp + 14h]
        push eax
        jmp dword ptr [ebp + 10h]
    }
}

__declspec(naked) void finish_loading_size_label() {
    __asm {
        mov eax, [eax]
        mov esp, ebp
        pop ebp
        add esp, 4
        ret
    }
}

void verify_map_size_menu_labels(rf::HookManager& manager, std::uint8_t* image) {
    using namespace rf::map_size_profiles;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    relocate_fixture_operand(image, 0x61edd4, 0xcc2311);
    const auto plans = Dispatch::menu_plans();
    const auto jump = [&](const char* name, unsigned site, std::vector<std::uint8_t> expected, std::uintptr_t address) {
        auto bytes = rf::selection_call::bytes(base + site, address);
        const auto length = expected.size();
        bytes[0] = 0xe9;
        bytes.resize(length, 0x90);
        return rf::HookRequest{name, site, std::move(expected), rf::HookKind::bytes, nullptr, nullptr, {}, {}, std::move(bytes)};
    };
    const std::array tails{
        jump("loading size label fixture return", 0x1935fc, {0x6a,0,0x6a,0,0x6a,0},
             reinterpret_cast<std::uintptr_t>(finish_loading_size_label)),
        jump("closed size label fixture return", 0x1c4f8a, {0x8b,0x43,0x0c,0x83,0xf8,0x4b},
             reinterpret_cast<std::uintptr_t>(finish_closed_size_label)),
        jump("list size label fixture return", 0x127d40, {0x8b,0x86,0x80,0x02,0,0},
             reinterpret_cast<std::uintptr_t>(finish_list_size_label)),
        jump("list size label fixture observer", 0x1283f0, {0x55,0x8b,0xec,0x6a,0xff},
             reinterpret_cast<std::uintptr_t>(get_size_label_from_add_item)),
    };
    manager.install_additional("size label fixture continuations", tails);
    manager.install_additional("size label fixture", plans);
    const auto loading_plans = Dispatch::loading_label_plans();
    manager.install_additional("loading label fixture", loading_plans);
    std::array<std::uint32_t, (0x2a6c + 0x78) / 4> setup{};
    std::array<std::uint32_t, 0x56c / 4> styles{}, sizes{}, modes{}, another_combo{};
    std::array<std::uint8_t, 0x824> game{};
    std::array<std::uint32_t, 0x38 / 4> entry{};
    const auto address = [](const auto& data) { return reinterpret_cast<std::uintptr_t>(data.data()); };
    setup[0] = base + 0x73ab44;
    setup[0x2180 / 4] = address(styles);
    setup[0x2184 / 4] = address(sizes);
    setup[0x2194 / 4] = address(modes);
    styles[0x0c / 4] = 0x31;
    sizes[0x0c / 4] = another_combo[0x0c / 4] = 0x32;
    modes[0x0c / 4] = 0x36;
    sizes[0x74 / 4] = another_combo[0x74 / 4] = address(setup);
    sizes[0x568 / 4] = 6;
    entry[0x18 / 4] = 6;
    using Construct = void* (__thiscall *)(void*, const wchar_t*);
    reinterpret_cast<Construct>(base + 0x61edd0)(entry.data() + 0x24 / 4, L"Big Huge");
    auto& native_game = *reinterpret_cast<std::uintptr_t*>(image + 0x8061ec);
    const auto previous_game = std::exchange(native_game, address(game));
    Dispatch dispatch;
    constexpr std::array profiles{
        Profile{15, 6, 150, 0}, Profile{14, 1, 150, 0}, Profile{14, 0, 100, 0}, Profile{14, 3, 70, 0},
        Profile{14, 2, 200, 0}, Profile{14, 4, 300, 0}, Profile{14, 5, 400, 0}, Profile{14, 6, 495, 0}};
    Claims claims;
    require(claims.claim("owner", profiles, nullptr, [](bool) { return std::uint32_t{RONMODBASE_HOOK_GROUP_OK}; }) ==
            RONMODBASE_HOOK_GROUP_OK, "Register both distinct native size slots");
    const auto inventory = claims.fingerprint("owner");
    constexpr wchar_t released[] = L"Giant 150x150";
    RONModBaseMapSizeProfilesConflictV1 conflict{};
    require(claims.set_label("owner", 14, 1, L"bad\nline", nullptr) == RONMODBASE_HOOK_GROUP_REFUSED &&
            claims.set_label("owner", 15, 1, released, nullptr) == RONMODBASE_HOOK_GROUP_UNAVAILABLE &&
            claims.set_label("other", 14, 1, released, &conflict) == RONMODBASE_HOOK_GROUP_CONFLICT &&
            std::string_view(conflict.owner) == "owner", "A caption needs the corresponding profile owner");
    std::wstring original_caption = released;
    require(claims.set_label("owner", 14, 1, original_caption, nullptr) == RONMODBASE_HOOK_GROUP_OK &&
            claims.set_label("owner", 14, 1, released, nullptr) == RONMODBASE_HOOK_GROUP_OK &&
            claims.set_label("owner", 14, 1, L"Different", nullptr) == RONMODBASE_HOOK_GROUP_CONFLICT &&
            claims.fingerprint("owner") == inventory, "First caption is immutable and local to presentation");
    original_caption.assign(L"Changed caller storage");
    require(claims.set_label("owner", 14, 0, L"Big Huge 100x100", nullptr) == RONMODBASE_HOOK_GROUP_OK &&
            claims.set_label("owner", 14, 3, L"Standard 70x70", nullptr) == RONMODBASE_HOOK_GROUP_OK &&
            claims.set_label("owner", 14, 2, L"Giant 200x200", nullptr) == RONMODBASE_HOOK_GROUP_OK,
            "The z38 variants retain their original visible names");
    struct WideSize { unsigned slot; const wchar_t* full; const wchar_t* half; };
    constexpr WideSize wide_sizes[]{
        {4, L"Giant 300x300", L"150x150"}, {5, L"Giant 400x400", L"200x200"}, {6, L"Colossal 495x495", L"248x248"}};
    for (const auto& size : wide_sizes)
        require(claims.set_label("owner", 14, size.slot, size.full, nullptr) == RONMODBASE_HOOK_GROUP_OK,
                "Register each of the three widest z38 captions");
    require(dispatch.attach(base, profiles, true, true, claims.menu_labels()),
            "Attach copied profile labels to the mapped image");
    const auto closed = [&] {
        return std::wstring_view(copy_closed_size_label(image + 0x1c4f85, setup.data(), sizes.data(), entry.data() + 0x24 / 4));
    };
    const auto opened = [&] (const void* combo) {
        return std::wstring_view(copy_list_size_label(image + 0x127d3b, combo, entry.data()));
    };
    styles[0x568 / 4] = 15;
    require(closed() == L"150x150" && opened(sizes.data()) == L"150x150" &&
            opened(another_combo.data()) == L"Big Huge",
            "The closed field and the opened list must label only the owned size combo");
    auto* rules = setup.data() + 0x2a6c / 4;
    rules[0] = base + 0x740628;
    rules[0x74 / 4] = address(setup);
    std::array<std::uint32_t, 0x78 / 4> unrelated{};
    unrelated[0] = rules[0];
    unrelated[0x74 / 4] = address(setup);
    sizes[0x74 / 4] = address(unrelated);
    require(opened(sizes.data()) == L"Big Huge", "Do not follow an unrelated rules window");
    sizes[0x74 / 4] = another_combo[0x74 / 4] = reinterpret_cast<std::uintptr_t>(rules);
    require(opened(sizes.data()) == L"150x150" && opened(another_combo.data()) == L"Big Huge",
            "The embedded SetupWinRules must forward only the registered size combo");
    game[0x821] = 2;
    require(closed() == L"76x76" && opened(sizes.data()) == L"76x76", "The label must reflect a halved profile");
    game[0x821] = 0;
    styles[0x568 / 4] = 14;
    sizes[0x568 / 4] = entry[0x18 / 4] = 1;
    reinterpret_cast<Construct>(base + 0x61edd0)(entry.data() + 0x24 / 4, L"Arena");
    require(closed() == released && opened(sizes.data()) == released &&
            std::wstring_view(reinterpret_cast<const wchar_t*>(entry[0x24 / 4])) == L"Arena",
            "The original z38 caption replaces the rendered text without changing the native row");
    game[0x821] = 2;
    require(closed() == L"76x76" && opened(sizes.data()) == L"76x76",
            "A custom full-size caption must not hide halving");
    game[0x821] = 0;
    sizes[0x568 / 4] = entry[0x18 / 4] = 0;
    require(closed() == L"Big Huge 100x100" && opened(sizes.data()) == L"Big Huge 100x100",
            "Slot zero must keep the original z38 caption");
    game[0x821] = 2;
    require(closed() == L"50x50" && opened(sizes.data()) == L"50x50", "A halved Tiny map must show its actual axis");
    game[0x821] = 0;
    sizes[0x568 / 4] = entry[0x18 / 4] = 3;
    require(closed() == L"Standard 70x70" && opened(sizes.data()) == L"Standard 70x70",
            "Slot three keeps the unchanged raw axis with a z38 caption");
    game[0x821] = 2;
    require(closed() == L"36x36" && opened(sizes.data()) == L"36x36", "Half of Standard must round up to even");
    game[0x821] = 0;
    sizes[0x568 / 4] = entry[0x18 / 4] = 2;
    require(closed() == L"Giant 200x200" && opened(sizes.data()) == L"Giant 200x200",
            "Medium uses its original z38 caption on both UI paths");
    std::array<std::uint32_t, 7 * 0x58 / 4> rows{};
    auto* medium = rows.data() + 2 * 0x58 / 4;
    reinterpret_cast<Construct>(base + 0x61edd0)(medium, L"Small (2-3 players)");
    auto& native_rows = *reinterpret_cast<std::uintptr_t*>(image + 0xa7fca8);
    auto& native_count = *reinterpret_cast<unsigned*>(image + 0xa7fc9c);
    const auto previous_rows = std::exchange(native_rows, address(rows));
    const auto previous_count = std::exchange(native_count, 7u);
    const auto loading = [&](unsigned caller = 0x434222) {
        return std::wstring_view(copy_loading_size_label(image + caller, image + 0x1935f7, medium));
    };
    game[0x25] = 14;
    game[0x26] = 2;
    constexpr auto stock = L"Small (2-3 players)";
    require(loading() == L"Giant 200x200" && loading(0x3bf0a6) == stock,
            "Only the loading screen may replace the stock rule text");
    game[0x821] = 2;
    require(closed() == L"100x100" && opened(sizes.data()) == L"100x100" && loading() == L"100x100",
            "Half of Medium uses a 100-tile axis");
    game[0x821] = 0x10;
    require(loading() == stock, "Scenario loading must retain its stock category");
    game[0x821] = 0;
    game[0x820] = 0x10;
    require(loading() == stock, "Do not infer a replay size from the current profile");
    game[0x820] = 0;
    game[0x25] = 13;
    require(loading() == stock, "Unclaimed styles keep the stock loading label");
    game[0x25] = 14;
    game[0x26] = 1;
    require(loading() == stock && std::wstring_view(reinterpret_cast<const wchar_t*>(medium[0])) == stock,
            "A mismatched category pointer must be ignored and the original row must stay unchanged");
    native_rows = previous_rows;
    native_count = previous_count;
    for (const auto& size : wide_sizes) {
        sizes[0x568 / 4] = entry[0x18 / 4] = size.slot;
        game[0x821] = 0;
        require(closed() == size.full && opened(sizes.data()) == size.full, "Show the original wide-map caption");
        game[0x821] = 2;
        require(closed() == size.half && opened(sizes.data()) == size.half, "Show the effective half-world size");
    }
    game[0x821] = 0;
    sizes[0x568 / 4] = entry[0x18 / 4] = 6;
    reinterpret_cast<Construct>(base + 0x61edd0)(entry.data() + 0x24 / 4, L"Big Huge");
    styles[0x568 / 4] = 13;
    require(closed() == L"Big Huge" && opened(sizes.data()) == L"Big Huge",
            "Switching to an unregistered map style must restore the original label without rebuilding the combo");
    styles[0x568 / 4] = 14;
    modes[0x568 / 4] = 10;
    require(closed() == L"Big Huge" && opened(sizes.data()) == L"Big Huge", "Do not replace a scenario size");
    modes[0x568 / 4] = 0;
    sizes[0x568 / 4] = 7;
    entry[0x18 / 4] = 7;
    require(closed() == L"Big Huge" && opened(sizes.data()) == L"Big Huge" &&
            std::wstring_view(reinterpret_cast<const wchar_t*>(entry[0x24 / 4])) == L"Big Huge",
            "Another size and the persisted native entry must keep their original name");
    native_game = previous_game;
    require(manager.recheck() == 0 && manager.remove("loading label fixture") &&
            manager.remove("size label fixture") && manager.remove("size label fixture continuations"),
            "Restore all native size display calls");
}

void verify_world_publication(rf::HookManager& manager, std::uint8_t* image) {
    namespace layout = rf::world_layout;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    grow_check_site = base + 0x29d6c1;
    constexpr int width = 4;
    constexpr int height = 3;
    std::array<std::uint8_t, width * height * 28> tiles{};
    std::array<std::uint8_t, 0x138> world{};
    std::array<std::uint8_t, (width * height + 7) / 8> start_mask{};
    std::array<std::uint8_t, 0x14> regions{};
    std::array<std::uint8_t, 0x4400> table{};
    layout_world = world.data();
    layout_map = table.data();
    write(world.data(), 0, width);
    write(world.data(), 4, height);
    write(world.data(), 8, width * height);
    write(world.data(), 0x134, tiles.data());
    write(world.data(), 0xf4, start_mask.size());
    write(world.data(), 0xf8, start_mask.data());
    write(regions.data(), 4, 128);
    write(regions.data(), 0x10, table.data());
    write(image, 0x806188, world.data());
    write(image, 0x8061b8, regions.data());

    const std::array<layout::Position, 2> starts{{{1, 1}, {2, 1}}};
    const std::array<std::uint8_t, width * height> cells{0, 0, 0, 0, 0, 1, 2, 3, 0, 3, 2, 0};
    const layout::Layout candidate{width, height, starts, cells};
    layout_calls.clear();
    stock_grow_calls = 0;
    require(!layout::publish(base, layout_map, layout_world, candidate),
            "Native publication must wait for the checked placement bypass");

    const auto done = reinterpret_cast<std::uintptr_t>(finish_point_grow_check);
    const std::array probes{
        layout_probe(image, 0x29d000, 5, reinterpret_cast<std::uintptr_t>(original_grow_check)),
        layout_probe(image, 0x2b2de0, 5, reinterpret_cast<std::uintptr_t>(observe_layout_start)),
        layout_probe(image, 0x29d3f0, 5, reinterpret_cast<std::uintptr_t>(observe_layout_region)),
        layout_probe(image, 0x29d5a0, 5, reinterpret_cast<std::uintptr_t>(observe_layout_point)),
        layout_probe(image, 0x29d6ca, 6, done),
        layout_probe(image, 0x29d6dd, 6, done),
    };
    manager.install("world publisher probes", probes);
    const auto hooks = layout::plans(base);
    manager.install_additional("scoped world publication", hooks);
    auto invalid_cells = cells;
    invalid_cells.back() = 32;
    const std::array<layout::Position, 1> edge_start{{{0, 1}}};
    require(!layout::publish(base, layout_map, layout_world, {width, height, starts, invalid_cells}) &&
            !layout::publish(base, layout_map, layout_world, {width, height, edge_start, cells}) &&
            layout_calls.empty(), "Invalid input must be refused before the first native write");
    write(tiles.data(), 5 * 28 + 4, std::uint16_t{1});
    require(!layout::publish(base, layout_map, layout_world, candidate) && layout_calls.empty(),
            "An already assigned native tile must prevent partial publication");
    write(tiles.data(), 5 * 28 + 4, std::uint16_t{0});
    require(layout::publish(base, layout_map, layout_world, candidate), "The valid plan did not publish");
    const std::vector<LayoutCall> expected{{'s', 0, 1, 1}, {'r', 1, 1, 1}, {'s', 0, 2, 1}, {'r', 2, 2, 1},
        {'p', 1, 1, 1}, {'p', 2, 2, 1}, {'r', 3, 3, 1}, {'p', 3, 3, 1}, {'p', 3, 1, 2}, {'p', 2, 2, 2}};
    require(layout_calls == expected && stock_grow_calls == 1,
            "Native publication must create player regions, then place tiles in row-major order");
    require(table[0x88] == 12 && table[0x88 + 4] == 12 && table[0x88 + 8] == 2 &&
            table[3 * 0x88] == 6 && table[3 * 0x88 + 4] == 6 && table[3 * 0x88 + 8] == 0,
            "Starting and neutral regions have different native modifiers");
    require(invoke_point_grow_check(layout_map, nullptr, 1, 1, 1) == 0 && stock_grow_calls == 2,
            "The normal native placement check must resume after publishing");
    require(manager.remove("scoped world publication") && manager.remove("world publisher probes"),
            "World publication fixture rollback failed");
    write(image, 0x806188, static_cast<void*>(nullptr));
    write(image, 0x8061b8, static_cast<void*>(nullptr));
}

std::uintptr_t generation_entry, make_probe_target, fill_terrain_entry, fix_terrain_entry, forest_stage_site;
std::uint8_t* fixture_forest_tiles;
std::uint16_t* fixture_path_grid;
std::uintptr_t before_region_rebuild, forest_block_site, native_block_setter;
std::vector<RONModBaseGeneratedOilChangeV1> oil_mutations;
bool refuse_oil_batch;
unsigned fixture_region_rebuilds;
unsigned fixture_forest_calls;
int fixture_forest_argument;
bool accept_generator_plan;
bool observe_generator_scope;

__declspec(naked) int invoke_continents_fixture(void*, void*, int) {
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 0x70
        push ebx
        push esi
        mov eax, [ebp + 8]
        mov [ebp - 0x1c], eax
        mov esi, [ebp + 12]
        mov ebx, [ebp + 16]
        jmp dword ptr [generation_entry]
    }
}

__declspec(naked) void finish_generated_continents() {
    __asm {
        mov eax, 1
        pop esi
        pop ebx
        mov esp, ebp
        pop ebp
        ret
    }
}

__declspec(naked) void finish_stock_continents() {
    __asm {
        add esp, 8
        xor eax, eax
        pop esi
        pop ebx
        mov esp, ebp
        pop ebp
        ret
    }
}

__declspec(naked) void yield_to_make_probe() {
    __asm {
        mov esp, ebp
        pop ebp
        jmp dword ptr [make_probe_target]
    }
}

__declspec(naked) void __fastcall invoke_ground_stage(void*, void*, std::uintptr_t) {
    __asm {
        pop eax
        pop edx
        push eax
        jmp edx
    }
}

__declspec(naked) void finish_ground_stage() { __asm ret }

__declspec(naked) void __fastcall invoke_forest_stage(void*, void*, std::uintptr_t, int) {
    __asm {
        pop eax
        pop edx
        xchg eax, [esp]
        push eax
        jmp edx
    }
}

void __fastcall inspect_forest_stage(void* groups, void*, int argument) {
    require(groups == layout_map, "The native forest call must receive the original TerrainGroups pointer");
    ++fixture_forest_calls;
    fixture_forest_argument = argument;
}

__declspec(naked) void __fastcall invoke_forest_block(void*, void*, std::uintptr_t, int*, int*, int) {
    __asm {
        pop eax
        pop edx
        push eax
        push dword ptr [esp+12]
        push dword ptr [esp+12]
        push dword ptr [esp+12]
        jmp edx
    }
}

__declspec(naked) void finish_forest_block() { __asm ret 12 }

void inspect_region_rebuild() {
    ++fixture_region_rebuilds;
    require(!(fixture_path_grid[4 * 16 + 4] & 0x4038),
            "Region rebuild must receive the cleared hidden-tree cell");
}

void __fastcall inspect_oil_writer(void* world, void*, const int* x, const int* y, int present) {
    require(world == layout_world && x && y && *x >= 0 && *x < 4 && *y >= 0 && *y < 3,
            "The native oil writer must receive validated world coordinates");
    const auto index = static_cast<std::uint32_t>(*y * 4 + *x);
    oil_mutations.push_back({index, static_cast<std::uint32_t>(present)});
    auto& flags = fixture_forest_tiles[index * 28 + 1];
    if (present) flags |= 8;
    else flags &= static_cast<std::uint8_t>(~8);
}

std::uint32_t __stdcall provide_oil_fixture(void*, const RONModBaseGeneratedOilContextV1* event,
                                           RONModBaseGeneratedOilChangeV1* changes, std::uint32_t capacity) {
    require(event->width == 4 && event->height == 3 && event->cell_count == 12 && capacity == 12 &&
            event->start_count == 2 && event->starts[1].x == 2 && event->starts[1].y == 1 &&
            event->cells[6].subtype == 8 && (event->cells[6].flags & RONMODBASE_GENERATED_OIL_PRESENT) &&
            !(event->cells[0].flags & RONMODBASE_GENERATED_OIL_LAND),
            "An oil policy must see accepted biomes and starts, native oil, and water");
    changes[0] = {6, 0};
    changes[1] = {refuse_oil_batch ? 0u : 2u, 1};
    return 2;
}

void __fastcall inspect_generation_scope(void* map, void*, int players, int style, int mode) {
    const auto world = reinterpret_cast<std::uintptr_t>(layout_world);
    require(map == layout_map && players == 2 && style == 16 && mode == 7, "Map::make parameters were changed");
    require(rf::world_generation::planned_ground(world, 1, 1) == -1, "A new generation inherited an old layout");
    require(invoke_continents_fixture(map, layout_world, players) == static_cast<int>(accept_generator_plan),
            "The generator did not take the expected native continuation");
    if (accept_generator_plan) {
        require(rf::world_generation::planned_ground(world, 1, 1) == 7 &&
                rf::world_generation::planned_ground(world, -1, 1) == -1,
                "The approved ground must be available only within the generation bounds");
        invoke_ground_stage(nullptr, nullptr, fill_terrain_entry);
        fixture_forest_tiles[0] = 0xa5;
        fixture_forest_tiles[5 * 28] = 0xa5;
        fixture_forest_tiles[6 * 28] = 0xa5;
        const auto before = fixture_forest_calls;
        invoke_forest_stage(layout_map, nullptr, forest_stage_site, 123);
        require(fixture_forest_calls == before + 1 && fixture_forest_argument == 123 &&
                fixture_forest_tiles[0] == 0xa5 && fixture_forest_tiles[5 * 28] == 0x85 &&
                fixture_forest_tiles[6 * 28] == 0xa5,
                "The filter must affect only planned land in a requested biome and call native once");
        std::fill_n(fixture_path_grid, 16 * 12, std::uint16_t{});
        auto& hidden_tree = fixture_path_grid[4 * 16 + 4];
        auto& cliff = fixture_path_grid[4 * 16 + 6];
        auto& mountain = fixture_path_grid[4 * 16 + 7];
        auto& building = fixture_path_grid[5 * 16 + 7];
        auto& reserved1 = fixture_path_grid[6 * 16 + 7];
        auto& reserved2 = fixture_path_grid[7 * 16 + 7];
        auto& bare_block = fixture_path_grid[7 * 16 + 4];
        auto& visible = fixture_path_grid[4 * 16 + 8];
        auto& water = fixture_path_grid[0];
        hidden_tree = visible = water = 0x4038;
        cliff = 0x4039;
        mountain = 0x403a;
        building = 0x403b;
        reserved1 = 0x4078;
        reserved2 = 0x40b8;
        bare_block = 0x4000;
        fixture_forest_tiles[5 * 28 + 0x11] = 7;
        fixture_forest_tiles[5 * 28 + 0x13] = 0;

        int x = 5, y = 5;
        auto& orphan = fixture_path_grid[y * 16 + x];
        auto& replaced_block = fixture_path_grid[y * 16 + x + 1];
        invoke_forest_block(layout_world, nullptr, forest_block_site, &x, &y, 1);
        ++x;
        invoke_forest_block(layout_world, nullptr, forest_block_site, &x, &y, 1);
        using SetBlock = void(__thiscall*)(void*, int*, int*, int);
        reinterpret_cast<SetBlock>(native_block_setter)(layout_world, &x, &y, 1);
        x = 4;
        y = 7;
        invoke_forest_block(layout_world, nullptr, forest_block_site, &x, &y, 1);
        require((orphan & 0x4000) && (replaced_block & 0x4000), "Native forest placement must set both blocks");

        fixture_forest_tiles[6 * 28 + 1] = 8;
        fixture_forest_tiles[2 * 28 + 1] = 0;
        oil_mutations.clear();
        invoke_ground_stage(nullptr, nullptr, fix_terrain_entry);
        if (refuse_oil_batch) {
            require(oil_mutations.empty() && fixture_forest_tiles[6 * 28 + 1] == 8,
                    "An invalid oil change must refuse the entire batch before touching native oil");
        } else {
            require(oil_mutations.size() == 2 && oil_mutations[0].cell == 6 && oil_mutations[0].present == 0 &&
                    oil_mutations[1].cell == 2 && oil_mutations[1].present == 1 &&
                    !fixture_forest_tiles[6 * 28 + 1] && fixture_forest_tiles[2 * 28 + 1] == 8,
                    "Oil changes must reach the native writer in policy order");
        }
        refuse_oil_batch = !refuse_oil_batch;
        require(!(hidden_tree & 0x4038) && (cliff & 0x40ff) == 0x4001 &&
                (mountain & 0x40ff) == 0x4002 && (building & 0x40ff) == 0x4003 &&
                (reserved1 & 0x40ff) == 0x4040 && (reserved2 & 0x40ff) == 0x4080 &&
                (bare_block & 0x40ff) == 0x4000 && (visible & 0x40ff) == 0x4038 &&
                (water & 0x40ff) == 0x4038 && !(orphan & 0x4000) && (replaced_block & 0x4000) &&
                fixture_forest_tiles[5 * 28 + 0x11] == 7 && fixture_forest_tiles[5 * 28 + 0x13] == 6,
                "The native setters must clear only tree markers and their own blocking, with counters updated");

        hidden_tree = 0x4038;
        ++fixture_forest_tiles[5 * 28 + 0x11];
        const auto rebuilds = fixture_region_rebuilds;
        invoke_ground_stage(nullptr, nullptr, before_region_rebuild);
        require(fixture_region_rebuilds == rebuilds + 1 && fixture_forest_tiles[5 * 28 + 0x11] == 7,
                "Late cleanup must run immediately before exactly one original region rebuild");
    }
    observe_generator_scope = true;
}

std::uint8_t* fixture_land_subtype;
void __fastcall fill_terrain_probe(void*, void*) { *fixture_land_subtype = 1; }
void __fastcall fix_terrain_probe(void*, void*) {
    require(*fixture_land_subtype == 7, "Transition fixes must receive the generated fertile texture");
    *fixture_land_subtype = 4;
}

std::uint32_t __stdcall provide_world_fixture(void* draw, const RONModBaseWorldGenerationContextV1* context,
                                             const RONModBaseWorldGenerationOutputV1* output) {
    require(context->width == 4 && context->height == 3 && context->players == 2 && context->fertile_count == 23 &&
            std::wstring_view(context->tileset, context->tileset_length) == L"World" && output->cells == 12,
            "The producer must receive the current dimensions, players, and named tileset");
    *static_cast<std::uint32_t*>(draw) = context->random_draw;
    if (!accept_generator_plan) return 0;
    std::ranges::fill(std::span(output->regions, output->cells), std::uint8_t{0});
    for (std::uint32_t cell = 0; cell < output->cells; ++cell)
        output->fertile_textures[cell] = static_cast<std::uint8_t>(cell + 2);
    output->regions[5] = 1;
    output->regions[6] = 2;
    output->starts[0] = {1, 1};
    output->starts[1] = {2, 1};
    return 1;
}

__declspec(naked) int invoke_coast_ground(std::uintptr_t, const void*, int, int) {
    __asm {
        push edi
        push esi
        mov eax, [esp+16]
        mov edi, [esp+20]
        mov esi, [esp+24]
        jmp dword ptr [esp+12]
    }
}

__declspec(naked) void finish_coast_edx() {
    __asm {
        mov eax, edx
        pop esi
        pop edi
        ret
    }
}

__declspec(naked) void finish_coast_eax() {
    __asm {
        pop esi
        pop edi
        ret
    }
}

std::uintptr_t river_ground_site;

__declspec(naked) int invoke_river_ground(int, int, int, int, int, int, int, int) {
    __asm {
        push ebp
        mov ebp, esp
        push ebx
        sub esp, 0x18
        mov eax, [ebp+0x14]
        mov [esp+0x14], eax
        mov eax, [ebp+0x18]
        mov [esp+0x10], eax
        mov eax, [ebp+0x1c]
        mov [esp+0x0c], eax
        mov edx, [ebp+0x20]
        mov ebx, [ebp+0x24]
        jmp dword ptr [river_ground_site]
    }
}

__declspec(naked) void finish_river_ground() {
    __asm {
        sete cl
        movzx ecx, cl
        shl ecx, 8
        lea eax, [ecx+ebx]
        add esp, 0x18
        pop ebx
        pop ebp
        ret
    }
}

__declspec(naked) void finish_world_wipe() {
    __asm {
        pop ebx
        mov esp, ebp
        pop ebp
        ret
    }
}

__declspec(naked) void finish_world_init() {
    __asm {
        mov esp, ebp
        pop ebp
        xor eax, eax
        ret 8
    }
}

std::array<int, 6> spot_land_args{};
void* spot_land_terrain{};
unsigned spot_land_calls{};
unsigned spot_land_continuations{};

void __fastcall inspect_spot_land(void* terrain, void*, int x, int y, int category, int subtype, int first, int second) {
    ++spot_land_calls;
    spot_land_terrain = terrain;
    spot_land_args = {x, y, category, subtype, first, second};
}

void finish_spot_land() { ++spot_land_continuations; }

__declspec(naked) void invoke_spot_land(std::uintptr_t, void*, int, int, int, int) {
    __asm {
        mov eax, [esp+4]
        mov ecx, [esp+8]
        push 0x22
        push 0x11
        push dword ptr [esp+0x20]
        push dword ptr [esp+0x20]
        push dword ptr [esp+0x20]
        push dword ptr [esp+0x20]
        jmp eax
    }
}

std::uintptr_t fixture_loaded_overlay_image;
unsigned fixture_loaded_overlay_refreshes;
std::vector<std::pair<unsigned, int>> fixture_loaded_overlay_draws;

__declspec(naked) void invoke_loaded_overlay(std::uintptr_t, std::uintptr_t, void*) {
    __asm {
        push ebp
        mov ebp, esp
        push dword ptr [ebp + 4]
        mov eax, [ebp + 0xc]
        mov [ebp + 4], eax
        mov ecx, [ebp + 0x10]
        jmp dword ptr [ebp + 8]
    }
}

__declspec(naked) void finish_loaded_overlay() {
    __asm {
        pop ecx
        mov [ebp + 4], ecx
        mov esp, ebp
        pop ebp
        ret
    }
}

void fixture_loaded_overlay_refresh() { ++fixture_loaded_overlay_refreshes; }

void __fastcall fixture_loaded_overlay_build(void* terrain, void*) {
    const auto* game = *reinterpret_cast<const std::byte* const*>(fixture_loaded_overlay_image + 0x8061ec);
    require(!*reinterpret_cast<const int*>(game + 0x558), "The saved coast render pass must run with simulation paused");
    reinterpret_cast<void(__cdecl*)()>(fixture_loaded_overlay_image + 0x462cdc)();
    auto& count = *reinterpret_cast<unsigned*>(static_cast<std::byte*>(terrain) + 0x66f4);
    const auto* queue = *reinterpret_cast<const unsigned* const*>(static_cast<std::byte*>(terrain) + 0x6700);
    for (unsigned index = 0; index < count; ++index) {
        const auto cell = queue[index];
        test_terrain_overlay(1, 0, static_cast<int>(cell % 4), static_cast<int>(cell / 4));
        fixture_loaded_overlay_draws.emplace_back(cell, terrain_overlay_result[1]);
    }
    count = 0;
}

int __fastcall fixture_load_coast_overlays(void*, void*, SaveLayoutStream*) {
    const auto base = fixture_loaded_overlay_image;
    auto* const terrain = *reinterpret_cast<void**>(base + 0x806218);
    auto* const game = *reinterpret_cast<std::byte**>(base + 0x8061ec);
    auto* const queue = *reinterpret_cast<unsigned**>(static_cast<std::byte*>(terrain) + 0x6700);
    queue[0] = 0;
    queue[1] = 11;
    write(terrain, 0x66f4, 2u);
    write(game, 0x558, 0);
    invoke_loaded_overlay(base + 0x45223f, base + 0x1a3057, terrain);
    write(game, 0x558, 1);
    return 0;
}

void verify_loaded_coast_overlays(rf::HookManager& manager, std::uint8_t* image,
                                  const rf::SimulationStateDispatch& state, std::span<const std::uint8_t> checkpoint) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    fixture_loaded_overlay_image = base;
    terrain_overlay_entry = base + 0x462fa2;
    relocate_fixture_operand(image, 0x462fa4, 0xe885f0);
    relocate_fixture_operand(image, 0x462fd8, 0xe885f4);
    const auto plans = rf::SimulationStateDispatch::ground_overlay_plans();
    manager.install_additional("saved coast overlays", plans);
    rf::terrain_blends::NeighborBlend blend;
    blend.tilesets.emplace(L"World");
    blend.attach(base);
    manager.install_additional("saved coast texture selection", blend.plans(base));
    constexpr unsigned select_result = 0x462fd6;
    const std::array probes{
        layout_probe(image, 0x452244, 7, reinterpret_cast<std::uintptr_t>(finish_loaded_overlay)),
        layout_probe(image, 0x462ce1, 6, reinterpret_cast<std::uintptr_t>(finish_ground_stage)),
        layout_probe(image, 0x438ce0, 5, reinterpret_cast<std::uintptr_t>(fixture_loaded_overlay_refresh)),
        layout_probe(image, 0x462c60, 5, reinterpret_cast<std::uintptr_t>(fixture_loaded_overlay_build)),
        layout_probe(image, 0x1a6e30, 5, reinterpret_cast<std::uintptr_t>(fixture_load_coast_overlays)),
        layout_probe(image, 0x63a5a0, 5, reinterpret_cast<std::uintptr_t>(save_layout_tell)),
        layout_probe(image, 0x63a560, 5, reinterpret_cast<std::uintptr_t>(save_layout_seek)),
        layout_probe(image, 0x63a650, 5, reinterpret_cast<std::uintptr_t>(save_layout_read)),
        rf::HookRequest{"observe loaded coast texture", select_result,
            {image + select_result, image + select_result + 7}, rf::HookKind::mid_hook,
            reinterpret_cast<void*>(inspect_terrain_overlay)},
    };
    manager.install_additional("saved coast fixture probes", probes);

    alignas(4) std::array<std::byte, 0x6704> terrain{};
    alignas(4) std::array<std::byte, 0x55c> game{};
    std::array<unsigned, 12> queue{};
    const auto prior_terrain = *reinterpret_cast<void**>(image + 0x806218);
    const auto prior_game = *reinterpret_cast<void**>(image + 0x8061ec);
    const auto prior_const_world = *reinterpret_cast<void**>(image + 0x8061d0);
    auto* const world = *reinterpret_cast<std::byte**>(image + 0x806188);
    auto* const tiles = *reinterpret_cast<std::byte**>(world + 0x134);
    std::fill_n(tiles, 12 * 28, std::byte{0xff});
    write(tiles, 2, std::uint8_t{1});
    write(tiles, 11 * 28 + 2, std::uint8_t{1});
    write(tiles, 7 * 28 + 2, std::uint8_t{0});
    write(tiles, 7 * 28 + 3, std::uint8_t{5});
    write(image, 0x806218, terrain.data());
    write(image, 0x8061ec, game.data());
    write(image, 0x8061d0, world);
    write(terrain.data(), 0x66f8, static_cast<unsigned>(queue.size()));
    write(terrain.data(), 0x6700, queue.data());

    const std::array footer{'R','O','N','M','O','D','S','\x01'};
    const std::vector<std::pair<unsigned, int>> initial{{0, 12}, {11, 5}};
    auto expected = initial;
    const auto texture = rf::world_generation::planned_ground(reinterpret_cast<std::uintptr_t>(world), 0);
    require(texture >= 0 && texture != 12, "The fixture coast needs a different persisted biome");
    expected.emplace_back(0, texture);
    for (const int mode : {0, 1, 2}) {
        SaveLayoutStream stream;
        stream.compressed = &stream;
        stream.bytes.resize(4);
        if (mode) {
            stream.bytes.insert(stream.bytes.end(), footer.begin(), footer.end());
            const auto offset = stream.bytes.size();
            stream.bytes.resize(offset + 4);
            write(stream.bytes.data(), offset, static_cast<unsigned>(checkpoint.size()));
            stream.bytes.insert(stream.bytes.end(), checkpoint.begin(), checkpoint.end());
            if (mode == 2) stream.bytes.back() ^= 1;
        }
        const auto next_native_offset = static_cast<int>(stream.bytes.size());
        stream.bytes.insert(stream.bytes.end(), {0x42, 0x43, 0x44});
        fixture_loaded_overlay_draws.clear();
        fixture_loaded_overlay_refreshes = 0;
        const auto status = state.load(terrain.data(), &stream, base);
        require(status == (mode == 2 ? 1 : 0) && fixture_loaded_overlay_refreshes == 1 &&
            fixture_loaded_overlay_draws == (mode == 1 ? expected : initial) &&
            *reinterpret_cast<const int*>(game.data() + 0x558) == 1 && stream.position == next_native_offset,
            "Only an accepted biome rebuilds the affected coast before returning, without extra pumping or stream reads");
    }
    write(image, 0x806218, prior_terrain);
    write(image, 0x8061ec, prior_game);
    write(image, 0x8061d0, prior_const_world);
    require(manager.remove("saved coast fixture probes") && manager.remove("saved coast texture selection") &&
            manager.remove("saved coast overlays"), "Restore the saved coast fixture sites");
}

void verify_world_generator(rf::HookManager& manager, std::uint8_t* image) {
    namespace generation = rf::world_generation;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    generation_entry = base + 0x2985f8;
    river_ground_site = base + 0x44d5aa;
    grow_check_site = base + 0x29d6c1;
    fill_terrain_entry = base + 0x28bfb8;
    fix_terrain_entry = base + 0x28c101;
    forest_stage_site = base + 0x28c08b;
    before_region_rebuild = base + 0x28c77e;
    forest_block_site = base + 0x2a2c14;
    native_block_setter = base + 0x2b4900;
    relocate_fixture_operand(image, 0x2b44b6, 0xc06188);
    relocate_fixture_operand(image, 0x2b4a52, 0xadcaf4);
    relocate_fixture_operand(image, 0x2b4a5a, 0xadc404);
    relocate_fixture_operand(image, 0x2b29b2, 0xadc404);
    relocate_fixture_operand(image, 0x2b29b8, 0xadcaf4);
    make_probe_target = reinterpret_cast<std::uintptr_t>(inspect_generation_scope);
    relocate_fixture_operand(image, 0x2985f4, 0xc06188);
    relocate_fixture_operand(image, 0x639d76, 0xab22d0);
    relocate_fixture_operand(image, 0x639d88, 0xc060a4);

    std::array<std::uint8_t, 4 * 3 * 28> tiles{};
    std::array<std::uint16_t, 16 * 12> path_grid{};
    std::array<std::uint8_t, 0x13c> world{};
    std::array<std::uint8_t, 2> start_mask{};
    std::array<std::uint8_t, 0x14> regions{};
    std::array<std::uint8_t, 0x4400> table{};
    std::array<std::uint8_t, 0x30> map{};
    std::array<std::uint8_t, 0x630> tileset{};
    const std::array counts{23, 2, 1};
    fixture_land_subtype = tiles.data() + 5 * 28 + 3;
    fixture_forest_tiles = tiles.data();
    fixture_path_grid = path_grid.data();
    fixture_region_rebuilds = 0;
    refuse_oil_batch = false;
    fixture_forest_calls = 0;
    write(world.data(), 0x138, path_grid.data());
    write(world.data(), 0x18, 16);
    write(world.data(), 0x1c, 12);
    write(world.data(), 0x20, static_cast<std::uint32_t>(path_grid.size()));
    tiles[2] = 2;
    layout_world = world.data();
    layout_map = map.data();
    write(world.data(), 0, 4);
    write(world.data(), 4, 3);
    write(world.data(), 8, 12);
    write(world.data(), 0x134, tiles.data());
    write(world.data(), 0xf4, start_mask.size());
    write(world.data(), 0xf8, start_mask.data());
    write(regions.data(), 4, 128);
    write(regions.data(), 0x10, table.data());
    write(tileset.data(), 0, L"World");
    write(tileset.data(), 8, std::uint16_t{5});
    write(tileset.data(), 10, std::uint8_t{1});
    write(tileset.data(), 0x20c, 3);
    write(tileset.data(), 0x218, counts.data());
    write(tileset.data(), 0x224, 1);
    write(tileset.data(), 0x62c, 12);
    std::uint32_t seed = 0x11223344;
    const auto advanced = seed * 1664525u + 1013904223u;
    std::uint32_t observed_draw{};
    write(image, 0x806188, world.data());
    write(image, 0x8061b8, regions.data());
    write(image, 0x806184, &seed);
    write(image, 0xa885f0, tileset.data());

    const auto done = reinterpret_cast<std::uintptr_t>(finish_point_grow_check);
    const auto finished_ground = reinterpret_cast<std::uintptr_t>(finish_ground_stage);
    const std::array probes{
        layout_probe(image, 0x28bc95, 5, reinterpret_cast<std::uintptr_t>(yield_to_make_probe)),
        layout_probe(image, 0x2985fe, 5, reinterpret_cast<std::uintptr_t>(finish_stock_continents)),
        layout_probe(image, 0x298a74, 6, reinterpret_cast<std::uintptr_t>(finish_generated_continents)),
        layout_probe(image, 0x28bfbd, 5, finished_ground),
        layout_probe(image, 0x28c106, 5, finished_ground),
        layout_probe(image, 0x28c090, 5, finished_ground),
        layout_probe(image, 0x28c783, 6, finished_ground),
        layout_probe(image, 0x280060, 5, reinterpret_cast<std::uintptr_t>(inspect_region_rebuild)),
        layout_probe(image, 0x2a2c19, 6, reinterpret_cast<std::uintptr_t>(finish_forest_block)),
        layout_probe(image, 0x2a93b0, 5, reinterpret_cast<std::uintptr_t>(inspect_forest_stage)),
        layout_probe(image, 0x2a6f90, 6, reinterpret_cast<std::uintptr_t>(fill_terrain_probe)),
        layout_probe(image, 0x2a9f70, 5, reinterpret_cast<std::uintptr_t>(fix_terrain_probe)),
        layout_probe(image, 0x2b2a10, 5, reinterpret_cast<std::uintptr_t>(inspect_oil_writer)),
        layout_probe(image, 0x2b2de0, 5, reinterpret_cast<std::uintptr_t>(observe_layout_start)),
        layout_probe(image, 0x29d3f0, 5, reinterpret_cast<std::uintptr_t>(observe_layout_region)),
        layout_probe(image, 0x29d5a0, 5, reinterpret_cast<std::uintptr_t>(observe_layout_point)),
        layout_probe(image, 0x29d000, 5, reinterpret_cast<std::uintptr_t>(original_grow_check)),
        layout_probe(image, 0x29d6ca, 6, done),
        layout_probe(image, 0x29d6dd, 6, done),
        layout_probe(image, 0x44d9d2, 6, reinterpret_cast<std::uintptr_t>(finish_coast_edx)),
        layout_probe(image, 0x44daa7, 6, reinterpret_cast<std::uintptr_t>(finish_coast_edx)),
        layout_probe(image, 0x44dbb9, 6, reinterpret_cast<std::uintptr_t>(finish_coast_edx)),
        layout_probe(image, 0x44e18b, 8, reinterpret_cast<std::uintptr_t>(finish_coast_eax)),
        layout_probe(image, 0x44d5b0, 10, reinterpret_cast<std::uintptr_t>(finish_river_ground)),
        layout_probe(image, 0x44fa50, 5, reinterpret_cast<std::uintptr_t>(inspect_spot_land)),
        layout_probe(image, 0x44b9ab, 5, reinterpret_cast<std::uintptr_t>(finish_spot_land)),
        layout_probe(image, 0x450cea, 6, reinterpret_cast<std::uintptr_t>(finish_spot_land)),
        layout_probe(image, 0x2b2c05, 7, reinterpret_cast<std::uintptr_t>(finish_world_wipe)),
        layout_probe(image, 0x2b76f5, 5, reinterpret_cast<std::uintptr_t>(finish_world_init)),
    };
    generation::Dispatch dispatch;
    const RONModBaseWorldGeneratorV1 producer{sizeof(producer), &observed_draw, provide_world_fixture};
    const auto group = dispatch.plans(base);
    manager.install("world generator probes", probes);
    manager.install_additional("world generator runtime", group);
    const auto coast_ground = rf::world_ground::coast_plans(base);
    const auto river_ground = rf::world_ground::river_plan(base);
    manager.install_additional("generated coast ground", coast_ground);
    manager.install_additional("generated river ground", std::span(&river_ground, 1));
    const auto beach = rf::world_ground::beach_plan(base);
    const auto footprint = rf::world_ground::footprint_plan(base);
    manager.install_additional("preserve generated beach", std::span(&beach, 1));
    manager.install_additional("preserve generated footprint", std::span(&footprint, 1));
    const auto forest_filter = generation::forest_filter_plan(base);
    manager.install_additional("generated forest filter", std::span(&forest_filter, 1));
    generation::ForestFilter mask{};
    mask[0] = (1u << 2) | (1u << 7);
    const auto hidden_tree_cleanup = generation::hidden_tree_cleanup_plan(base);
    manager.install_additional("generated hidden tree cleanup", std::span(&hidden_tree_cleanup, 1));
    const auto orphaned_forest = generation::orphaned_forest_plans();
    manager.install_additional("generated orphaned forest cleanup", orphaned_forest);
    const RONModBaseGeneratedOilPolicyV1 oil_policy{sizeof(oil_policy), nullptr, provide_oil_fixture};
    dispatch.attach(base, producer, {{L"World", mask}}, RONMODBASE_GENERATED_GROUND_CLEAR_HIDDEN_TREES |
                    RONMODBASE_GENERATED_GROUND_CLEAR_ORPHANED_FOREST_BLOCKS, {{L"World", oil_policy}});
    using Make = void(__thiscall*)(void*, int, int, int);
    const auto make = reinterpret_cast<Make>(base + 0x28bc90);

    layout_calls.clear();
    accept_generator_plan = false;
    observe_generator_scope = false;
    make(layout_map, 2, 16, 7);
    require(observe_generator_scope && observed_draw == 0 && seed == 0x11223344 && layout_calls.empty(),
            "A stock RNG profile must leave the entire generation path native");

    const auto rng = rf::random_ranges::mixed_multiply_high_plans();
    manager.install_additional("mixed generation RNG", rng);
    make(layout_map, 2, 16, 7);
    const auto expected_draw = static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(advanced ^ (advanced >> 16)) * 0x7fffffffu) >> 32);
    require(observed_draw == expected_draw && seed == 0x11223344 && layout_calls.empty(),
            "A refused generator plan must leave the real seed and layout untouched");

    accept_generator_plan = true;
    write(map.data(), 0x2c, 123);
    make(layout_map, 2, 16, 7);
    require(seed == advanced && layout_calls.size() == 6 && map[0x2c] == 0 &&
            *fixture_land_subtype == 7 && tiles[3] == 0 &&
            generation::planned_ground(reinterpret_cast<std::uintptr_t>(layout_world), 1, 1) == 7,
            "Success must commit one draw and carry the biome map into terrain initialization");
    require(invoke_coast_ground(base + 0x44d9cc, tileset.data(), 1, 1) == 7 &&
            invoke_coast_ground(base + 0x44daa1, tileset.data(), 2, 1) == 11 &&
            invoke_coast_ground(base + 0x44dbb3, tileset.data(), 1, 2) == 11 &&
            invoke_coast_ground(base + 0x44e185, tileset.data(), 6, 0) == 8 &&
            invoke_coast_ground(base + 0x44daa1, tileset.data(), 3, 1) == 12 &&
            invoke_coast_ground(base + 0x44e185, tileset.data(), 12, 0) == 12,
            "Every coast conversion must read the proper coordinate or use its native default");
    require(invoke_river_ground(0, 0, 12, 1, 1, 0, 0, 12) == 0x107 &&
            invoke_river_ground(0, 0, 12, 4, 1, 0, 0, 7) == 0x10c &&
            invoke_river_ground(0, 0, 12, 1, 1, 2, 0, 12) == 12,
            "River batches must preserve native category flags and restore the subtype on a missed lookup");

    rf::SimulationStateDispatch ground_state;
    ground_state.enable_ground_checkpoint(base);
    const auto saved_ground = ground_state.encode();
    const auto ground_digest = ground_state.checksum();
    require(!saved_ground.empty() && ground_digest && !rf::SimulationStateDispatch{}.decode(saved_ground),
            "Generated ground is a synchronized save record and requires the shared rule to load");

    auto lifetimes = std::make_unique<rf::object_lifetimes::State>();
    rf::SimulationStateDispatch combined_state;
    combined_state.enable_ground_checkpoint(base);
    combined_state.enable_object_lifetimes(*lifetimes, rf::SimulationStateDispatch::LifetimeCheckpoints::optional);
    lifetimes->begin_new_world();
    require(lifetimes->record(0, 1, 21), "Save an object lifetime alongside the biome grid");
    const auto combined_checkpoint = combined_state.encode();
    lifetimes->begin_new_world();
    require(lifetimes->record(0, 1, 22), "Keep a distinct live object lifetime before testing rejection");
    const auto live_revision = lifetimes->revision();
    auto invalid_checkpoint = combined_checkpoint;
    invalid_checkpoint.back() ^= 1;
    require(!combined_state.decode(invalid_checkpoint) && lifetimes->revision() == live_revision &&
            lifetimes->generation(0, 1, 22) && ground_state.checksum() == ground_digest,
            "A bad biome block must be rejected before replacing any live object lifetimes or biome data");

    spot_land_calls = 0;
    spot_land_continuations = 0;
    invoke_spot_land(base + 0x44b9a6, layout_map, 1, 1, 1, 0);
    invoke_spot_land(base + 0x450ce5, layout_map, 1, 1, 0, 19);
    require(!spot_land_calls && spot_land_continuations == 2,
            "The two biome rules must skip the spot update and resume the original callers");
    invoke_spot_land(base + 0x450ce5, layout_map, 4, 1, 0, 19);
    require(spot_land_calls == 1 && spot_land_continuations == 3 && spot_land_terrain == layout_map &&
            spot_land_args == std::array{4, 1, 0, 19, 0x11, 0x22},
            "A missing biome must forward the original object placement arguments");

    using Wipe = void(__thiscall*)(void*);
    using Init = int(__thiscall*)(void*, unsigned, unsigned);
    reinterpret_cast<Wipe>(base + 0x2b2c00)(layout_world);
    require(invoke_coast_ground(base + 0x44d9cc, tileset.data(), 1, 1) == 12 &&
            generation::planned_ground(reinterpret_cast<std::uintptr_t>(layout_world), 6) == -1,
            "World::wipe must discard the biome map even when storage and dimensions are reused");
    make(layout_map, 2, 16, 7);
    reinterpret_cast<Init>(base + 0x2b76f0)(layout_world, 4, 3);
    require(invoke_river_ground(0, 0, 12, 1, 1, 0, 0, 7) == 0x10c &&
            generation::planned_ground(reinterpret_cast<std::uintptr_t>(layout_world), 6) == -1,
            "World::init must invalidate the previous world, including the native load path");

    invoke_spot_land(base + 0x44b9a6, layout_map, 1, 1, 1, 0);
    require(spot_land_calls == 2 && spot_land_continuations == 4 &&
            spot_land_args == std::array{1, 1, 1, 0, 0x11, 0x22},
            "Stock beach conversion must resume once the world no longer has a biome grid");

    auto bad_ground = saved_ground;
    bad_ground.back() = static_cast<std::uint8_t>(bad_ground.back() == 0 ? 1 : 0);
    require(!ground_state.decode(bad_ground) && !ground_state.checksum(),
            "A corrupted biome subtype must not restore a partial checkpoint");
    write(tileset.data(), 0, L"Other");
    require(!ground_state.decode(saved_ground) && !ground_state.checksum() &&
            !combined_state.decode(combined_checkpoint) && lifetimes->revision() == live_revision,
            "A checkpoint for a different live tileset must be refused before applying its object lifetime block");
    write(tileset.data(), 0, L"World");
    std::array<std::uint8_t, 4 * 3 * 28> loaded_tiles{};
    write(world.data(), 0x134, loaded_tiles.data());
    require(ground_state.decode(saved_ground) && ground_state.checksum() == ground_digest &&
            invoke_coast_ground(base + 0x44d9cc, tileset.data(), 1, 1) == 7 &&
            invoke_river_ground(0, 0, 12, 1, 1, 0, 0, 12) == 0x107,
            "The same checkpoint must rebind to the loaded tile allocation and restore both gameplay lookups");
    require(combined_state.decode(combined_checkpoint) && lifetimes->generation(0, 1, 21) &&
            !lifetimes->generation(0, 1, 22), "A compatible world restores both staged records");
    verify_loaded_coast_overlays(manager, image, ground_state, saved_ground);
    require(ground_state.decode({}) && !ground_state.checksum() &&
            invoke_coast_ground(base + 0x44d9cc, tileset.data(), 1, 1) == 12,
            "Legacy saves without a biome checkpoint retain the stock path");

    fixture_forest_tiles[5 * 28] = 0xa5;
    const auto forest_calls_before = fixture_forest_calls;
    invoke_forest_stage(layout_map, nullptr, forest_stage_site, 456);
    require(fixture_forest_calls == forest_calls_before + 1 && fixture_forest_argument == 456 &&
            fixture_forest_tiles[5 * 28] == 0xa5, "Outside active generation the forest filter must fall through");
    require(manager.recheck() == 0 && manager.remove("generated orphaned forest cleanup") &&
            manager.remove("generated hidden tree cleanup") &&
            manager.remove("generated forest filter") &&
            manager.remove("preserve generated footprint") &&
            manager.remove("preserve generated beach") && manager.remove("generated river ground") &&
            manager.remove("generated coast ground") && manager.remove("mixed generation RNG") &&
            manager.remove("world generator runtime") && manager.remove("world generator probes"),
            "The world generator group must uninstall together");
    write(image, 0x806188, static_cast<void*>(nullptr));
    write(image, 0x8061b8, static_cast<void*>(nullptr));
    write(image, 0x806184, static_cast<void*>(nullptr));
    write(image, 0xa885f0, static_cast<void*>(nullptr));
}

std::array<std::uintptr_t, 4> donor_sites{};
std::array<std::uintptr_t, 2> donor_refresh_sites{};
unsigned donor_refreshes;
std::uint8_t* fixture_tree_image;
std::uintptr_t fixture_real_graphics;
std::uintptr_t fixture_active_tileset;
std::uintptr_t fixture_donor_tileset;
unsigned donor_loads;
unsigned donor_closes;
unsigned reader_closes;
bool donor_failure;

__declspec(naked) std::uintptr_t invoke_donor_read(std::uintptr_t, std::uintptr_t) {
    __asm {
        push ebx
        mov ebx, [esp+8]
        jmp dword ptr [esp+12]
    }
}

__declspec(naked) void finish_donor_read() {
    __asm {
        pop ebx
        ret
    }
}

void inspect_donor_refresh() {
    ++donor_refreshes;
}

int __fastcall inspect_tree_init(void* shadow, void*) {
    ++donor_loads;
    const auto receiver = reinterpret_cast<std::uintptr_t>(shadow);
    require(receiver != fixture_real_graphics, "Detached loading must use its own GraphicPieces receiver");
    for (const auto site : donor_sites)
        require(invoke_donor_read(receiver, site) == fixture_donor_tileset &&
                invoke_donor_read(fixture_real_graphics, site) == fixture_active_tileset,
                "The four native tileset reads must override only the matching detached receiver");
    for (const auto site : donor_refresh_sites) {
        const auto before = donor_refreshes;
        invoke_donor_read(receiver, site);
        require(donor_refreshes == before, "Detached loading must suppress modal refresh");
        invoke_donor_read(fixture_real_graphics, site);
        require(donor_refreshes == before + 1, "The original receiver must still refresh during the extra load");
    }
    const auto* bytes = static_cast<std::uint8_t*>(shadow);
    std::uintptr_t map{}, old_high{}, old_low{};
    std::uint32_t tint{};
    std::memcpy(&map, bytes + 0xa84, sizeof(map));
    std::memcpy(&tint, bytes + 0xf54, sizeof(tint));
    std::memcpy(&old_high, bytes + 0x60, sizeof(old_high));
    std::memcpy(&old_low, bytes + 0x64, sizeof(old_low));
    require(map == 0x7740 && tint == 0x12345678 && !old_high && !old_low,
            "The detached loader must receive live render-map inputs and empty tree slots");
    write(shadow, 0x60, std::uintptr_t{0x1100});
    if (donor_failure) {
        write(fixture_tree_image, 0xad73f0, std::uintptr_t{0x1234});
        return 1;
    }
    write(shadow, 0x64, std::uintptr_t{0x2200});
    return 0;
}

void __fastcall inspect_donor_close(void* shadow, void*) {
    ++donor_closes;
    std::uintptr_t high{}, low{};
    const auto* bytes = static_cast<const std::uint8_t*>(shadow);
    std::memcpy(&high, bytes + 0x60, sizeof(high));
    std::memcpy(&low, bytes + 0x64, sizeof(low));
    require(high == 0x1100 && low == (donor_failure ? 0u : 0x2200u),
            "Native cleanup must own exactly the detached tree pointers");
}

void __fastcall inspect_reader_close(void* reader, void*) {
    ++reader_closes;
    require(reader == fixture_tree_image + 0xad73f0, "Native text cleanup must receive the game's Text object");
    write(reader, 0, std::uintptr_t{});
}

void verify_tree_donor(rf::HookManager& manager, std::uint8_t* image) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    constexpr std::array<std::uint32_t, 4> sites{0x4eec7b, 0x4eec95, 0x4eede8, 0x4ef359};
    constexpr std::array<std::uint32_t, 2> refresh_sites{0x4eeff3, 0x4ef430};
    std::array<std::uint8_t, 4172> graphics{};
    std::array<std::uint8_t, 20> active{}, donor{};
    fixture_real_graphics = reinterpret_cast<std::uintptr_t>(graphics.data());
    fixture_active_tileset = reinterpret_cast<std::uintptr_t>(active.data());
    fixture_donor_tileset = reinterpret_cast<std::uintptr_t>(donor.data());
    fixture_tree_image = image;
    donor_loads = donor_closes = reader_closes = donor_refreshes = 0;
    donor_failure = false;

    write(active.data(), 0, L"World");
    write(active.data(), 8, std::uint16_t{5});
    write(active.data(), 10, std::uint8_t{1});
    write(donor.data(), 0, L"Snowy");
    write(donor.data(), 8, std::uint16_t{5});
    write(donor.data(), 10, std::uint8_t{1});
    std::array<std::uintptr_t, 3> table{fixture_donor_tileset, fixture_active_tileset, 0};
    write(image, 0xa885d8, 3);
    write(image, 0xa885dc, 3);
    write(image, 0xa885e4, table.data());
    write(image, 0xa885f0, fixture_active_tileset);
    write(image, 0xad73f0, std::uintptr_t{});
    write(graphics.data(), 0xa84, std::uintptr_t{0x7740});
    write(graphics.data(), 0xf54, std::uint32_t{0x12345678});
    write(graphics.data(), 0x60, std::uintptr_t{0x3344});
    write(graphics.data(), 0x64, std::uintptr_t{0x5566});
    const auto original_graphics = graphics;

    require(rf::tree_data::find_tileset(base, L"Snowy") == fixture_donor_tileset &&
            rf::tree_data::find_tileset(base, L"World") == fixture_active_tileset &&
            !rf::tree_data::find_tileset(base, L"snowy"), "Names must resolve exactly through the parsed table");
    table[2] = fixture_donor_tileset;
    require(!rf::tree_data::find_tileset(base, L"Snowy"), "Duplicate donor names must be rejected");
    table[2] = 0;

    std::vector<rf::HookRequest> probes;
    const auto finish = reinterpret_cast<std::uintptr_t>(finish_donor_read);
    for (std::size_t i = 0; i < sites.size(); ++i) {
        donor_sites[i] = base + sites[i];
        relocate_fixture_operand(image, sites[i] + 1, 0xe885f0);
        probes.push_back(layout_probe(image, sites[i] + 5, 5, finish));
    }
    for (std::size_t i = 0; i < refresh_sites.size(); ++i) {
        donor_refresh_sites[i] = base + refresh_sites[i];
        probes.push_back(layout_probe(image, refresh_sites[i] + 5, 5, finish));
    }
    probes.push_back(layout_probe(image, 0x438ce0, 5, reinterpret_cast<std::uintptr_t>(inspect_donor_refresh)));
    probes.push_back(layout_probe(image, 0x4eeb30, 5, reinterpret_cast<std::uintptr_t>(inspect_tree_init)));
    probes.push_back(layout_probe(image, 0x4ef630, 6, reinterpret_cast<std::uintptr_t>(inspect_donor_close)));
    probes.push_back(layout_probe(image, 0x643500, 5, reinterpret_cast<std::uintptr_t>(inspect_reader_close)));
    manager.install("detached tree fixture", probes);
    const auto plans = rf::tree_data::donor_load_plans(base);
    manager.install_additional("detached tree data", plans);
    require(invoke_donor_read(fixture_real_graphics, donor_sites[0]) == fixture_active_tileset,
            "Stock tree loading must use its native tileset outside donor scope");

    auto pair = rf::tree_data::load_donor(base, fixture_real_graphics, fixture_donor_tileset);
    require(pair.high == 0x1100 && pair.low == 0x2200 && donor_loads == 1 && graphics == original_graphics,
            "Loading must return the detached pair and leave live GraphicPieces unchanged");
    rf::tree_data::close_donor(base, pair);
    rf::tree_data::close_donor(base, pair);
    require(!pair.high && !pair.low && donor_closes == 1, "A detached pair must be released once");

    donor_failure = true;
    pair = rf::tree_data::load_donor(base, fixture_real_graphics, fixture_donor_tileset);
    require(!pair.high && !pair.low && donor_loads == 2 && donor_closes == 2 && reader_closes == 1 &&
            graphics == original_graphics && invoke_donor_read(fixture_real_graphics, donor_sites[3]) == fixture_active_tileset,
            "A failed donor must close its partial allocation and reader, then retire the override");
    write(image, 0xad73f0, std::uintptr_t{0x1234});
    pair = rf::tree_data::load_donor(base, fixture_real_graphics, fixture_donor_tileset);
    require(!pair.high && !pair.low && donor_loads == 2 && reader_closes == 1,
            "An already open text reader must prevent detached loading and remain owned by its caller");
    donor_failure = false;
    write(image, 0xad73f0, std::uintptr_t{});
    write(image, 0x806214, fixture_real_graphics);
    std::array<std::uint8_t, 0x138> world{};
    std::array<std::uint8_t, 28 * 4> tiles{};
    write(world.data(), 0, 2);
    write(world.data(), 4, 2);
    write(world.data(), 8, 4);
    write(world.data(), 0x134, tiles.data());
    write(image, 0x8061d0, world.data());
    tiles[3] = 2;
    tiles[28 + 3] = 4;
    tiles[56 + 2] = 1;
    tiles[56 + 3] = 2;
    tiles[84 + 3] = 3;

    const std::array<RONModBaseTreeVariantV1, 3> variants{
        {{2, 1, L"Snowy", 5}, {3, 1, L"Snowy", 5}, {4, 1, L"Absent", 6}}};
    rf::tree_visuals::Dispatch dispatch;
    auto& profile = dispatch.profiles[L"World"];
    require(rf::tree_visuals::read_profile(profile, variants), "Adjacent tree ranges must be accepted");
    rf::tree_visuals::Profile invalid;
    const std::array overlap{variants.front(), variants.front()};
    require(!rf::tree_visuals::read_profile(invalid, overlap), "Overlapping tree ranges must be refused");
    dispatch.attach(base);
    dispatch.reload(fixture_real_graphics);
    const auto selected = dispatch.pick(0, 0);
    require(donor_loads == 3 && selected.high == 0x1100 && selected.low == 0x2200 &&
            dispatch.pick(1, 1).high == selected.high && !dispatch.pick(1, 0).high &&
            !dispatch.pick(0, 1).high && !dispatch.pick(-1, 0).high && graphics == original_graphics,
            "The active profile must share identical donors and fall back for missing donors and non-fertile tiles");

    dispatch.reload(fixture_real_graphics);
    require(donor_loads == 4 && donor_closes == 3 && dispatch.pick(0, 0).high,
            "Reinitialization must replace its retained donor before loading again");
    write(image, 0xa885f0, fixture_donor_tileset);
    require(!dispatch.pick(0, 0).high, "A tileset change must stop serving the old tree variants");
    dispatch.close(fixture_donor_tileset);
    require(donor_closes == 3, "Cleanup for another receiver must leave the live donor alone");
    dispatch.close(fixture_real_graphics);
    dispatch.close(fixture_real_graphics);
    require(donor_closes == 4 && !dispatch.pick(0, 0).high && graphics == original_graphics,
            "Live teardown must retire every extra tree pair once");

    require(manager.recheck() == 0 && manager.remove("detached tree data") && manager.remove("detached tree fixture"),
            "The donor-load sites must roll back together");
    const auto rendering_plans = rf::tree_visuals::Dispatch::plans(base);
    manager.install("shared tree rendering", rendering_plans);
    require(manager.recheck() == 0 && manager.remove("shared tree rendering"),
            "The complete tree lifecycle and render hook group must install and roll back together");
    for (const auto slot : {0x8061d0, 0x806214, 0xa885d8, 0xa885dc, 0xa885e4, 0xa885f0, 0xad73f0})
        write(image, slot, std::uintptr_t{});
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

bool unit_snapshot_checked{};
void __stdcall check_simulation_units(const RONModBaseSimulationFrameV1*) {
    const auto read = rf::SimulationDispatch::read_units;
    constexpr auto off_map = RONMODBASE_SIMULATION_UNITS_OFF_MAP_ONLY;
    std::uint32_t count{};
    require(read(2, nullptr, 0, &count) == RONMODBASE_SIMULATION_UNITS_INVALID_ARGUMENT,
            "The unit reader must reject unknown flags");
    require(read(off_map, nullptr, 0, &count) == RONMODBASE_SIMULATION_UNITS_OK && count == 3,
            "The off-map query must ignore inactive slots, recycled entries and mismatched units");
    std::array<RONModBaseSimulationUnitV1, 4> observed{};
    observed[0].owner = -1;
    require(read(off_map, observed.data(), 1, &count) == RONMODBASE_SIMULATION_UNITS_BUFFER_TOO_SMALL &&
            count == 3 && observed[0].owner == -1, "The unit reader must preserve insufficient output buffers");
    require(read(off_map, observed.data(), 3, &count) == RONMODBASE_SIMULATION_UNITS_OK &&
            observed[0].object_slot == 1 && observed[0].coord_x == -1 && observed[0].coord_y == 0 &&
            observed[0].outside_world == 1 && observed[1].object_slot == 2 && observed[1].coord_x == 1536 &&
            observed[1].coord_y == 0 && observed[1].outside_world == 1 &&
            observed[1].object_uid == 0xfffc && observed[1].type_index == 16 &&
            observed[2].object_slot == 6 && observed[2].coord_x == 0 && observed[2].coord_y == 768 &&
            observed[2].outside_world == 1,
            "The unit reader must preserve signed coordinates, the unsigned UID and the half-open bounds");
    require(read(0, observed.data(), 4, &count) == RONMODBASE_SIMULATION_UNITS_OK &&
            count == 4 && observed[0].object_slot == 0 && observed[0].coord_y == 767 && !observed[0].outside_world,
            "An unfiltered unit read must also return units inside the bounds in slot order");
    unit_snapshot_checked = true;
}

void verify_unit_snapshot(std::uint8_t* image) {
    std::array<std::byte, 0x13c> world{};
    std::array<std::byte, 0x1c * 2> cells{};
    std::array<std::byte, 0x554> game{};
    std::array<std::byte, 0x184> objects{};
    std::array<std::array<std::byte, 0x34>, 9> entries{};
    std::array<const void*, 8> object_table{}, unit_table{};
    std::array<int, 2> type{0, 16};
    for (int slot = 0; slot < static_cast<int>(object_table.size()); ++slot) {
        auto object = entries[slot].data();
        write(object, 8, std::uint8_t{1});
        write(object, 9, std::uint8_t{3});
        write(object, 0xa, static_cast<std::int16_t>(slot));
        write(object, 0x10, std::uint32_t{0x63637});
        write(object, 0x14, std::uint32_t{0x63637});
        write(object, 0x18, type.data());
        write(object, 0x30, std::uint16_t{0xfffc});
        object_table[slot] = unit_table[slot] = object;
    }
    write(entries[0].data(), 0x14, std::uint32_t{767 ^ 0x63637});
    write(entries[1].data(), 0x10, 0xffffffffu ^ 0x63637u);
    write(entries[2].data(), 0x10, std::uint32_t{1536 ^ 0x63637});
    write(entries[6].data(), 0x14, std::uint32_t{768 ^ 0x63637});
    write(entries[7].data(), 0x10, std::uint32_t{1536 ^ 0x63637});
    entries[8] = entries[2];
    unit_table[2] = entries[8].data();
    write(entries[3].data(), 8, std::uint8_t{0});
    object_table[4] = reinterpret_cast<const void*>(2);
    unit_table[5] = entries[8].data();

    constexpr int stride = 3 * 0x1c;
    write(world.data(), 0, 2);
    write(world.data(), 4, 1);
    write(world.data(), 8, 2);
    write(world.data(), 0x134, cells.data());
    write(image, 0x806188, world.data());
    write(image, 0x8061ec, game.data());
    write(image, 0x80618c, objects.data());
    write(objects.data(), 0x15c + 3 * sizeof(int), 7);
    write(objects.data(), 4 + stride + 4, 8);
    write(objects.data(), 4 + stride + 8, 8);
    write(objects.data(), 4 + stride + 0x10, object_table.data());

    const auto unit_descriptor = image + 0x80aeb0 + stride;
    std::array<std::uint8_t, 0x1c> old_descriptor{};
    std::memcpy(old_descriptor.data(), unit_descriptor, old_descriptor.size());
    write(unit_descriptor, 4, 8);
    write(unit_descriptor, 8, 8);
    write(unit_descriptor, 0x10, unit_table.data());

    rf::SimulationDispatch simulation;
    simulation.subscribe(check_simulation_units);
    simulation.frame(reinterpret_cast<std::uintptr_t>(image), game.data());
    std::memcpy(unit_descriptor, old_descriptor.data(), old_descriptor.size());
    for (const auto offset : {0x806188, 0x8061ec, 0x80618c})
        write(image, offset, static_cast<void*>(nullptr));
    std::uint32_t count{123};
    require(unit_snapshot_checked &&
            rf::SimulationDispatch::read_units(0, nullptr, 0, &count) == RONMODBASE_SIMULATION_UNITS_UNAVAILABLE &&
            count == 0, "A unit snapshot must be available only during frame dispatch");
}

struct GarrisonFixture {
    std::uint8_t* image{};
    std::array<void*, 2> relations{};
    std::array<std::byte, 0xd0> building{}, destination{};
    std::array<std::byte, 0x34> first{}, second{}, subordinate{};
    std::array<std::byte, 0xe4> first_data{}, second_data{}, subordinate_data{};
    std::array<std::byte, 0x2f4> land_type{}, air_type{}, building_type{};
    std::array<std::uintptr_t, 0x100 / sizeof(std::uintptr_t)> building_type_vtable{}, passenger_vtable{},
        soldier_vtable{}, hero_vtable{}, subordinate_vtable{};
    std::array<const void*, 4> first_objects{first.data(), building.data(), destination.data(), subordinate.data()};
    std::array<const void*, 1> second_objects{second.data()};
    std::array<const void*, 4> first_units{first_data.data(), nullptr, nullptr, subordinate_data.data()};
    std::array<const void*, 1> second_units{second_data.data()};
    std::array<const void*, 448> building_types{};
};

GarrisonFixture* garrison_fixture{};
std::array<void*, 2> removed_squad_members{};
std::size_t removed_squad_count{};
unsigned health_ceiling_calls{};

void __fastcall capture_ground_removal(void* unit, void*, char kind, int cause, float angle) {
    auto& fixture = *garrison_fixture;
    require(kind == 1 && cause == -1 && angle == 0.0f && removed_squad_count < removed_squad_members.size(),
        "Call the native removal contract exactly once per ground squad member");
    removed_squad_members[removed_squad_count++] = unit;
    const auto captain = unit == fixture.first_data.data();
    require(captain || unit == fixture.subordinate_data.data(), "Remove only members of the verified squad");
    auto* record = captain ? fixture.first.data() : fixture.subordinate.data();
    write(record, 8, std::uint8_t{0});
    write(record, 0x32, std::uint16_t{30});
    auto* before = captain ? fixture.second.data() : fixture.first.data();
    write(before, 0x28, std::int16_t{-1});
}

int __fastcall capture_ground_damage(void* unit, void*, int damage, int fractional, char kind, int auxiliary,
    int source_flag, std::uint32_t direction, int attacker, int owner, int effect) {
    require(unit == garrison_fixture->first.data() && damage == 91 && !fractional && !kind && auxiliary == -1 &&
        source_flag == 1 && direction == 0x55555555 && attacker == -1 && owner == -1 && !effect,
        "Apply exactly the missing damage through the native nonlethal health path");
    ++health_ceiling_calls;
    write(unit, 0x24, 94);
    return 0;
}
struct GarrisonUnloadProbe {
    int queries{}, exits{}, clears{}, placements{};
    bool permit{}, follower_exits{}, fail_second_placement{};
} garrison_unload_probe;

int __fastcall capture_unload_spot(const void* type, void*, int x, int y, int* at_x, int* at_y, int minimum,
    int maximum, int step, std::uint32_t angle, int filter, int slot, int owner, int ignore_collision,
    int formation, int ignored_building, int ignored_owner, int region) {
    auto& probe = garrison_unload_probe;
    require(type == garrison_fixture->land_type.data() && x == 767 && y == 0 &&
        minimum == 0 && maximum == 1536 && step == 0 && angle == 0x55555555 && filter == 3 &&
        (slot == 0 || slot == 3) && owner == 4 && ignore_collision == 0 && formation == 1 &&
        ignored_building == -1 && ignored_owner == 0 && region == -1,
        "Pass the checked target and native x86 formation, collision and identity arguments");
    ++probe.queries;
    *at_x = slot == 0 ? 720 : 672;
    *at_y = 24;
    return probe.permit ? 0 : 1;
}

int __fastcall capture_garrison_exit(void* unit, void*, int followers) {
    auto& fixture = *garrison_fixture;
    auto& probe = garrison_unload_probe;
    ++probe.exits;
    require(unit == fixture.first_data.data() && followers == 0,
        "Ask the native exit to handle the original captain and its followers");
    write(fixture.first_data.data(), 0x82, std::int16_t{-1});
    write(fixture.second.data(), 0x28, static_cast<std::int16_t>(probe.follower_exits ? -1 : 3));
    write(fixture.subordinate_data.data(), 0x82, static_cast<std::int16_t>(probe.follower_exits ? -1 : 0));
    return 0;
}

void __fastcall capture_unload_clear(void*, void*) {
    ++garrison_unload_probe.clears;
}

int __fastcall capture_unload_placement(void* unit, void*, int x, int y, int immediate, int angle) {
    const auto captain = unit == garrison_fixture->first_data.data();
    require((captain || unit == garrison_fixture->subordinate_data.data()) &&
        x == (captain ? 720 : 672) && y == 24 && immediate == 1 && angle == 1,
        "Place only the verified squad records at their native outputs");
    ++garrison_unload_probe.placements;
    if (!captain && garrison_unload_probe.fail_second_placement) return 0;
    write(unit, 0x10, x ^ 0x63637);
    write(unit, 0x14, y ^ 0x63637);
    return 1;
}
struct AircraftPatrolCall {
    const void* aircraft{};
    std::array<int, 6> args{};
    int calls{};
} aircraft_patrol_call;

void __fastcall capture_aircraft_patrol(void* aircraft, void*, int x, int y, int slot, int owner, int moving, int queue) {
    aircraft_patrol_call.aircraft = aircraft;
    aircraft_patrol_call.args = {x, y, slot, owner, moving, queue};
    ++aircraft_patrol_call.calls;
}

struct AircraftTransferCall {
    const void* aircraft{};
    const void* destination{};
    std::array<int, 7> args{};
    int candidate_slot{};
    int candidate_owner{};
    int queries{};
    int orders{};
    bool permit{};
} aircraft_transfer_call;

int __fastcall capture_aircraft_eligibility(const void* destination, void*, int slot, int owner) {
    aircraft_transfer_call.destination = destination;
    aircraft_transfer_call.candidate_slot = slot;
    aircraft_transfer_call.candidate_owner = owner;
    ++aircraft_transfer_call.queries;
    return aircraft_transfer_call.permit;
}

void __fastcall capture_aircraft_transfer(void* aircraft, void*, int attack_slot, int attack_owner,
    int base_slot, int base_owner, int moving, int queue, int mode) {
    aircraft_transfer_call.aircraft = aircraft;
    aircraft_transfer_call.args = {attack_slot, attack_owner, base_slot, base_owner, moving, queue, mode};
    ++aircraft_transfer_call.orders;
}

int __fastcall garrison_true(const void*, void*) { return 1; }
int __fastcall garrison_false(const void*, void*) { return 0; }
int __fastcall garrison_other_building_type(const void*, void*, int, int) { return 0; }
const void* __fastcall garrison_special_order(const void* order, void*) { return order; }

void verify_aircraft_fuel_in_frame(GarrisonFixture& fixture, const RONModBaseGarrisonObjectV1& aircraft) {
    auto* const image = fixture.image;
    constexpr int space_program = 542;
    std::array<std::byte, 0xad8> constants{};
    std::array<std::byte, 0xf0> encrypted{};
    std::array<std::byte, 8> wonder{};
    std::array<std::uintptr_t, 0x20 / sizeof(std::uintptr_t)> wonder_vtable{};
    std::array<const void*, space_program + 1> types{};
    types[space_program] = wonder.data();
    write(wonder_vtable.data(), 0x1c, garrison_true);
    write(wonder.data(), 0, wonder_vtable.data());
    write(wonder.data(), 4, space_program);

    const auto constant_owner = 0xa3a390 + 4 * 0x6eec;
    auto* const leader = image + constant_owner;
    auto* const descriptor = image + 0xa85dcc;
    std::array<std::uint8_t, 0x1c> saved_descriptor{};
    std::memcpy(saved_descriptor.data(), descriptor, saved_descriptor.size());
    const auto read_pointer = [](const void* at) {
        std::uintptr_t value{};
        std::memcpy(&value, at, sizeof value);
        return value;
    };
    const auto old_rules = read_pointer(image + 0x8061f0);
    const auto old_const_rules = read_pointer(image + 0x8061e4);
    const auto old_encrypted = read_pointer(leader + 0x6eb8);
    const auto old_conquest_flag = leader[0x6d76];
    const auto old_wonder_mark = *reinterpret_cast<const int*>(leader + 0x424);
    const auto old_object_flags = static_cast<std::uint8_t>(fixture.first[8]);
    write(descriptor, 4, space_program + 1);
    write(descriptor, 8, space_program + 1);
    write(descriptor, 0x10, types.data());
    write(image, 0x8061e4, constants.data());
    write(image, 0x8061f0, constants.data());
    write(leader, 0x6eb8, encrypted.data());
    write(leader, 0x424, 0);
    write(leader, 0x6d76, std::uint8_t{0});
    write(constants.data(), 0xa0, 6);
    write(constants.data(), 0x55c, 25);
    write(constants.data(), 0xad4, 2);
    write(encrypted.data(), 0xec, 3 ^ 0x63187);
    write(fixture.land_type.data(), 0x2ec, 4000);
    write(fixture.first_data.data(), 0x96, std::int16_t{1500});

    const auto read = rf::SimulationDispatch::read_aircraft_fuel;
    RONModBaseAircraftFuelV1 fuel{};
    require(read(&aircraft, &fuel) == RONMODBASE_READ_AIRCRAFT_FUEL_OK &&
            fuel.capacity == 4000 && fuel.consumed == 1500 && fuel.remaining == 2500 && fuel.air_recharge_per_frame == 6,
            "The live fuel query must use the native tank, consumed frames and effective recharge rule");
    write(leader, 0x6d76, std::uint8_t{1});
    write(fixture.first.data(), 8, std::uint8_t{0});
    require(read(&aircraft, &fuel) == RONMODBASE_READ_AIRCRAFT_FUEL_OK &&
            fuel.capacity == 5000 && fuel.remaining == 3500,
            "A contained aircraft must include the native Space Program range bonus");
    RONModBaseAircraftFlightV1 flight{};
    const auto read_flight = rf::SimulationDispatch::read_aircraft_flight;
    require(read_flight(&aircraft, &flight) == RONMODBASE_READ_AIRCRAFT_FUEL_UNAVAILABLE &&
            flight.fuel.capacity == 0 && flight.speed == 0,
            "An unverified speed implementation must clear the full flight sample");
    const auto original_unit = fixture.first_data;
    write(fixture.first_data.data(), 0, image + 0x7417d0);
    write(fixture.first_data.data(), 0x9a, std::int16_t{96});
    write(fixture.first_data.data(), 0x68, std::uint32_t{0x40000});
    require(read_flight(&aircraft, &flight) == RONMODBASE_READ_AIRCRAFT_FUEL_OK && flight.speed == 96 &&
            flight.fuel.capacity == 5000 && flight.fuel.remaining == 3500,
            "The speed and fuel should use the current fixed-wing aircraft in the same frame");
    std::array<std::byte, 0x10> tail{}, head{}, tail_order{}, head_order{};
    const auto* head_native = head_order.data() + 4;
    const auto* tail_native = tail_order.data() + 4;
    write(tail.data(), 4, head.data());
    write(head.data(), 4, tail.data());
    write(tail.data(), 8, tail_native);
    write(head.data(), 8, head_native);
    write(tail_order.data(), 4, image + 0x747628);
    write(head_order.data(), 4, image + 0x749608);
    write(fixture.first_data.data(), 0xcc, std::uintptr_t{17});
    write(fixture.first_data.data(), 0xd0, std::uint8_t{7});
    write(fixture.first_data.data(), 0xd4, std::uintptr_t{31});
    write(fixture.first_data.data(), 0xdc, tail.data());
    const auto saved_unit = fixture.first_data;
    require(read_flight(&aircraft, &flight) == RONMODBASE_READ_AIRCRAFT_FUEL_OK && flight.speed == 108 &&
            fixture.first_data == saved_unit,
            "The native lookup must skip form-up, use the attack speed, and leave the entire live record intact");
    write(tail_order.data(), 4, image + 0x7498f4);
    require(read_flight(&aircraft, &flight) == RONMODBASE_READ_AIRCRAFT_FUEL_OK && flight.speed == 120 &&
            fixture.first_data == saved_unit, "Guard speed must use its native flag multiplier without changing the order cursor");
    fixture.first_data = original_unit;

    write(fixture.first_data.data(), 0x96, std::int16_t{6000});
    require(read(&aircraft, &fuel) == RONMODBASE_READ_AIRCRAFT_FUEL_OK && fuel.remaining == 0,
            "Zero remaining fuel must clamp as in Vanilla");
    const RONModBaseGarrisonObjectV1 stale{aircraft.owner, aircraft.object_slot, 1};
    require(read(&stale, &fuel) == RONMODBASE_READ_AIRCRAFT_FUEL_AIRCRAFT_MISSING &&
            fuel.capacity == 0 && fuel.remaining == 0, "A stale identity must not read the new unit's fuel");
    write(fixture.land_type.data(), 0x218, 0);
    require(read(&aircraft, &fuel) == RONMODBASE_READ_AIRCRAFT_FUEL_UNSUPPORTED_TYPE && fuel.capacity == 0,
            "The aircraft fuel query must not interpret a land unit's mana as aircraft fuel");
    write(fixture.land_type.data(), 0x218, 2);
    write(fixture.first_data.data(), 0x96, std::int16_t{0});
    write(fixture.land_type.data(), 0x2ec, 0);
    write(fixture.first.data(), 8, old_object_flags);
    write(leader, 0x424, old_wonder_mark);
    write(leader, 0x6d76, old_conquest_flag);
    write(leader, 0x6eb8, old_encrypted);
    write(image, 0x8061f0, old_rules);
    write(image, 0x8061e4, old_const_rules);
    std::memcpy(descriptor, saved_descriptor.data(), saved_descriptor.size());
}

void check_simulation_city_buildings(GarrisonFixture& fixture) {
    auto* const image = fixture.image;
    auto* const city_descriptor = image + 0x809960 + 4 * 0x1c;
    auto* const city_mark = image + 0xa3a390 + 4 * 0x6eec + 0x408;
    std::array<std::byte, 0x1c> saved_descriptor{};
    std::array<std::byte, 8> saved_bounds{};
    std::memcpy(saved_descriptor.data(), city_descriptor, saved_descriptor.size());
    std::memcpy(saved_bounds.data(), image + 0x8ab300, saved_bounds.size());
    const auto saved_mark = *reinterpret_cast<const int*>(city_mark);
    relocate_fixture_operand(image, 0x742174 + 0x11c, 0x62e740);
    relocate_fixture_operand(image, 0x742174 + 0x4c, 0x472350);

    std::array<std::byte, 0x60> city_record{};
    const std::array<const void*, 2> cities{nullptr, city_record.data()};
    write(city_descriptor, 4, 2);
    write(city_descriptor, 8, 2);
    write(city_descriptor, 0x10, cities.data());
    write(city_mark, 0, 2);
    write(image, 0x8ab300, 1);
    write(image, 0x8ab304, 3);
    write(city_record.data(), 4, std::uint16_t{0x1003});
    write(city_record.data(), 6, std::int16_t{1});
    write(city_record.data(), 8, std::int16_t{1});
    write(city_record.data(), 0x5e, std::int8_t{4});
    write(city_record.data(), 0x5f, std::int8_t{3});
    auto* const center = fixture.building.data();
    auto* const neighbor = fixture.destination.data();
    write(center, 0x74, std::int16_t{2});
    write(neighbor, 0x72, std::int16_t{1});
    write(neighbor, 0x74, std::int16_t{-1});
    write(center, 0x54, 1000);
    write(neighbor, 0x54, 450);
    write(neighbor, 0x24, 50);

    const auto read = rf::SimulationDispatch::read_city_buildings;
    RONModBaseCityBuildingsHeaderV1 city{};
    std::array<RONModBaseCityBuildingV1, 2> buildings{};
    std::uint32_t count{};
    require(read(4, 1, &city, nullptr, 0, &count) == RONMODBASE_READ_CITY_BUILDINGS_OK &&
            count == 2 && city.center.object_uid == 200 && city.flags == 0x1003 && city.race == 3,
        "Read native city identity, flags, and assimilation inputs");
    buildings[0].identity.owner = -1;
    require(read(4, 1, &city, buildings.data(), 1, &count) == RONMODBASE_READ_CITY_BUILDINGS_BUFFER_TOO_SMALL &&
            count == 2 && buildings[0].identity.owner == -1, "A short buffer must not receive a partial city chain");
    require(read(4, 1, &city, buildings.data(), 2, &count) == RONMODBASE_READ_CITY_BUILDINGS_OK &&
            buildings[0].identity.object_uid == 200 && buildings[0].world_x == 128 && buildings[0].world_y == 384 &&
            buildings[0].hits == 1000 && buildings[1].identity.object_uid == 201 && buildings[1].type_index == 447 &&
            buildings[1].hits == 450 && buildings[1].damage == 50 && buildings[1].active,
        "Preserve the native chain and sample each building's live hit points and damage");
    const auto read_centers = rf::SimulationDispatch::read_simulation_city_centers;
    RONModBaseSimulationCityCenterV1 active_center{};
    active_center.city_slot = -1;
    require(read_centers(&active_center, 0, &count) == RONMODBASE_SIMULATION_UNITS_BUFFER_TOO_SMALL &&
            count == 1 && active_center.city_slot == -1, "Report the center count without writing a short buffer");
    require(read_centers(&active_center, 1, &count) == RONMODBASE_SIMULATION_UNITS_OK && count == 1 &&
            active_center.identity.object_uid == 200 && active_center.city_slot == 1 &&
            active_center.flags == 0x1003 && active_center.world_x == 128 && active_center.world_y == 384,
        "Read the live center object and border flag instead of the CityData coordinate");
    write(center, 8, std::uint8_t{0});
    require(read_centers(nullptr, 0, &count) == RONMODBASE_SIMULATION_UNITS_OK && count == 0,
        "A valid city slot with an inactive center cannot supply a patrol point");
    write(center, 8, std::uint8_t{1});
    write(neighbor, 8, std::uint8_t{0});
    require(read(4, 1, &city, buildings.data(), 2, &count) == RONMODBASE_READ_CITY_BUILDINGS_OK &&
            !buildings[1].active && !buildings[1].hits, "Inactive chain entries remain identifiable");
    write(neighbor, 0x74, std::int16_t{1});
    require(read(4, 1, &city, buildings.data(), 2, &count) == RONMODBASE_READ_CITY_BUILDINGS_INVALID_CHAIN &&
            count == 0 && city.center.object_uid == 0, "A repeated building slot must refuse the chain");
    require(read(4, 0, &city, nullptr, 0, &count) == RONMODBASE_READ_CITY_BUILDINGS_CITY_MISSING &&
            count == 0, "An empty city slot is distinct from an unavailable world");

    auto* const objects = *reinterpret_cast<std::byte* const*>(image + 0x80618c);
    const auto old_mark = *reinterpret_cast<const int*>(objects + 0x184 + 4 * sizeof(int));
    write(objects, 0x184 + 4 * sizeof(int), 3);
    std::array<std::byte, 8> oil_type{};
    write(oil_type.data(), 4, 426);
    write(neighbor, 0x18, oil_type.data());
    write(neighbor, 8, std::uint8_t{1});
    write(neighbor, 0x72, std::int16_t{-1});
    write(neighbor, 0x74, std::int16_t{-1});
    const auto read_buildings = rf::SimulationDispatch::read_simulation_buildings;
    require(read_buildings(4, -1, nullptr, 0, &count) == RONMODBASE_SIMULATION_UNITS_OK && count == 2 &&
            read_buildings(4, 426, buildings.data(), 2, &count) == RONMODBASE_SIMULATION_UNITS_OK && count == 1 &&
            buildings[0].identity.object_uid == 201 && buildings[0].type_index == 426 &&
            buildings[0].hits == 450 && buildings[0].damage == 50,
        "An oil building outside the city chain must be included with its effective native health");
    write(objects, 0x184 + 4 * sizeof(int), 2);
    require(read_buildings(4, 426, nullptr, 0, &count) == RONMODBASE_SIMULATION_UNITS_OK && count == 0,
        "The native building high-water mark bounds the owner scan");
    write(objects, 0x184 + 4 * sizeof(int), old_mark);
    write(neighbor, 0x18, fixture.building_type.data());

    write(center, 0x74, std::int16_t{-1});
    write(center, 0x54, 0);
    write(neighbor, 0x24, 0);
    write(neighbor, 0x54, 0);
    write(neighbor, 8, std::uint8_t{1});
    write(neighbor, 0x72, std::int16_t{-1});
    write(neighbor, 0x74, std::int16_t{-1});
    write(city_mark, 0, saved_mark);
    std::memcpy(image + 0x8ab300, saved_bounds.data(), saved_bounds.size());
    std::memcpy(city_descriptor, saved_descriptor.data(), saved_descriptor.size());
}

void check_filtered_simulation_units(GarrisonFixture& fixture) {
    auto* const object = fixture.first.data();
    auto* const unit = fixture.first_data.data();
    auto* const type = fixture.land_type.data();
    const auto original_object = fixture.first;
    const auto original_unit = fixture.first_data;
    const auto original_role = *reinterpret_cast<const std::uint32_t*>(type + 0x2c8);
    write(object, 8, std::uint8_t{1});
    write(object, 0x10, std::uint32_t{0x63637 ^ 128});
    write(object, 0x14, std::uint32_t{0x63637 ^ 384});
    write(type, 0x2c8, std::uint32_t{0x10000});
    const auto read = rf::SimulationDispatch::read_filtered_units;
    std::uint32_t count{};
    RONModBaseSimulationUnitV1 found{};
    require(read(4, 0, 0x10000, &found, 1, &count) == RONMODBASE_SIMULATION_UNITS_OK && !count,
        "A combat unit in the garrison must not enter the world target list");
    write(unit, 0x82, std::int16_t{-1});
    require(read(4, 0, 0x10000, &found, 1, &count) == RONMODBASE_SIMULATION_UNITS_OK &&
            count == 1 && found.object_slot == 0 && found.object_uid == 0xfffc &&
            found.type_index == 62 && found.coord_x == 128 && found.coord_y == 384,
        "Use the live world object, exact UnitData identity and native role bits");
    require(read(4, 0, 0x30000, &found, 1, &count) == RONMODBASE_SIMULATION_UNITS_OK && !count,
        "Every requested role bit must match");
    write(object, 0x10, std::uint32_t{0x63637 ^ 768});
    require(read(4, 0, 0x10000, &found, 1, &count) == RONMODBASE_SIMULATION_UNITS_OK && !count,
        "Reject an object at the exclusive world boundary");
    fixture.first = original_object;
    fixture.first_data = original_unit;
    write(type, 0x2c8, original_role);
}

void check_simulation_raid_inputs(GarrisonFixture& fixture) {
    auto* const image = fixture.image;
    auto* const opponent = image + 0xa3a390 + 5 * 0x6eec;
    const auto previous_flags = *reinterpret_cast<const int*>(opponent);
    write(opponent, 0, 5);
    write(fixture.relations[1], 0, 1);
    RONModBaseSimulationPlayersV1 players{};
    require(rf::SimulationDispatch::read_simulation_players(&players) == RONMODBASE_SIMULATION_UNITS_OK &&
            players.active_mask == ((1u << 4) | (1u << 5)) && players.human_mask == (1u << 5) &&
            players.enemy_mask[4] == (1u << 5) && players.enemy_mask[5] == (1u << 4) &&
            !players.outgoing_enemy_mask[4] && players.outgoing_enemy_mask[5] == (1u << 4),
        "Use native AI ownership and either side's war while preserving the original directional relation");
    write(fixture.relations[0], 0, 1);
    require(rf::SimulationDispatch::read_simulation_players(&players) == RONMODBASE_SIMULATION_UNITS_OK &&
            !players.enemy_mask[4] && !players.enemy_mask[5], "Mutual peace is not war");
    write(opponent, 0, previous_flags);
    write(fixture.relations[0], 0, 0);
    write(fixture.relations[1], 0, 0);

    const auto read = rf::SimulationDispatch::read_resident_units;
    std::uint32_t count{};
    RONModBaseGarrisonOccupantV1 unit{};
    require(read(5, 2, nullptr, 0, &count) == RONMODBASE_SIMULATION_UNITS_OK && count == 1 &&
            read(5, 2, &unit, 1, &count) == RONMODBASE_SIMULATION_UNITS_OK &&
            unit.owner == 5 && unit.object_slot == 0 && unit.object_uid == 50 && unit.type_index == 388,
        "An aircraft absent from the terrain lists can still be a verified resident");
    require(read(5, 0, &unit, 1, &count) == RONMODBASE_SIMULATION_UNITS_OK && count == 0,
        "An exact movement filter must omit other domains");
    const auto count_residents = rf::SimulationDispatch::count_resident_units;
    write(fixture.air_type.data(), 0x2c8, std::uint32_t{0x10000});
    require(count_residents(5, 2, 0x10000, &count) == RONMODBASE_SIMULATION_UNITS_OK && count == 1 &&
            count_residents(5, 2, 0x10001, &count) == RONMODBASE_SIMULATION_UNITS_OK && count == 0 &&
            count_residents(5, 0, 0x10000, &count) == RONMODBASE_SIMULATION_UNITS_OK && count == 0,
        "Count the contained aircraft only when both the domain and all requested native role bits match");
    write(fixture.air_type.data(), 0x2c8, std::uint32_t{});
    unit.owner = -1;
    require(read(4, -1, &unit, 0, &count) == RONMODBASE_SIMULATION_UNITS_BUFFER_TOO_SMALL &&
            count == 1 && unit.owner == -1, "A short buffer must not receive results");
    write(fixture.second_data.data(), 0x30, std::uint16_t{51});
    require(read(5, 2, &unit, 1, &count) == RONMODBASE_SIMULATION_UNITS_OK && count == 0,
        "Disagreeing object and unit UIDs must not enter the candidate list");
    write(fixture.second_data.data(), 0x30, std::uint16_t{50});

    constexpr std::array<std::uint16_t, 2> families{287, 310};
    write(fixture.air_type.data(), 0, fixture.building_type_vtable.data());
    write(fixture.air_type.data(), 0x280, static_cast<int>(families.size()));
    write(fixture.air_type.data(), 0x28c, families.data());
    const RONModBaseGarrisonObjectV1 aircraft{5, 0, 50}, stale{5, 0, 51};
    const auto match = rf::SimulationDispatch::match_resident_unit_type;
    std::uint32_t matched{};
    require(match(&aircraft, 287, &matched) == RONMODBASE_READ_GARRISON_OK && matched == 1 &&
            match(&aircraft, 304, &matched) == RONMODBASE_READ_GARRISON_OK && matched == 0 &&
            match(&aircraft, 388, &matched) == RONMODBASE_READ_GARRISON_OK && matched == 1,
        "An exact resident must match its native family and its own index, without matching an unrelated family");
    constexpr std::array<std::int32_t, 3> ordered{310, 287, 388}, unrelated{304, 305, 309};
    std::array<std::uint32_t, 3> classified{};
    write(fixture.air_type.data(), 0x2c8, std::uint32_t{0x10000});
    const auto classify = rf::SimulationDispatch::count_resident_unit_families;
    require(classify(5, 2, 0x10000, ordered.data(), 3, classified.data(), &count) == RONMODBASE_SIMULATION_UNITS_OK &&
            classified == std::array{1u, 0u, 0u} && count == 1, "A resident in overlapping native families is counted once");
    require(classify(5, 2, 0x10000, unrelated.data(), 3, classified.data(), &count) == RONMODBASE_SIMULATION_UNITS_OK &&
            classified == std::array{0u, 0u, 0u} && count == 1, "The total includes units outside the requested families");
    write(fixture.air_type.data(), 0x2c8, std::uint32_t{});
    require(match(&stale, 287, &matched) == RONMODBASE_READ_GARRISON_UNIT_MISSING && matched == 0,
        "A recycled aircraft slot must not report its new type family");
    write(fixture.air_type.data(), 0x28c, static_cast<const void*>(nullptr));
    write(fixture.air_type.data(), 0x280, 0);
    write(fixture.air_type.data(), 0, static_cast<const void*>(nullptr));
}

struct ParkedCancelCalls {
    const void* killed{};
    const void* unlinked{};
    const void* recycled{};
} parked_cancel_calls;

void __fastcall capture_current_aircraft_cancel(const std::byte* unit, void*, int mode) {
    require(mode == 0, "Cancel the native current order without special cleanup parameters");
    const auto* head = *reinterpret_cast<const std::byte* const*>(unit + 0xdc);
    const auto* tail = *reinterpret_cast<const std::byte* const*>(head + 4);
    parked_cancel_calls.killed = *reinterpret_cast<const void* const*>(tail + 8);
}

void __fastcall capture_queued_aircraft_unlink(std::byte* list, void*) {
    auto* const node = *reinterpret_cast<std::byte**>(list + 8);
    auto* const next = *reinterpret_cast<std::byte**>(node);
    auto* const prev = *reinterpret_cast<std::byte**>(node + 4);
    parked_cancel_calls.unlinked = *reinterpret_cast<const void* const*>(node + 8);
    write(prev, 0, next);
    write(next, 4, prev);
    if (*reinterpret_cast<std::byte**>(list + 0x10) == node) write(list, 0x10, next);
    write(list, 0, *reinterpret_cast<const void* const*>(next + 8));
    write(list, 4, next[0xc]);
    write(list, 8, next);
    write(list, 0xc, *reinterpret_cast<const int*>(list + 0xc) - 1);
}

void __fastcall capture_aircraft_order_recycle(void*, void*, const void* order) {
    parked_cancel_calls.recycled = order;
}

void check_parked_aircraft_cancel(GarrisonFixture& fixture) {
    const auto original = fixture.first_data;
    const auto* const image = fixture.image;
    auto* const unit = fixture.first_data.data();
    const RONModBaseGarrisonObjectV1 aircraft{4, 0, 0xfffc}, home{4, 1, 200}, target{5, 0, 50}, stale{5, 0, 51};
    constexpr unsigned patrol_order_rva = 0x748c50, strafe_order_rva = 0x747b08;
    relocate_fixture_operand(fixture.image, patrol_order_rva + 0x8c, 0x4843bc);
    relocate_fixture_operand(fixture.image, strafe_order_rva + 0x88, 0x47ff54);

    std::array<std::byte, 0x70> patrol{}, other{}, strafe{};
    std::array<std::byte, 0x10> tail{}, head{};
    const int x = 340, y = 520, other_x = 341;
    const auto init_patrol = [&](std::byte* data, const int* point_x) {
        write(data, 0x08, 1);
        write(data, 0x14, point_x);
        write(data, 0x24, 1);
        write(data, 0x30, &y);
        write(data, 0x44, -1);
        write(data, 0x48, 4);
        write(data, 0x60, image + patrol_order_rva);
        write(data, 0x64, std::uint8_t{4});
    };
    init_patrol(patrol.data(), &x);
    init_patrol(other.data(), &other_x);
    auto* const matching = patrol.data() + 0x60;
    auto* const unrelated = other.data() + 0x60;

    const auto set_queue = [&](const void* tail_order, const void* head_order = nullptr) {
        auto* const first = head_order ? head.data() : tail.data();
        write(tail.data(), 0, first);
        write(tail.data(), 4, first);
        write(tail.data(), 8, tail_order);
        write(head.data(), 0, tail.data());
        write(head.data(), 4, tail.data());
        write(head.data(), 8, head_order);
        write(unit, 0xcc, tail_order);
        write(unit, 0xd0, std::uint8_t{7});
        write(unit, 0xd4, tail.data());
        write(unit, 0xd8, head_order ? 2 : 1);
        write(unit, 0xdc, first);
    };

    const auto cancel = rf::SimulationDispatch::cancel_parked_aircraft_order;
    const RONModBaseAirborneAircraftOrderV1 world{sizeof world, RONMODBASE_AIRBORNE_AIRCRAFT_PATROL, x, y};
    parked_cancel_calls = {};
    set_queue(unrelated);
    const auto untouched = fixture.first_data;
    require(cancel(&aircraft, &world) == RONMODBASE_PARKED_AIRCRAFT_ORDER_NOT_MATCHED &&
            fixture.first_data == untouched && !parked_cancel_calls.killed,
        "Examining a different order must leave the entire unit and its order cursor unchanged");
    set_queue(matching, matching);
    require(cancel(&aircraft, &world) == RONMODBASE_PARKED_AIRCRAFT_ORDER_AMBIGUOUS &&
            !parked_cancel_calls.killed && !parked_cancel_calls.recycled,
        "Two indistinguishable orders cannot be attributed to one issuer");
    set_queue(matching, unrelated);
    require(cancel(&aircraft, &world) == RONMODBASE_PARKED_AIRCRAFT_ORDER_REMOVED &&
            parked_cancel_calls.killed == matching && !parked_cancel_calls.unlinked,
        "A matching current order uses the native single-order cancellation");
    parked_cancel_calls = {};
    set_queue(unrelated, matching);
    require(cancel(&aircraft, &world) == RONMODBASE_PARKED_AIRCRAFT_ORDER_REMOVED &&
            parked_cancel_calls.unlinked == matching && parked_cancel_calls.recycled == matching &&
            !parked_cancel_calls.killed && *reinterpret_cast<const void* const*>(unit + 0xcc) == unrelated &&
            *reinterpret_cast<const void* const*>(unit + 0xd4) == tail.data() && unit[0xd0] == std::byte{7} &&
            *reinterpret_cast<const int*>(unit + 0xd8) == 1,
        "Unlink and recycle just the queued match and preserve the unrelated current order and cursor");

    write(strafe.data(), 0x08, target.object_slot);
    write(strafe.data(), 0x0c, target.owner);
    write(strafe.data(), 0x10, static_cast<std::uint16_t>(target.object_uid));
    write(strafe.data(), 0x1c, std::uint8_t{1});
    write(strafe.data(), 0x28, home.object_slot);
    write(strafe.data(), 0x2c, home.owner);
    write(strafe.data(), 0x4c, image + strafe_order_rva);
    write(strafe.data(), 0x50, std::uint8_t{4});
    set_queue(strafe.data() + 0x4c);
    RONModBaseAirborneAircraftOrderV1 attack{sizeof attack, RONMODBASE_AIRBORNE_AIRCRAFT_ATTACK, 0, 0, &stale, &home};
    require(cancel(&aircraft, &attack) == RONMODBASE_PARKED_AIRCRAFT_ORDER_NOT_MATCHED &&
            !parked_cancel_calls.killed, "The same target slot with another UID is not the previous attack");
    attack.target = &target;
    require(cancel(&aircraft, &attack) == RONMODBASE_PARKED_AIRCRAFT_ORDER_REMOVED &&
            parked_cancel_calls.killed == strafe.data() + 0x4c, "Recognize and cancel the matching native strafe record");

    fixture.first_data = original;
}

void check_based_aircraft_attack(GarrisonFixture& fixture) {
    const auto issue = rf::SimulationDispatch::start_based_aircraft_attack;
    const RONModBaseGarrisonObjectV1 aircraft{4, 0, 0xfffc}, home{4, 1, 200}, other_home{4, 2, 201};
    const RONModBaseGarrisonObjectV1 target{5, 0, 50}, stale{5, 0, 51};
    const auto prior_target = fixture.second;
    const auto initial_orders = aircraft_transfer_call.orders;
    const auto initial_queries = aircraft_transfer_call.queries;
    write(fixture.second.data(), 8, std::uint8_t{1});
    write(fixture.second.data(), 0x10, std::uint32_t{0x63637 ^ 128});
    write(fixture.second.data(), 0x14, std::uint32_t{0x63637 ^ 384});
    require(issue(&aircraft, &home, &stale) == RONMODBASE_AIRCRAFT_PATROL_TARGET_MISSING &&
            issue(&aircraft, &other_home, &target) == RONMODBASE_AIRCRAFT_PATROL_NOT_PARKED &&
            aircraft_transfer_call.orders == initial_orders,
        "An exact target and the actual owned source must match before issuing a ground-launched strafe");
    write(fixture.first.data(), 8, std::uint8_t{0});
    require(issue(&aircraft, &home, &target) == RONMODBASE_AIRCRAFT_PATROL_ORDERED &&
            aircraft_transfer_call.orders == initial_orders + 1 && aircraft_transfer_call.queries == initial_queries &&
            aircraft_transfer_call.aircraft == fixture.first_data.data() &&
            aircraft_transfer_call.args == std::array{0, 5, 1, 4, 1, 2, 1},
        "The contained aircraft must receive the native repeat attack from its actual base through the checked issuer");
    write(fixture.first.data(), 8, std::uint8_t{1});
    fixture.second = prior_target;
}

void check_airborne_aircraft_orders(GarrisonFixture& fixture) {
    const RONModBaseGarrisonObjectV1 aircraft{4, 0, 0xfffc}, home{4, 1, 200}, target{5, 0, 50};
    const RONModBaseGarrisonObjectV1 stale_home{4, 1, 201}, stale_target{5, 0, 51};
    const auto issue = [](const auto* aircraft, const auto* order) {
        return rf::SimulationDispatch::replace_airborne_aircraft_order(aircraft, order);
    };
    RONModBaseAirborneAircraftOrderV1 order{sizeof order, RONMODBASE_AIRBORNE_AIRCRAFT_PATROL, 200, 300};
    const auto original_patrols = aircraft_patrol_call.calls;
    const auto original_strafes = aircraft_transfer_call.orders;
    const auto original_queries = aircraft_transfer_call.queries;
    RONModBaseResidentUnitLocationV1 location{};
    const auto read_location = rf::SimulationDispatch::read_resident_unit_location;
    require(read_location(&aircraft, &location) == RONMODBASE_READ_GARRISON_OK &&
            location.domain == 2 && location.contained, "Recognize the native containment flag");
    require(issue(&aircraft, &order) == RONMODBASE_AIRBORNE_AIRCRAFT_NOT_AIRBORNE,
        "An aircraft still contained in its launch building must not take an in-flight order");

    const auto prior_target = fixture.second;
    write(fixture.first_data.data(), 0x82, std::int16_t{-1});
    const auto original_aircraft = fixture.first;
    write(fixture.first.data(), 0x10, std::uint32_t{0x63637 ^ 64});
    write(fixture.first.data(), 0x14, std::uint32_t{0x63637 ^ 192});
    require(read_location(&aircraft, &location) == RONMODBASE_READ_GARRISON_OK && !location.contained &&
            location.world_x == 64 && location.world_y == 192,
        "Read the live coordinates of the verified airborne unit from the object table");
    const RONModBaseGarrisonObjectV1 stale_aircraft{4, 0, 5};
    require(read_location(&stale_aircraft, &location) == RONMODBASE_READ_GARRISON_UNIT_MISSING && !location.world_x,
        "A reused unit slot cannot impersonate the resident");
    fixture.first = original_aircraft;
    write(fixture.second.data(), 8, std::uint8_t{1});
    write(fixture.second.data(), 0x10, std::uint32_t{0x63637 ^ 128});
    write(fixture.second.data(), 0x14, std::uint32_t{0x63637 ^ 384});
    require(issue(&aircraft, &order) == RONMODBASE_AIRBORNE_AIRCRAFT_ORDERED &&
            aircraft_patrol_call.calls == original_patrols + 1 &&
            aircraft_patrol_call.aircraft == fixture.first_data.data() &&
            aircraft_patrol_call.args == std::array{200, 300, -1, 4, 1, 0},
        "An airborne patrol must use the absolute point through the shared native issuer");

    order.kind = RONMODBASE_AIRBORNE_AIRCRAFT_ATTACK;
    order.target = &stale_target;
    order.home = &home;
    require(issue(&aircraft, &order) == RONMODBASE_AIRBORNE_AIRCRAFT_TARGET_MISSING &&
            aircraft_transfer_call.orders == original_strafes, "Reject a changed target before any order replacement");
    order.target = &target;
    require(issue(&aircraft, &order) == RONMODBASE_AIRBORNE_AIRCRAFT_ORDERED &&
            aircraft_transfer_call.orders == original_strafes + 1 &&
            aircraft_transfer_call.aircraft == fixture.first_data.data() &&
            aircraft_transfer_call.args == std::array{0, 5, 1, 4, 1, 2, 1},
        "Preserve the exact attack slot, home, task, queue and repeat arguments");
    order.home = nullptr;
    require(issue(&aircraft, &order) == RONMODBASE_AIRBORNE_AIRCRAFT_ORDERED &&
            aircraft_transfer_call.orders == original_strafes + 2 &&
            aircraft_transfer_call.args == std::array{0, 5, -1, -1, 1, 2, 1},
        "Attack can leave home open for native fuel fallback");

    order.kind = RONMODBASE_AIRBORNE_AIRCRAFT_RETURN;
    order.target = nullptr;
    order.home = &stale_home;
    require(issue(&aircraft, &order) == RONMODBASE_AIRBORNE_AIRCRAFT_HOME_MISSING &&
            aircraft_transfer_call.orders == original_strafes + 2, "Reject a reused return slot");
    order.home = &home;
    require(issue(&aircraft, &order) == RONMODBASE_AIRBORNE_AIRCRAFT_ORDERED &&
            aircraft_transfer_call.orders == original_strafes + 3 && aircraft_transfer_call.queries == original_queries &&
            aircraft_transfer_call.args == std::array{-1, -1, 1, 4, 0, 2, 0},
        "Native return uses no attack target or repeat flag and keeps its fallback logic");

    const auto recall = rf::SimulationDispatch::return_idle_aircraft;
    write(fixture.first_data.data(), 0xd8, 1);
    require(recall(&aircraft, &home) == RONMODBASE_AIRBORNE_AIRCRAFT_BUSY &&
            aircraft_transfer_call.orders == original_strafes + 3, "Preserve an occupied order list");
    write(fixture.first_data.data(), 0xd8, 0);
    write(fixture.first_data.data(), 0xdc, fixture.first_data.data());
    require(recall(&aircraft, &home) == RONMODBASE_AIRBORNE_AIRCRAFT_BUSY &&
            aircraft_transfer_call.orders == original_strafes + 3, "Reject a nonempty native head even if the count is zero");
    write(fixture.first_data.data(), 0xdc, nullptr);
    require(recall(&aircraft, &home) == RONMODBASE_AIRBORNE_AIRCRAFT_ORDERED &&
            aircraft_transfer_call.orders == original_strafes + 4 &&
            aircraft_transfer_call.args == std::array{-1, -1, 1, 4, 0, 2, 0},
        "Only an idle aircraft may take the checked return path");

    write(fixture.first_data.data(), 0x82, std::int16_t{1});
    fixture.second = prior_target;
}

std::array<void*, 2> freed_gather_points{};
std::size_t freed_gather_count{};

void __cdecl record_gather_free(void* point) {
    if (freed_gather_count < freed_gather_points.size()) freed_gather_points[freed_gather_count++] = point;
}

void check_building_gather_route(GarrisonFixture& fixture) {
    constexpr RONModBaseGarrisonObjectV1 home{4, 1, 200}, stale{4, 1, 201};
    const auto clear = rf::SimulationDispatch::clear_building_gather_route;
    auto* list = fixture.building.data() + 0xbc;
    auto* image = fixture.image;
    require(clear(&stale) == RONMODBASE_BUILDING_GATHER_ROUTE_MISSING &&
            clear(&home) == RONMODBASE_BUILDING_GATHER_ROUTE_EMPTY, "Check the building UID and empty route");
    std::array<std::array<std::byte, 0x10>, 2> nodes{}, points{};
    std::array<void*, 2> recycled{};
    const auto before = aircraft_transfer_call.orders;
    freed_gather_count = 0;
    write(image, 0x88d900, recycled.data());
    write(image, 0x88d904, 2);
    write(image, 0x88d908, 0);
    for (unsigned index = 0; index < nodes.size(); ++index) {
        auto* node = nodes[index].data();
        auto* other = nodes[1 - index].data();
        write(node, 0, other);
        write(node, 4, other);
        write(node, 8, points[index].data());
        write(node, 0xc, static_cast<std::uint8_t>(index + 1));
        write(points[index].data(), 0, reinterpret_cast<std::uintptr_t>(image + 0x742168));
    }
    write(list, 0xc, 2);
    write(list, 0x10, nodes[0].data());
    write(nodes[1].data(), 8, points[0].data());
    require(clear(&home) == RONMODBASE_BUILDING_GATHER_ROUTE_UNAVAILABLE && !freed_gather_count && !recycled[0],
        "Reject duplicate native point payloads without removing any node");
    write(nodes[1].data(), 8, points[1].data());
    require(clear(&home) == RONMODBASE_BUILDING_GATHER_ROUTE_CLEARED && freed_gather_count == 2 &&
            freed_gather_points == std::array<void*, 2>{points[0].data(), points[1].data()} &&
            recycled == std::array<void*, 2>{nodes[0].data(), nodes[1].data()} &&
            clear(&home) == RONMODBASE_BUILDING_GATHER_ROUTE_EMPTY && aircraft_transfer_call.orders == before,
        "Release the matched route in order through the game's node pool and CRT without issuing any flight orders");

    const auto prior_unit = fixture.first_data;
    const auto prior_target = fixture.second;
    const auto prior_building = fixture.building;
    auto* const unit = fixture.first_data.data();
    constexpr RONModBaseGarrisonObjectV1 aircraft{4, 0, 0xfffc};
    relocate_fixture_operand(image, 0x748c50 + 0x8c, 0x4843bc);
    relocate_fixture_operand(image, 0x747b08 + 0x88, 0x47ff54);
    const auto recover = rf::SimulationDispatch::recover_building_gather_route;
    std::array<int, 2> xs{72, 480}, ys{16, 512};
    std::array<std::byte, 0x70> patrol{}, strafe{};
    std::array<std::byte, 0x10> order_node{};
    write(fixture.building.data(), 0x60, std::uint8_t{8});
    write(unit, 8, std::uint8_t{1});
    write(unit, 0x82, std::int16_t{-1});
    write(unit, 0xd8, 1);
    write(unit, 0xdc, order_node.data());
    write(order_node.data(), 0, order_node.data());
    write(order_node.data(), 4, order_node.data());
    write(order_node.data(), 8, patrol.data() + 0x60);
    write(patrol.data(), 8, 2);
    write(patrol.data(), 0x14, xs.data());
    write(patrol.data(), 0x24, 2);
    write(patrol.data(), 0x30, ys.data());
    write(patrol.data(), 0x44, home.object_slot);
    write(patrol.data(), 0x48, home.owner);
    write(patrol.data(), 0x60, image + 0x748c50);
    write(patrol.data(), 0x64, std::uint8_t{4});

    const auto match_patrol = rf::SimulationDispatch::replace_matching_aircraft_patrol;
    const auto before_patrol_probe = aircraft_patrol_call;
    const auto before_strafe_probe = aircraft_transfer_call;
    const RONModBaseAirborneAircraftOrderV1 reroute{sizeof(reroute), RONMODBASE_AIRBORNE_AIRCRAFT_PATROL,
        220, 420, nullptr, nullptr};
    const RONModBaseAirborneAircraftOrderV1 land{sizeof(land), RONMODBASE_AIRBORNE_AIRCRAFT_RETURN,
        0, 0, nullptr, &home};
    require(match_patrol(&aircraft, &home, 200, 400, &reroute) == RONMODBASE_AIRBORNE_AIRCRAFT_BUSY,
        "An exact first point does not grant ownership of a multi-point patrol");
    write(patrol.data(), 8, 1);
    write(patrol.data(), 0x24, 1);
    require(match_patrol(&aircraft, &stale, 200, 400, nullptr) == RONMODBASE_AIRBORNE_AIRCRAFT_HOME_MISSING &&
            match_patrol(&aircraft, &home, 201, 400, &land) == RONMODBASE_AIRBORNE_AIRCRAFT_BUSY &&
            match_patrol(&aircraft, &home, 200, 400, nullptr) == RONMODBASE_AIRBORNE_AIRCRAFT_ORDERED &&
            aircraft_patrol_call.calls == before_patrol_probe.calls && aircraft_transfer_call.orders == before_strafe_probe.orders,
        "A read-only check validates the exact source and point with no native writes");
    write(unit, 0xd8, 2);
    require(match_patrol(&aircraft, &home, 200, 400, &land) == RONMODBASE_AIRBORNE_AIRCRAFT_BUSY,
        "A queued order prevents replacement even if the native head matches");
    write(unit, 0xd8, 1);
    write(patrol.data(), 0x58, 1);
    require(match_patrol(&aircraft, &home, 200, 400, &reroute) == RONMODBASE_AIRBORNE_AIRCRAFT_BUSY &&
            match_patrol(&aircraft, &home, 200, 400, nullptr) == RONMODBASE_AIRBORNE_AIRCRAFT_BUSY,
        "An exact patrol already landing does not qualify as enroute or get replaced");
    write(patrol.data(), 0x58, 0);
    require(match_patrol(&aircraft, &home, 200, 400, &reroute) == RONMODBASE_AIRBORNE_AIRCRAFT_ORDERED &&
            aircraft_patrol_call.calls == before_patrol_probe.calls + 1 &&
            aircraft_patrol_call.args == std::array{220, 420, home.object_slot, home.owner, 1, 0},
        "Reroute only the matching patrol and keep its home anchor in the native issuer");
    require(match_patrol(&aircraft, &home, 200, 400, &land) == RONMODBASE_AIRBORNE_AIRCRAFT_ORDERED &&
            aircraft_transfer_call.orders == before_strafe_probe.orders + 1 &&
            aircraft_transfer_call.args == std::array{-1, -1, home.object_slot, home.owner, 0, 2, 0},
        "Complete only the matching patrol through native return to the same home");
    const auto redirect_transfer = rf::SimulationDispatch::redirect_aircraft_transfer;
    const RONModBaseGarrisonObjectV1 destination{4, 2, 201}, stale_destination{4, 2, 202};
    std::array<std::byte, 0x60> transfer{};
    write(order_node.data(), 8, transfer.data() + 0x4c);
    write(transfer.data(), 0x08, -1);
    write(transfer.data(), 0x0c, -1);
    write(transfer.data(), 0x10, std::uint16_t{0xffff});
    write(transfer.data(), 0x1c, std::uint8_t{1});
    write(transfer.data(), 0x28, destination.object_slot);
    write(transfer.data(), 0x2c, destination.owner);
    write(transfer.data(), 0x3c, 1);
    write(transfer.data(), 0x4c, image + 0x747b08);
    require(redirect_transfer(&aircraft, &home, &stale_destination, 220, 420) ==
            RONMODBASE_AIRBORNE_AIRCRAFT_TARGET_MISSING &&
            redirect_transfer(&aircraft, &home, &destination, 220, 420) == RONMODBASE_AIRBORNE_AIRCRAFT_BUSY,
        "Reject reused transfers and preserve unrelated orders without the native transfer flag");
    write(transfer.data(), 0x50, std::uint8_t{4});
    write(unit, 0xd8, 2);
    require(redirect_transfer(&aircraft, &home, &destination, 220, 420) == RONMODBASE_AIRBORNE_AIRCRAFT_BUSY,
        "Do not replace an AIRLIFT with a queued command");
    write(unit, 0xd8, 1);
    require(redirect_transfer(&aircraft, &home, &destination, 220, 420) == RONMODBASE_AIRBORNE_AIRCRAFT_ORDERED &&
            aircraft_patrol_call.calls == before_patrol_probe.calls + 2 &&
            aircraft_patrol_call.args == std::array{220, 420, home.object_slot, home.owner, 1, 0},
        "Convert only the matching transfer to a native patrol with its original source anchor");
    const auto building_location = rf::SimulationDispatch::read_building_location;
    RONModBaseWorldPointV1 point{};
    require(building_location(&home, &point) == RONMODBASE_READ_GARRISON_OK && point.x == 128 && point.y == 384 &&
        building_location(&stale, &point) == RONMODBASE_READ_GARRISON_CONTAINER_MISSING && !point.x && !point.y,
        "Only use fresh, on-map airbase coordinates when measuring the current course");
    const auto resume = rf::SimulationDispatch::resume_aircraft_transfer;
    const auto old_rules = *reinterpret_cast<const void* const*>(image + 0x8061f0);
    std::array<std::byte, 0xa4> rules{};
    write(image, 0x8061f0, rules.data());
    require(resume(&aircraft, &home, &stale_destination) == RONMODBASE_AIRBORNE_AIRCRAFT_TARGET_MISSING &&
            resume(&aircraft, &home, &destination) == RONMODBASE_AIRBORNE_AIRCRAFT_ORDERED &&
            aircraft_transfer_call.orders == before_strafe_probe.orders + 2 &&
            aircraft_transfer_call.args == std::array{-1, -1, destination.object_slot, destination.owner, 1, 2, 1},
        "Reissue only the same sole, native airborne transfer using its original destination and flags");
    write(image, 0x8061f0, old_rules);
    write(order_node.data(), 8, patrol.data() + 0x60);
    aircraft_patrol_call = before_patrol_probe;
    aircraft_transfer_call = before_strafe_probe;
    write(patrol.data(), 8, 2);
    write(patrol.data(), 0x24, 2);

    const auto refill = [&](bool attack) {
        freed_gather_count = 0;
        write(image, 0x88d908, 0);
        write(list, 0xc, 2);
        write(list, 0x10, nodes[0].data());
        for (unsigned index = 0; index < nodes.size(); ++index) {
            write(nodes[index].data(), 0, nodes[1 - index].data());
            write(nodes[index].data(), 4, nodes[1 - index].data());
            write(points[index].data(), 4, attack ? 0 : (index == 0 ? 200 : 480));
            write(points[index].data(), 8, attack ? 5 : (index == 0 ? 400 : 512));
            write(points[index].data(), 0xc, static_cast<std::uint8_t>(attack ? 3 : 0));
        }
    };
    refill(false);
    require(recover(&home, &aircraft, 1) == RONMODBASE_BUILDING_GATHER_ROUTE_CLEARED &&
            aircraft_transfer_call.orders == before, "Preserve an aircraft reserved by another operation");
    refill(false);
    ++xs[1];
    require(recover(&home, nullptr, 0) == RONMODBASE_BUILDING_GATHER_ROUTE_CLEARED &&
            aircraft_transfer_call.orders == before, "A foreign patrol with the same home and first point remains active");
    --xs[1];
    refill(false);
    write(points[1].data(), 0xc, std::uint8_t{3});
    require(recover(&home, nullptr, 0) == RONMODBASE_BUILDING_GATHER_ROUTE_CLEARED &&
            aircraft_transfer_call.orders == before, "Mixed patrol and attack points have ambiguous order provenance");
    refill(false);
    write(unit, 0xd8, 2);
    require(recover(&home, nullptr, 0) == RONMODBASE_BUILDING_GATHER_ROUTE_CLEARED &&
            aircraft_transfer_call.orders == before, "Preserve an ambiguous or multiple native order list");
    write(unit, 0xd8, 1);
    refill(false);
    require(recover(&home, nullptr, 0) == RONMODBASE_BUILDING_GATHER_ROUTE_CLEARED &&
            aircraft_transfer_call.orders == before + 1 &&
            aircraft_transfer_call.args == std::array{-1, -1, 1, 4, 0, 2, 0},
        "Return the exact anchored patrol, with relative first point and absolute second point, through Vanilla");

    refill(false);
    write(unit, 0x82, std::int16_t{1});
    std::array<int, 2> launch_slots{0, 3};
    std::array<std::byte, 0x18> launches{};
    write(launches.data(), 4, 2);
    write(launches.data(), 8, 2);
    write(launches.data(), 0x10, launch_slots.data());
    write(fixture.building.data(), 0x44, launches.data());
    parked_cancel_calls = {};
    require(recover(&home, nullptr, 0) == RONMODBASE_BUILDING_GATHER_ROUTE_CLEARED &&
            parked_cancel_calls.killed == patrol.data() + 0x60 &&
            *reinterpret_cast<const int*>(launches.data() + 4) == 1 && launch_slots[0] == 3,
        "Cancel the sole matching parked patrol and remove only that aircraft from the native launch list");

    refill(true);
    write(unit, 0x82, std::int16_t{-1});
    write(fixture.second.data(), 8, std::uint8_t{1});
    write(fixture.second.data(), 0x10, std::uint32_t{0x63637 ^ 128});
    write(fixture.second.data(), 0x14, std::uint32_t{0x63637 ^ 384});
    write(strafe.data(), 0x0c, 5);
    write(strafe.data(), 0x10, std::uint16_t{51});
    write(strafe.data(), 0x1c, std::uint8_t{1});
    write(strafe.data(), 0x28, home.object_slot);
    write(strafe.data(), 0x2c, home.owner);
    write(strafe.data(), 0x4c, image + 0x747b08);
    write(order_node.data(), 8, strafe.data() + 0x4c);
    require(recover(&home, nullptr, 0) == RONMODBASE_BUILDING_GATHER_ROUTE_CLEARED &&
            aircraft_transfer_call.orders == before + 1, "Preserve a strafe targeting a stale generation");
    refill(true);
    write(strafe.data(), 0x10, std::uint16_t{50});
    write(strafe.data(), 0x50, std::uint8_t{4});
    require(recover(&home, nullptr, 0) == RONMODBASE_BUILDING_GATHER_ROUTE_CLEARED &&
            aircraft_transfer_call.orders == before + 1, "A repeating raid order remains active at the same target");
    refill(true);
    write(strafe.data(), 0x50, std::uint8_t{0});
    require(recover(&home, nullptr, 0) == RONMODBASE_BUILDING_GATHER_ROUTE_CLEARED &&
            aircraft_transfer_call.orders == before + 2, "Return the anchored, once-only strafe for the matching current target");
    fixture.first_data = prior_unit;
    fixture.second = prior_target;
    fixture.building = prior_building;
    write(image, 0x88d900, nullptr);
    write(image, 0x88d904, 0);
    write(image, 0x88d908, 0);
}

void __stdcall check_simulation_garrison(const RONModBaseSimulationFrameV1*) {
    std::uint32_t count{};
    const auto read = rf::SimulationDispatch::read_garrison;
    require(read(4, 1, 200, nullptr, 0, &count) == RONMODBASE_READ_GARRISON_OK && count == 2,
        "Report the complete garrison length");
    std::array<RONModBaseGarrisonOccupantV1, 2> occupants{};
    occupants[0].owner = -1;
    require(read(4, 1, 200, occupants.data(), 1, &count) == RONMODBASE_READ_GARRISON_BUFFER_TOO_SMALL &&
        count == 2 && occupants[0].owner == -1, "A short buffer must not receive a partial list");
    require(read(4, 1, 200, occupants.data(), 2, &count) == RONMODBASE_READ_GARRISON_OK &&
        occupants[0].owner == 4 && occupants[0].object_slot == 0 && occupants[0].object_uid == 0xfffc &&
        occupants[0].domain == 0 && occupants[0].type_index == 62 && occupants[1].owner == 5 &&
        occupants[1].object_slot == 0 && occupants[1].domain == 2 && occupants[1].type_index == 388,
        "Read native order, repeated slot numbers across owners, unsigned UID and mixed domains");
    require(read(4, 1, 201, occupants.data(), 2, &count) == RONMODBASE_READ_GARRISON_CONTAINER_MISSING &&
        count == 0, "An object with another UID is not the container");
    auto& fixture = *garrison_fixture;
    check_simulation_city_buildings(fixture);
    check_filtered_simulation_units(fixture);
    check_simulation_raid_inputs(fixture);
    const auto read_room = rf::SimulationDispatch::read_building_garrison_room;
    RONModBaseBuildingGarrisonRoomV1 room{};
    require(read_room(4, 0, 0xfffc, &room) == RONMODBASE_READ_GARRISON_CONTAINER_MISSING,
        "A contained off-world unit is not an active building");
    require(read_room(4, 1, 200, &room) == RONMODBASE_READ_GARRISON_OK &&
        room.capacity == 150 && room.occupied == 6 && room.remaining == 144,
        "Use the original limit and native weights, including the government hero");
    const RONModBaseGarrisonObjectV1 soldier{4, 0, 0xfffc}, aircraft{5, 0, 50}, source{4, 1, 200}, destination{4, 2, 201};
    const auto garrison_building = rf::SimulationDispatch::read_unit_garrison_building;
    RONModBaseUnitGarrisonBuildingV1 holder{};
    require(garrison_building(&soldier, &holder) == RONMODBASE_READ_GARRISON_OK &&
            holder.identity.owner == 4 && holder.identity.object_slot == 1 && holder.identity.object_uid == 200 &&
            holder.type_index == 447 && holder.world_x == 128 && holder.world_y == 384,
        "An exact direct passenger resolves to the current mapped building");
    require(garrison_building(&aircraft, &holder) == RONMODBASE_READ_GARRISON_OK &&
            holder.identity.object_slot == 1 && holder.identity.owner == 4,
        "A previous passenger from another owner and domain still leads to the same building");
    const RONModBaseGarrisonObjectV1 stale_passenger{5, 0, 51};
    require(garrison_building(&stale_passenger, &holder) == RONMODBASE_READ_GARRISON_UNIT_MISSING &&
            holder.identity.object_uid == 0 && holder.type_index == 0,
        "A reused passenger slot must clear the result and refuse the query");
    write(fixture.first_data.data(), 0x82, std::int16_t{-1});
    write(fixture.first.data(), 8, std::uint8_t{1});
    require(garrison_building(&soldier, &holder) == RONMODBASE_READ_GARRISON_CONTAINER_MISSING &&
            garrison_building(&aircraft, &holder) == RONMODBASE_READ_GARRISON_NOT_BUILDING,
        "A free unit has no holder and a free transport is not a mapped building");
    write(fixture.first_data.data(), 0x82, std::int16_t{0});
    write(fixture.first_data.data(), 0xb4, std::int8_t{5});
    require(garrison_building(&aircraft, &holder) == RONMODBASE_READ_GARRISON_INVALID_CHAIN,
        "A missing forward link must fail the reverse lookup");
    write(fixture.second.data(), 0x28, std::int16_t{0});
    write(fixture.second.data(), 0x3e, std::int8_t{4});
    require(garrison_building(&aircraft, &holder) == RONMODBASE_READ_GARRISON_INVALID_CHAIN,
        "A reciprocal cycle must also fail the reverse lookup");
    write(fixture.second.data(), 0x28, std::int16_t{-1});
    write(fixture.second.data(), 0x3e, std::int8_t{0});
    write(fixture.first.data(), 8, std::uint8_t{0});
    write(fixture.first_data.data(), 0x82, std::int16_t{1});
    write(fixture.first_data.data(), 0xb4, std::int8_t{4});
    const auto check_entry = rf::SimulationDispatch::check_building_garrison;
    std::uint32_t cost{};
    require(check_entry(&soldier, &destination, &cost) == RONMODBASE_CHECK_GARRISON_OK && cost == 5,
        "A verified resident can enter an eligible building using the native incoming cost");
    require(check_entry(&soldier, &source, &cost) == RONMODBASE_CHECK_GARRISON_ALREADY_INSIDE && cost == 0,
        "A unit already present is not counted twice");
    require(check_entry(&aircraft, &destination, &cost) == RONMODBASE_CHECK_GARRISON_OWNERSHIP,
        "A different player requires mutual alliance");
    write(fixture.relations[0], 0, 2);
    require(check_entry(&aircraft, &destination, &cost) == RONMODBASE_CHECK_GARRISON_OWNERSHIP,
        "A unilateral alliance does not grant garrison access");
    write(fixture.relations[1], 0, 2);
    require(check_entry(&aircraft, &destination, &cost) == RONMODBASE_CHECK_GARRISON_UNIT_TYPE,
        "A reciprocal alliance proceeds to the native unit type restriction");
    write(fixture.passenger_vtable.data(), 8, garrison_false);
    require(check_entry(&soldier, &destination, &cost) == RONMODBASE_CHECK_GARRISON_UNIT_STATE,
        "An object rejected by the native unit predicate cannot garrison");
    write(fixture.passenger_vtable.data(), 8, garrison_true);
    write(fixture.land_type.data(), 0x40, 0);
    require(check_entry(&soldier, &destination, &cost) == RONMODBASE_CHECK_GARRISON_UNIT_TYPE,
        "Use the game type eligibility instead of allowing an arbitrary destination");
    write(fixture.land_type.data(), 0x40, 447);

    std::array<std::uintptr_t, 0x120 / sizeof(std::uintptr_t)> order_vtable{};
    std::array<std::byte, 0xc> order{}, node{};
    write(order_vtable.data(), 0x11c, garrison_special_order);
    write(order.data(), 0, order_vtable.data());
    write(order.data(), 8, 1);
    write(node.data(), 4, node.data());
    write(node.data(), 8, order.data());
    write(fixture.first_data.data(), 0xdc, node.data());
    write(fixture.first_data.data(), 0xd4, std::uintptr_t{17});
    const auto transition = check_entry(&soldier, &destination, &cost);
    std::uintptr_t cursor{};
    std::memcpy(&cursor, fixture.first_data.data() + 0xd4, sizeof cursor);
    require(transition == RONMODBASE_CHECK_GARRISON_UNIT_STATE && cursor == 17,
        "An exit order blocks preflight without moving the native order cursor");
    write(fixture.first_data.data(), 0xdc, static_cast<void*>(nullptr));

    const auto patrol = rf::SimulationDispatch::start_based_aircraft_patrol;
    require(patrol(&soldier, &source, 200, 300) == RONMODBASE_AIRCRAFT_PATROL_AIRCRAFT_MISSING,
        "A resident of unknown active status cannot start a patrol");
    write(fixture.first.data(), 8, std::uint8_t{1});
    require(patrol(&soldier, &source, 200, 300) == RONMODBASE_AIRCRAFT_PATROL_UNSUPPORTED_TYPE,
        "The fixed-wing issuer must reject a land unit");
    write(fixture.land_type.data(), 0x218, 2);
    write(fixture.land_type.data(), 4, 304);
    write(fixture.soldier_vtable.data(), 0xe8, garrison_false);
    require(patrol(&soldier, &source, 200, 300) == RONMODBASE_AIRCRAFT_PATROL_UNSUPPORTED_TYPE,
        "Do not issue the patrol to a subordinate aircraft slot");
    write(fixture.soldier_vtable.data(), 0xe8, garrison_true);
    const RONModBaseGarrisonObjectV1 stale_source{4, 1, 202};
    require(patrol(&soldier, &stale_source, 200, 300) == RONMODBASE_AIRCRAFT_PATROL_SOURCE_MISSING &&
        patrol(&soldier, &destination, 200, 300) == RONMODBASE_AIRCRAFT_PATROL_NOT_PARKED &&
        patrol(&aircraft, &source, 200, 300) == RONMODBASE_AIRCRAFT_PATROL_INVALID_ARGUMENT &&
        patrol(&soldier, &source, 768, 300) == RONMODBASE_AIRCRAFT_PATROL_INVALID_ARGUMENT &&
        aircraft_patrol_call.calls == 0, "Check the exact source, ownership and map bounds before issuing");
    require(patrol(&soldier, &source, 200, 300) == RONMODBASE_AIRCRAFT_PATROL_ORDERED &&
        aircraft_patrol_call.calls == 1 && aircraft_patrol_call.aircraft == fixture.first_data.data() &&
        aircraft_patrol_call.args == std::array{200, 300, 1, 4, 1, 0},
        "Forward only the identified plane, patrol point, based slot, owner and native option arguments");
    const auto world_patrol = rf::SimulationDispatch::start_based_aircraft_patrol_v2;
    constexpr auto world_anchor = RONMODBASE_AIRCRAFT_PATROL_ANCHOR_WORLD_POINT;
    write(fixture.first.data(), 8, std::uint8_t{0});
    require(world_patrol(&soldier, &source, 200, 300, RONMODBASE_AIRCRAFT_PATROL_ANCHOR_SOURCE) ==
                RONMODBASE_AIRCRAFT_PATROL_AIRCRAFT_MISSING &&
            world_patrol(&soldier, &source, 200, 300, 2) == RONMODBASE_AIRCRAFT_PATROL_INVALID_ARGUMENT &&
            world_patrol(&soldier, &stale_source, 200, 300, world_anchor) == RONMODBASE_AIRCRAFT_PATROL_SOURCE_MISSING &&
            world_patrol(&soldier, &destination, 200, 300, world_anchor) == RONMODBASE_AIRCRAFT_PATROL_NOT_PARKED &&
            aircraft_patrol_call.calls == 1, "Require a valid anchor and the exact physical launch building");
    write(fixture.soldier_vtable.data(), 0xe8, garrison_false);
    require(world_patrol(&soldier, &source, 200, 300, world_anchor) == RONMODBASE_AIRCRAFT_PATROL_UNSUPPORTED_TYPE &&
            aircraft_patrol_call.calls == 1, "Vanilla would redirect a subordinate's launch to its captain");
    write(fixture.soldier_vtable.data(), 0xe8, garrison_true);
    require(world_patrol(&soldier, &source, 200, 300, world_anchor) == RONMODBASE_AIRCRAFT_PATROL_ORDERED &&
            aircraft_patrol_call.calls == 2 && aircraft_patrol_call.aircraft == fixture.first_data.data() &&
            aircraft_patrol_call.args == std::array{200, 300, -1, 4, 1, 0},
        "The verified parked aircraft receives a world-point patrol through the shared native issuer");
    const auto idle_patrol = rf::SimulationDispatch::start_idle_based_aircraft_patrol;
    constexpr auto home_anchor = RONMODBASE_AIRCRAFT_PATROL_ANCHOR_SOURCE;
    write(fixture.first_data.data(), 0xd8, 1);
    require(idle_patrol(&soldier, &source, 200, 300, home_anchor) == RONMODBASE_AIRCRAFT_PATROL_BUSY &&
            aircraft_patrol_call.calls == 2, "Idle patrol must preserve the native aircraft queue");
    write(fixture.first_data.data(), 0xd8, 0);
    require(idle_patrol(&soldier, &source, 200, 300, home_anchor) == RONMODBASE_AIRCRAFT_PATROL_ORDERED &&
            aircraft_patrol_call.calls == 3 && aircraft_patrol_call.aircraft == fixture.first_data.data() &&
            aircraft_patrol_call.args == std::array{200, 300, 1, 4, 1, 0},
        "An idle, physically contained aircraft can use the anchored patrol even off the terrain lists");
    write(fixture.first.data(), 8, std::uint8_t{1});
    verify_aircraft_fuel_in_frame(fixture, soldier);
    const auto transfer = rf::SimulationDispatch::start_based_aircraft_transfer;
    const RONModBaseGarrisonObjectV1 stale_destination{4, 2, 202};
    require(transfer(&soldier, &source, &source) == RONMODBASE_AIRCRAFT_TRANSFER_INVALID_ARGUMENT &&
        transfer(&soldier, &source, &aircraft) == RONMODBASE_AIRCRAFT_TRANSFER_INVALID_ARGUMENT &&
        transfer(&soldier, &source, &stale_destination) == RONMODBASE_AIRCRAFT_TRANSFER_DESTINATION_MISSING &&
        transfer(&soldier, &destination, &source) == RONMODBASE_AIRCRAFT_TRANSFER_NOT_PARKED &&
        aircraft_transfer_call.queries == 0, "Reject stale and foreign transfer destinations before calling Vanilla");
    require(transfer(&soldier, &source, &destination) == RONMODBASE_AIRCRAFT_TRANSFER_DESTINATION_REFUSED &&
        aircraft_transfer_call.queries == 1 && aircraft_transfer_call.orders == 0,
        "An ineligible or full destination must not replace the aircraft's orders");
    aircraft_transfer_call.permit = true;
    require(transfer(&soldier, &source, &destination) == RONMODBASE_AIRCRAFT_TRANSFER_ORDERED &&
        aircraft_transfer_call.queries == 2 && aircraft_transfer_call.orders == 1 &&
        aircraft_transfer_call.destination == fixture.destination.data() &&
        aircraft_transfer_call.candidate_slot == 0 && aircraft_transfer_call.candidate_owner == 4 &&
        aircraft_transfer_call.aircraft == fixture.first_data.data() &&
        aircraft_transfer_call.args == std::array{-1, -1, 2, 4, 1, 2, 1},
        "Only the identified aircraft receives a fresh native move order to the identified building");
    const auto idle_transfer = rf::SimulationDispatch::start_idle_based_aircraft_transfer;
    write(fixture.first_data.data(), 0xd8, 1);
    require(idle_transfer(&soldier, &source, &destination) == RONMODBASE_AIRCRAFT_TRANSFER_BUSY &&
            aircraft_transfer_call.queries == 2 && aircraft_transfer_call.orders == 1,
        "An automatic transfer cannot replace another order or reach the native admission check");
    write(fixture.first_data.data(), 0xd8, 0);
    require(idle_transfer(&soldier, &source, &destination) == RONMODBASE_AIRCRAFT_TRANSFER_ORDERED &&
            aircraft_transfer_call.queries == 3 && aircraft_transfer_call.orders == 2 &&
            aircraft_transfer_call.args == std::array{-1, -1, 2, 4, 1, 2, 1},
        "An idle aircraft receives the same checked native MOVE_TO order");
    check_based_aircraft_attack(fixture);
    check_airborne_aircraft_orders(fixture);
    check_building_gather_route(fixture);
    check_parked_aircraft_cancel(fixture);
    write(fixture.land_type.data(), 4, 62);
    write(fixture.land_type.data(), 0x218, 0);
    write(fixture.first.data(), 8, std::uint8_t{0});

    write(fixture.building_type.data(), 0x2c8, 4);
    require(read_room(4, 1, 200, &room) == RONMODBASE_READ_GARRISON_OK &&
        room.capacity == 4 && room.occupied == 6 && room.remaining == 0,
        "Re-read the live limit and report an already-overfull building without underflow");
    require(check_entry(&soldier, &destination, &cost) == RONMODBASE_CHECK_GARRISON_NO_ROOM && cost == 5,
        "A single unit can require more space than an empty building offers");
    write(fixture.first_data.data(), 0x68, std::uint8_t{1});
    require(check_entry(&soldier, &destination, &cost) == RONMODBASE_CHECK_GARRISON_OK && cost == 0,
        "Honor the native zero-cost unit flag");
    write(fixture.second.data(), 0x28, std::int16_t{0});
    write(fixture.second.data(), 0x3e, std::int8_t{4});
    occupants[0].owner = -1;
    require(read(4, 1, 200, occupants.data(), 2, &count) == RONMODBASE_READ_GARRISON_INVALID_CHAIN &&
        count == 0 && occupants[0].owner == -1, "A linked cycle must not produce a partial snapshot");
    require(read_room(4, 1, 200, &room) == RONMODBASE_READ_GARRISON_INVALID_CHAIN &&
        room.capacity == 4, "Reject a malformed chain before calling the native counter");
    write(fixture.second.data(), 0x28, std::int16_t{-1});
    fixture.second_units[0] = reinterpret_cast<const void*>(2);
    require(read(4, 1, 200, occupants.data(), 2, &count) == RONMODBASE_READ_GARRISON_INVALID_CHAIN &&
        count == 0, "A recycled unit-table entry is not a native pointer");
    write(fixture.building.data(), 0x28, std::int16_t{-1});
    require(read(4, 1, 200, occupants.data(), 2, &count) == RONMODBASE_READ_GARRISON_OK &&
        count == 0, "An empty container is valid");

    fixture.second_units[0] = fixture.second_data.data();
    write(fixture.building.data(), 0x28, std::int16_t{0});
    write(fixture.second.data(), 0x28, std::int16_t{3});
    write(fixture.second.data(), 0x3e, std::int8_t{4});
    write(fixture.first_data.data(), 0x68, std::uint8_t{0});
    // Vanilla's on-map predicate returns false for a parked ground unit.
    write(fixture.passenger_vtable.data(), 0xbc, garrison_false);
    require(check_entry(&soldier, &destination, &cost) == RONMODBASE_CHECK_GARRISON_UNIT_STATE,
        "An ordinary map garrison command still rejects an off-map unit");
    const auto move = rf::SimulationDispatch::move_ground_garrison_squad;
    const RONModBaseGarrisonObjectV1 stale_destination_id{4, 2, 999};
    const RONModBaseGarrisonObjectV1 child{4, 3, 60};
    const auto read_squad = rf::SimulationDispatch::read_ground_garrison_squad;
    std::array<RONModBaseGarrisonObjectV1, 2> members{{{1, 9, 100}, {2, 8, 200}}};
    require(read_squad(&soldier, &source, nullptr, 0, &count) == RONMODBASE_READ_GARRISON_OK &&
        count == 2, "Query the number of physical squad records");
    require(read_squad(&soldier, &source, members.data(), 1, &count) == RONMODBASE_READ_GARRISON_BUFFER_TOO_SMALL &&
        count == 2 && members[0].object_uid == 100 && members[1].object_uid == 200,
        "An undersized output receives no partial squad");
    require(read_squad(&child, &source, members.data(), members.size(), &count) ==
        RONMODBASE_READ_GARRISON_SQUAD_UNAVAILABLE && count == 0 &&
        read_squad(&soldier, &stale_destination_id, nullptr, 0, &count) == RONMODBASE_READ_GARRISON_CONTAINER_MISSING,
        "Require the actual captain and the exact source identity");
    require(read_squad(&soldier, &source, members.data(), members.size(), &count) == RONMODBASE_READ_GARRISON_OK &&
        count == 2 && members[0].owner == 4 && members[0].object_slot == 0 && members[0].object_uid == 0xfffc &&
        members[1].owner == 4 && members[1].object_slot == 3 && members[1].object_uid == 60,
        "Read the captain and subordinate in squad order without the intervening allied occupant");
    count = 99;
    require(move(&soldier, &source, &stale_destination_id, &count) == RONMODBASE_MOVE_GARRISON_BUILDING_MISSING &&
        count == 0 && move(&child, &source, &destination, &count) == RONMODBASE_MOVE_GARRISON_SQUAD_MISSING,
        "An exact building identity and the squad captain are required");
    require(move(&soldier, &source, &destination, &count) == RONMODBASE_MOVE_GARRISON_NO_ROOM && count == 0,
        "Refuse a move before changing the source if native weighted capacity is too small");
    write(fixture.building_type.data(), 0x2c8, 5);
    write(fixture.second.data(), 0x28, std::int16_t{-1});
    require(move(&soldier, &source, &destination, &count) == RONMODBASE_MOVE_GARRISON_SQUAD_MISSING && count == 0,
        "Refuse a move if even one subordinate is outside the verified source chain");
    require(read_squad(&soldier, &source, members.data(), members.size(), &count) ==
        RONMODBASE_READ_GARRISON_SQUAD_UNAVAILABLE && count == 0 && members[1].object_uid == 60,
        "A missing subordinate cannot appear in a later reservation snapshot");
    write(fixture.second.data(), 0x28, std::int16_t{3});
    // Disturb only the private mapped fixture. A refused check must leave the entire squad available.
    for (const auto offset : {0x233f56, 0x246d56, 0x21d7d5}) {
        auto* byte = fixture.image + offset;
        DWORD previous{}, discarded{};
        require(VirtualProtect(byte, 1, PAGE_EXECUTE_WRITECOPY, &previous), "Prepare mapped garrison probe");
        *byte ^= 1;
        const auto result = move(&soldier, &source, &destination, &count);
        *byte ^= 1;
        require(VirtualProtect(byte, 1, previous, &discarded) && FlushInstructionCache(GetCurrentProcess(), byte, 1),
            "Restore the mapped garrison entry");
        require(result == RONMODBASE_MOVE_GARRISON_UNAVAILABLE && !count,
            "An unverified garrison entry must preserve a pending transfer");
    }
    require(move(&soldier, &source, &destination, &count) == RONMODBASE_MOVE_GARRISON_MOVED && count == 2,
        "Move the entire squad in one commit at the exact weighted limit");
    require(read(4, 1, 200, occupants.data(), 2, &count) == RONMODBASE_READ_GARRISON_OK &&
        count == 1 && occupants[0].owner == 5 && occupants[0].object_uid == 50,
        "Preserve the intervening allied occupant and repair its source backlink");
    require(read(4, 2, 201, occupants.data(), 2, &count) == RONMODBASE_READ_GARRISON_OK &&
        count == 2 && occupants[0].object_uid == 0xfffc && occupants[1].object_uid == 60 &&
        read_room(4, 2, 201, &room) == RONMODBASE_READ_GARRISON_OK && room.occupied == 5 && room.remaining == 0,
        "The native counter charges for the captain only and sees both verified destination links");
    require(move(&soldier, &source, &destination, &count) == RONMODBASE_MOVE_GARRISON_SQUAD_MISSING && count == 0 &&
        move(&soldier, &destination, &source, &count) == RONMODBASE_MOVE_GARRISON_NO_ROOM,
        "A retry cannot move stale source membership or exceed an already occupied destination");
    write(fixture.building_type.data(), 0x2c8, 6);
    require(move(&soldier, &destination, &source, &count) == RONMODBASE_MOVE_GARRISON_MOVED && count == 2,
        "Append a transferred squad after a resident of another owner");
    std::array<RONModBaseGarrisonOccupantV1, 3> combined{};
    require(read(4, 1, 200, combined.data(), combined.size(), &count) == RONMODBASE_READ_GARRISON_OK &&
        count == 3 && combined[0].owner == 5 && combined[1].object_uid == 0xfffc && combined[2].object_uid == 60,
        "Existing destination occupants retain their order");

    const auto unload = rf::SimulationDispatch::unload_ground_garrison_squad;
    auto& probe = garrison_unload_probe;
    probe = {};
    RONModBaseGroundGarrisonUnloadV1 unload_report{99, 99};
    const auto before_unload = fixture;
    require(unload(&soldier, &source, &stale_destination_id, 900, -900, &unload_report) ==
            RONMODBASE_UNLOAD_GARRISON_DESTINATION_REFUSED && !unload_report.exited && !probe.queries,
        "A reused destination slot cannot trigger either placement or native departure");
    require(unload(&soldier, &source, &destination, 900, -900, &unload_report) ==
            RONMODBASE_UNLOAD_GARRISON_DESTINATION_REFUSED && !unload_report.exited && !probe.exits && probe.queries == 1,
        "A native search failure leaves the whole squad contained even when the search wrote coordinates");
    probe.permit = true;
    require(unload(&soldier, &source, &destination, 900, -900, &unload_report) ==
            RONMODBASE_UNLOAD_GARRISON_PARTIAL && unload_report.exited == 1 && !unload_report.placed &&
            probe.exits == 1 && !probe.clears && !probe.placements,
        "The captain's zero return does not hide a follower still at the source");
    fixture = before_unload;
    probe.follower_exits = true;
    probe.fail_second_placement = true;
    require(unload(&soldier, &source, &destination, 900, -900, &unload_report) ==
            RONMODBASE_UNLOAD_GARRISON_PARTIAL && unload_report.exited == 2 && unload_report.placed == 1 &&
            probe.placements == 2 && probe.clears == 2,
        "Report the actual count when the native setter refuses one fully exited member");
    fixture = before_unload;
    probe.fail_second_placement = false;
    require(unload(&soldier, &source, &destination, 900, -900, &unload_report) ==
            RONMODBASE_UNLOAD_GARRISON_PLACED && unload_report.exited == 2 && unload_report.placed == 2 &&
            probe.placements == 4 && probe.clears == 4,
        "Place the complete physical squad and verify the resulting coordinates");
    require(unload(&soldier, &source, &destination, 900, -900, &unload_report) ==
            RONMODBASE_UNLOAD_GARRISON_SQUAD_MISSING && !unload_report.exited && probe.exits == 3,
        "A complete unload cannot be replayed against the departed squad");

    fixture = before_unload;
    probe = {};
    const auto exit_local = rf::SimulationDispatch::exit_ground_garrison_squad;
    require(exit_local(&soldier, &source, &count) == RONMODBASE_UNLOAD_GARRISON_PARTIAL && count == 1 &&
        probe.exits == 1 && !probe.queries && !probe.clears && !probe.placements,
        "Local manual exit measures partial success using only the ordinary native building exit");
    fixture = before_unload;
    probe.follower_exits = true;
    require(exit_local(&soldier, &source, &count) == RONMODBASE_UNLOAD_GARRISON_OK && count == 2 &&
        probe.exits == 2 && !probe.queries && !probe.clears && !probe.placements,
        "Local manual exit preserves native source placement and exit orders for the complete squad");

    fixture = before_unload;
    std::array<std::byte, 0x170> loss_vtable{};
    write(loss_vtable.data(), 0x158, fixture.image + 0x20eda0);
    write(loss_vtable.data(), 0x11c, fixture.image + 0x210890);
    write(loss_vtable.data(), 0x16c, fixture.image + 0x252020);
    write(fixture.first_data.data(), 0, loss_vtable.data());
    write(fixture.subordinate_data.data(), 0, loss_vtable.data());
    const auto remove = rf::SimulationDispatch::remove_ground_garrison_squad;
    removed_squad_count = 0;
    require(remove(&soldier, &stale_destination_id, &count) == RONMODBASE_UNLOAD_GARRISON_SOURCE_MISSING &&
            !count && !removed_squad_count, "A stale source cannot remove the currently garrisoned units");
    require(remove(&soldier, &source, &count) == RONMODBASE_UNLOAD_GARRISON_OK && count == 2 &&
            removed_squad_count == 2 && removed_squad_members[0] == fixture.subordinate_data.data() &&
            removed_squad_members[1] == fixture.first_data.data(),
        "Confirm native removal in reverse squad order without touching other occupants");

    fixture = before_unload;
    write(fixture.first.data(), 0, loss_vtable.data());
    write(fixture.first.data(), 0x10, 128 ^ 0x63637);
    write(fixture.first.data(), 0x14, 384 ^ 0x63637);
    write(fixture.first.data(), 0x20, 110);
    write(fixture.first.data(), 0x24, 3);
    health_ceiling_calls = 0;
    const auto limit = rf::SimulationDispatch::limit_ground_unit_health;
    require(limit(&soldier, 15) == RONMODBASE_UNLOAD_GARRISON_SQUAD_MISSING && !health_ceiling_calls,
        "Do not apply survivor damage while the unit is still in a garrison");
    write(fixture.first_data.data(), 0x82, std::int16_t{-1});
    require(limit(&soldier, 15) == RONMODBASE_UNLOAD_GARRISON_OK && health_ceiling_calls == 1 &&
            limit(&soldier, 15) == RONMODBASE_UNLOAD_GARRISON_OK && health_ceiling_calls == 1,
        "Confirm the survivor ceiling and leave already damaged units alone");
}

__declspec(naked) void finish_aircraft_continuation_fixture() {
    __asm ret
}

__declspec(naked) void invoke_patrol_continuation_fixture(void*, void*) {
    __asm {
        push ebp
        mov ebp, esp
        push offset patrol_fixture_return
        push 0
        push 1
        push 4
        push 2
        push 300
        push 200
        mov ecx, [ebp + 0x0c]
        jmp dword ptr [ebp + 8]
    patrol_fixture_return:
        pop ebp
        ret
    }
}

__declspec(naked) void invoke_strafe_continuation_fixture(void*, void*) {
    __asm {
        push ebp
        mov ebp, esp
        push offset strafe_fixture_return
        push 0
        push 2
        push 1
        push 4
        push 1
        push 5
        push 20
        mov ecx, [ebp + 0x0c]
        jmp dword ptr [ebp + 8]
    strafe_fixture_return:
        pop ebp
        ret
    }
}

void verify_aircraft_filters(rf::HookManager& manager, std::uint8_t* image, GarrisonFixture& fixture) {
    namespace orders = rf::aircraft_orders;
    auto* const unit = fixture.first_data.data();
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto finish = reinterpret_cast<std::uintptr_t>(finish_aircraft_continuation_fixture);
    const std::array continuations{
        layout_probe(image, 0x1eaeab, 10, finish),
        layout_probe(image, 0x1ea9a1, 5, finish),
    };
    manager.install("aircraft continuation fixtures", continuations);
    auto plans = orders::plans();

    auto prior = plans[0];
    prior.kind = rf::HookKind::guard;
    prior.destination = nullptr;
    prior.original_out = nullptr;
    prior.owner = "fixture";
    manager.install("prior patrol owner", std::span(&prior, 1));
    bool conflicted{};
    try { manager.install_additional("aircraft order filters", plans); }
    catch (const std::runtime_error&) { conflicted = true; }
    require(conflicted && !orders::original_patrol && !orders::original_strafe && manager.remove("prior patrol owner"),
            "A competing patrol owner must preserve both original issuers");

    // The existing boat rule has the same read dependency on the type matcher.
    auto boat_type_guard = rf::boat_collision::plans(base)[1];
    manager.install("boat matcher fixture", std::span(&boat_type_guard, 1));
    manager.install("aircraft order filters", plans);
    require(manager.remove("boat matcher fixture"), "Matching read-only type guards must coexist");
    orders::image = base;
    orders::filtered_aircraft_lines = {304};
    const auto patrol = reinterpret_cast<orders::Patrol>(image + orders::patrol_rva);
    const auto strafe = reinterpret_cast<orders::Strafe>(image + orders::strafe_rva);
    require(orders::trusted_patrol(base) == reinterpret_cast<orders::Patrol>(orders::original_patrol) &&
            orders::trusted_strafe(base) == reinterpret_cast<orders::Strafe>(orders::original_strafe),
            "Only the installed host relays may resolve to the original code");

    write(fixture.land_type.data(), 0x218, 2);
    write(fixture.land_type.data(), 4, 304);
    patrol(unit, 100, 200, 1, 4, 1, 0);
    strafe(unit, 20, 5, 1, 4, 1, 2, 0);
    require(aircraft_patrol_call.calls == 0 && aircraft_transfer_call.orders == 0,
            "An unapproved new patrol or target strafe must not reach an AI bomber");
    strafe(unit, -1, -1, 1, 4, 1, 2, 0);
    require(aircraft_transfer_call.orders == 1, "The return-to-base order must still reach Vanilla");

    invoke_patrol_continuation_fixture(image + 0x1eaea6, unit);
    invoke_strafe_continuation_fixture(image + 0x1ea99c, unit);
    require(aircraft_patrol_call.calls == 1 && aircraft_patrol_call.args == std::array{200, 300, 2, 4, 1, 0} &&
            aircraft_transfer_call.orders == 2 && aircraft_transfer_call.args == std::array{20, 5, 1, 4, 1, 2, 0},
            "Both audited native continuation calls must reach their original issuer");

    const auto previous_garrison_image = rf::garrison_rules::image;
    rf::garrison_rules::image = base;
    rf::garrison_rules::airbase_exit(unit, nullptr, 20, 5, 1, 4, 1, 2, 0);
    rf::garrison_rules::image = previous_garrison_image;
    require(aircraft_transfer_call.orders == 3 && aircraft_transfer_call.args == std::array{20, 5, 1, 4, 1, 2, 0},
            "The host ejection path must forward the order even when its caller is outside the native allow list");
    auto* owner_flags = image + 0xa3a390 + 4 * 0x6eec;
    write(owner_flags, 0, 5);
    patrol(unit, 100, 200, 1, 4, 1, 0);
    require(aircraft_patrol_call.calls == 2, "A human-owned bomber must retain normal patrol orders");
    write(owner_flags, 0, 1);
    write(fixture.land_type.data(), 0x2b4, 0x20u);
    patrol(unit, 100, 200, 1, 4, 1, 0);
    require(aircraft_patrol_call.calls == 3, "Helicopters must retain normal patrol orders");
    write(fixture.land_type.data(), 0x2b4, 0u);
    write(fixture.land_type.data(), 0x218, 0);
    write(fixture.land_type.data(), 4, 62);
    aircraft_patrol_call = {};
    aircraft_transfer_call = {};
    require(manager.remove("aircraft continuation fixtures"), "Native continuation fixtures must remain removable");
}

void verify_garrison_snapshot(rf::HookManager& manager, std::uint8_t* image) {
    GarrisonFixture fixture;
    fixture.image = image;
    garrison_fixture = &fixture;
    relocate_fixture_operand(image, 0x2231c2, 0xac5500);
    for (const auto operand : {0x70cf7, 0x70d12, 0x70d20, 0x70d6b, 0x70d86, 0x70d94})
        relocate_fixture_operand(image, operand, 0xc8d908);
    for (const auto operand : {0x70cfd, 0x70d71}) relocate_fixture_operand(image, operand, 0xc8d904);
    for (const auto operand : {0x70d17, 0x70d8b}) relocate_fixture_operand(image, operand, 0xc8d900);
    auto* const gather_free_import = image + 0x6c5500;
    DWORD previous_protection{}, discarded{};
    require(VirtualProtect(gather_free_import, sizeof(void*), PAGE_WRITECOPY, &previous_protection) != FALSE,
        "Prepare the read-only game CRT import in the mapped test");
    write(gather_free_import, 0, &record_gather_free);
    require(VirtualProtect(gather_free_import, sizeof(void*), previous_protection, &discarded) != FALSE,
        "Restore protection on the mapped import");
    const auto identity = [](void* entry, std::uint8_t owner, std::int16_t slot, std::uint16_t uid) {
        write(entry, 9, owner);
        write(entry, 0xa, slot);
        write(entry, 0x30, uid);
    };
    identity(fixture.building.data(), 4, 1, 200);
    identity(fixture.destination.data(), 4, 2, 201);
    identity(fixture.first.data(), 4, 0, 0xfffc);
    identity(fixture.first_data.data(), 4, 0, 0xfffc);
    identity(fixture.second.data(), 5, 0, 50);
    identity(fixture.second_data.data(), 5, 0, 50);
    identity(fixture.subordinate.data(), 4, 3, 60);
    identity(fixture.subordinate_data.data(), 4, 3, 60);
    write(fixture.first.data(), 0x2a, std::int16_t{-1});
    write(fixture.first.data(), 0x2c, std::int16_t{-1});
    write(fixture.subordinate.data(), 0x2a, std::int16_t{-1});
    write(fixture.subordinate.data(), 0x2c, std::int16_t{-1});
    write(fixture.subordinate.data(), 0x28, std::int16_t{-1});
    write(fixture.subordinate.data(), 0x18, fixture.land_type.data());
    write(fixture.subordinate_data.data(), 0x18, fixture.land_type.data());
    write(fixture.subordinate_data.data(), 0x82, std::int16_t{0});
    write(fixture.subordinate_data.data(), 0xb4, std::int8_t{5});
    write(fixture.first_data.data(), 0x8e, std::int16_t{-1});
    write(fixture.first_data.data(), 0x90, std::int16_t{3});
    write(fixture.subordinate_data.data(), 0x8e, std::int16_t{0});
    write(fixture.subordinate_data.data(), 0x90, std::int16_t{-1});
    write(fixture.building.data(), 8, std::uint8_t{1});
    write(fixture.destination.data(), 8, std::uint8_t{1});
    for (auto* building : {fixture.building.data(), fixture.destination.data()}) {
        write(building, 0x10, std::uint32_t{0x63637 ^ 128});
        write(building, 0x14, std::uint32_t{0x63637 ^ 384});
    }
    write(fixture.building.data(), 0x28, std::int16_t{0});
    write(fixture.building.data(), 0x3e, std::int8_t{4});
    write(fixture.first.data(), 0x28, std::int16_t{0});
    write(fixture.first.data(), 0x3e, std::int8_t{5});
    write(fixture.second.data(), 0x28, std::int16_t{-1});
    write(fixture.destination.data(), 0x28, std::int16_t{-1});
    write(fixture.building.data(), 0x72, std::int16_t{-1});
    write(fixture.destination.data(), 0x72, std::int16_t{-1});
    write(fixture.first_data.data(), 0x82, std::int16_t{1});
    write(fixture.first_data.data(), 0xb4, std::int8_t{4});
    write(fixture.second_data.data(), 0x82, std::int16_t{0});
    write(fixture.second_data.data(), 0xb4, std::int8_t{4});
    write(fixture.land_type.data(), 4, 62);
    write(fixture.land_type.data(), 0x40, 447);
    write(fixture.air_type.data(), 4, 388);
    write(fixture.air_type.data(), 0x218, 2);
    write(fixture.land_type.data(), 0x2f0, 5);
    write(fixture.air_type.data(), 0x2f0, 10);
    write(fixture.building_type.data(), 0x2c8, 150);
    write(fixture.building_type.data(), 4, 447);
    write(fixture.building_type_vtable.data(), 0x60, garrison_other_building_type);
    write(fixture.building_type_vtable.data(), 0xfc, garrison_false);
    write(fixture.passenger_vtable.data(), 8, garrison_true);
    write(fixture.passenger_vtable.data(), 0x18, garrison_true);
    write(fixture.passenger_vtable.data(), 0xe8, garrison_true);
    write(fixture.passenger_vtable.data(), 0xbc, garrison_true);
    fixture.subordinate_vtable = fixture.passenger_vtable;
    write(fixture.subordinate_vtable.data(), 0xe8, garrison_false);
    write(fixture.subordinate.data(), 0, fixture.subordinate_vtable.data());
    write(fixture.subordinate_data.data(), 0, fixture.subordinate_vtable.data());
    write(fixture.soldier_vtable.data(), 0xc8, garrison_false);
    write(fixture.hero_vtable.data(), 0xc8, garrison_true);
    write(fixture.building.data(), 0, image + 0x742174);
    write(fixture.building.data(), 0x18, fixture.building_type.data());
    write(fixture.destination.data(), 0, image + 0x742174);
    write(fixture.destination.data(), 0x18, fixture.building_type.data());
    write(fixture.building_type.data(), 0, fixture.building_type_vtable.data());
    write(fixture.first.data(), 0, fixture.passenger_vtable.data());
    write(fixture.second.data(), 0, fixture.passenger_vtable.data());
    write(fixture.first_data.data(), 0, fixture.soldier_vtable.data());
    write(fixture.second_data.data(), 0, fixture.hero_vtable.data());
    write(fixture.first.data(), 0x18, fixture.land_type.data());
    write(fixture.first_data.data(), 0x18, fixture.land_type.data());
    write(fixture.second_data.data(), 0x18, fixture.air_type.data());

    auto* const objects = image + 0x80ab70;
    std::array<std::byte, 0x1f8> saved_objects{};
    std::memcpy(saved_objects.data(), objects, saved_objects.size());
    std::array<std::byte, 0x822> game{};
    std::array<std::byte, 0x13c> world{};
    std::array<std::byte, 0x1c> cell{};
    std::array<std::uint16_t, 16> terrain{};
    write(world.data(), 0x18, 4);
    write(world.data(), 0x1c, 4);
    write(world.data(), 0x138, terrain.data());
    write(world.data(), 0, 1);
    write(world.data(), 4, 1);
    write(world.data(), 8, 1);
    write(world.data(), 0x134, cell.data());
    write(objects, 0x1f4, 1);
    const auto initialize_list = [](void* descriptor, int size, const void* const* table) {
        write(descriptor, 4, size);
        write(descriptor, 8, size);
        write(descriptor, 0x10, table);
    };
    write(objects, 0x15c + 4 * sizeof(int), 4);
    write(objects, 0x15c + 5 * sizeof(int), 1);
    initialize_list(objects + 4 + 4 * 0x1c, 4, fixture.first_objects.data());
    initialize_list(objects + 4 + 5 * 0x1c, 1, fixture.second_objects.data());
    auto* const unit_descriptors = image + 0x80aeb0 + 4 * 0x1c;
    std::array<std::byte, 0x38> saved{};
    std::memcpy(saved.data(), unit_descriptors, saved.size());
    initialize_list(unit_descriptors, 4, fixture.first_units.data());
    initialize_list(unit_descriptors + 0x1c, 1, fixture.second_units.data());
    auto* const building_types = image + 0x80aa90;
    std::array<std::byte, 0x1c> saved_building_types{};
    std::memcpy(saved_building_types.data(), building_types, saved_building_types.size());
    fixture.building_types.back() = fixture.building_type.data();
    initialize_list(building_types, static_cast<int>(fixture.building_types.size()), fixture.building_types.data());
    auto* const leaders = image + 0xa3a390;
    fixture.relations = {leaders + 5 * 0x6eec + 0x74 + 4 * sizeof(int),
                         leaders + 4 * 0x6eec + 0x74 + 5 * sizeof(int)};
    const std::array<void*, 4> leader_fields{leaders + 4 * 0x6eec + 8, leaders + 5 * 0x6eec + 8,
        fixture.relations[0], fixture.relations[1]};
    std::array<int, 4> saved_leader_fields{};
    for (std::size_t index = 0; index < leader_fields.size(); ++index)
        std::memcpy(&saved_leader_fields[index], leader_fields[index], sizeof(int));
    write(leader_fields[0], 0, 4);
    write(leader_fields[1], 0, 5);
    write(fixture.relations[0], 0, 0);
    write(fixture.relations[1], 0, 0);
    void* saved_leaders_view{};
    std::memcpy(&saved_leaders_view, image + 0x8061e0, sizeof saved_leaders_view);
    write(image, 0x8061e0, leaders);
    write(image, 0x806188, world.data());
    write(image, 0x8061ec, game.data());
    write(image, 0x80618c, objects);
    // Keep the actual guarded prologue. Restore its stack frame, then hand the
    // x86 thiscall arguments to the fixture instead of entering the order allocator.
    constexpr std::uint32_t after_patrol_prologue = 0x1e435b;
    const auto resume = reinterpret_cast<std::uintptr_t>(image + after_patrol_prologue + 11);
    const auto displacement = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&capture_aircraft_patrol) - resume);
    std::vector<std::uint8_t> redirect{0x5f, 0x5e, 0x5b, 0x8b, 0xe5, 0x5d, 0xe9, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90};
    std::memcpy(redirect.data() + 7, &displacement, sizeof displacement);
    const std::array patrol_redirect{rf::HookRequest{"patrol issuer probe", after_patrol_prologue,
        {0x89,0x5d,0xfc,0x8b,0x43,0x18,0x6a,0x00,0xf6,0x80,0xb4,0x02,0x00,0x00,0x20},
        rf::HookKind::bytes, nullptr, nullptr, "patrol_fixture", "fixture", std::move(redirect)}};
    manager.install("patrol fixture", patrol_redirect);
    aircraft_patrol_call = {};
    aircraft_transfer_call = {};
    constexpr std::uint32_t after_carry_prologue = 0x2483c9;
    constexpr std::uint32_t after_strafe_prologue = 0x1e48c8;
    const auto relative_jump = [image](std::uint32_t after_jump, auto callback) {
        return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(callback) -
            reinterpret_cast<std::uintptr_t>(image + after_jump));
    };
    const auto carry_displacement = relative_jump(after_carry_prologue + 7, &capture_aircraft_eligibility);
    const auto strafe_displacement = relative_jump(after_strafe_prologue + 9, &capture_aircraft_transfer);
    std::vector<std::uint8_t> carry_redirect{0x5f,0x5d,0xe9,0,0,0,0,0x90,0x90};
    std::vector<std::uint8_t> strafe_redirect{0x5b,0x8b,0xe5,0x5d,0xe9,0,0,0,0,0x90};
    std::memcpy(carry_redirect.data() + 3, &carry_displacement, sizeof carry_displacement);
    std::memcpy(strafe_redirect.data() + 5, &strafe_displacement, sizeof strafe_displacement);
    const std::array transfer_redirects{
        rf::HookRequest{"transfer eligibility probe", after_carry_prologue, {0x8b,0x4d,0x0c,0x0f,0xbf,0x47,0x0a,0x3b,0xd0},
            rf::HookKind::bytes, nullptr, nullptr, "transfer_fixture", "fixture", std::move(carry_redirect)},
        rf::HookRequest{"transfer issuer probe", after_strafe_prologue, {0x8b,0x5d,0x08,0x56,0x8b,0xf1,0x57,0x8b,0x7d,0x0c},
            rf::HookKind::bytes, nullptr, nullptr, "transfer_fixture", "fixture", std::move(strafe_redirect)}};
    manager.install("transfer fixture", transfer_redirects);
    auto* owner_flags = image + 0xa3a390 + 4 * 0x6eec;
    const auto original_flags = *reinterpret_cast<const int*>(owner_flags);
    write(owner_flags, 0, 1);
    verify_aircraft_filters(manager, image, fixture);
    rf::SimulationDispatch simulation;
    simulation.subscribe(check_simulation_garrison);
    const auto capture_after_prologue = [&](std::uint32_t rva, std::initializer_list<std::uint8_t> restore, auto callback) {
        const auto* from = image + rva;
        const auto length = std::max<std::size_t>(8, restore.size() + 5);
        std::vector<std::uint8_t> expected(from, from + length);
        std::vector<std::uint8_t> replacement(length, 0x90);
        std::ranges::copy(restore, replacement.begin());
        const auto jump = restore.size();
        replacement[jump] = 0xe9;
        const auto offset = relative_jump(rva + static_cast<std::uint32_t>(jump) + 5, callback);
        std::memcpy(replacement.data() + jump + 1, &offset, sizeof offset);
        return rf::HookRequest{"parked cancellation probe", rva, std::move(expected), rf::HookKind::bytes, nullptr,
            nullptr, "parked_cancel", "fixture", std::move(replacement)};
    };
    const std::array cancellation_probes{
        capture_after_prologue(0x1e2cbc, {0x8b, 0xe3, 0x5b}, &capture_current_aircraft_cancel),
        capture_after_prologue(0x6d629, {0x5f, 0x5e}, &capture_queued_aircraft_unlink),
        capture_after_prologue(0x330bb9, {0x5d}, &capture_aircraft_order_recycle)};
    manager.install("parked cancellation fixture", cancellation_probes);
    const std::array unload_probes{
        capture_after_prologue(0x217c21, {0x5f, 0x5e, 0x5b, 0x8b, 0xe5, 0x5d}, &capture_garrison_exit),
        capture_after_prologue(0x1e386c, {0x83, 0xc4, 0x04, 0x5e}, &capture_unload_clear),
        capture_after_prologue(0x1f8d2b, {0x5f, 0x5e, 0x5b, 0x8b, 0xe5, 0x5d}, &capture_unload_placement),
        capture_after_prologue(0x21de7c, {0x8b, 0xe5, 0x5d}, &capture_unload_spot),
        capture_after_prologue(0x20eda8, {0x8b, 0xe5, 0x5d}, &capture_ground_removal),
        capture_after_prologue(0x25202c, {0x5f, 0x8b, 0xe5, 0x5d}, &capture_ground_damage)};
    manager.install("garrison unload fixture", unload_probes);
    simulation.frame(reinterpret_cast<std::uintptr_t>(image), game.data());
    require(manager.remove("garrison unload fixture"), "Could not restore the mapped garrison unload entries");
    require(manager.recheck() == 0 && manager.remove("aircraft order filters") &&
            !rf::aircraft_orders::original_patrol && !rf::aircraft_orders::original_strafe,
            "The shared filter must roll back both issuers");
    rf::aircraft_orders::image = 0;
    rf::aircraft_orders::filtered_aircraft_lines.clear();
    write(owner_flags, 0, original_flags);

    auto foreign = layout_probe(image, rf::aircraft_orders::patrol_rva, 6,
        reinterpret_cast<std::uintptr_t>(finish_aircraft_continuation_fixture));
    manager.install("foreign patrol fixture", std::span(&foreign, 1));
    require(!rf::aircraft_orders::trusted_patrol(reinterpret_cast<std::uintptr_t>(image)) &&
            manager.remove("foreign patrol fixture"), "A foreign entry must not be used by validated host orders");
    require(manager.remove("parked cancellation fixture"), "Could not restore the mapped cancellation entries");
    require(manager.remove("transfer fixture"), "Could not restore the mapped aircraft transfer entries");
    require(manager.remove("patrol fixture"), "Could not restore the mapped aircraft order issuer");
    std::uint32_t count{1};
    require(rf::SimulationDispatch::read_garrison(4, 1, 200, nullptr, 0, &count) ==
        RONMODBASE_READ_GARRISON_UNAVAILABLE && count == 0, "Require the live frame callback");
    const RONModBaseGarrisonObjectV1 plane{4, 0, 0xfffc}, base{4, 1, 200};
    RONModBaseUnitGarrisonBuildingV1 holder{};
    require(rf::SimulationDispatch::read_unit_garrison_building(&plane, &holder) ==
        RONMODBASE_READ_GARRISON_UNAVAILABLE, "A physical garrison read requires the frame callback");
    RONModBaseAircraftFuelV1 fuel{};
    require(rf::SimulationDispatch::read_aircraft_fuel(&plane, &fuel) == RONMODBASE_READ_AIRCRAFT_FUEL_UNAVAILABLE,
            "A fuel read must also require a live frame callback");
    require(rf::SimulationDispatch::start_based_aircraft_patrol(&plane, &base, 200, 300) ==
        RONMODBASE_AIRCRAFT_PATROL_UNAVAILABLE, "Aircraft patrol requires a live frame callback");
    garrison_fixture = nullptr;
    for (std::size_t index = 0; index < leader_fields.size(); ++index)
        write(leader_fields[index], 0, saved_leader_fields[index]);
    write(image, 0x8061e0, saved_leaders_view);
    std::memcpy(building_types, saved_building_types.data(), saved_building_types.size());
    std::memcpy(objects, saved_objects.data(), saved_objects.size());
    std::memcpy(unit_descriptors, saved.data(), saved.size());
    for (const auto offset : {0x806188, 0x8061ec, 0x80618c}) write(image, offset, static_cast<void*>(nullptr));
}

std::array<int, 5> observed_package_steps{};
std::size_t next_package_step{};
bool package_event_fields_valid{true};
std::int32_t expected_package_admission;
rf::path_search_budget::FrameQuota package_quota{1, rf::simulation_work::admitted_frame};

void package_step(int step) noexcept {
    if (next_package_step < observed_package_steps.size())
        observed_package_steps[next_package_step++] = step;
    else
        package_event_fields_valid = false;
}

void __stdcall before_package_first(const RONModBaseCommandPackageV1* event) {
    package_event_fields_valid &= rf::simulation_work::admitted_frame() == -1 && !package_quota.charge() &&
        event->frame == 301 && event->player == 3 && event->stamp == 15 &&
        event->payload_size == 2 && event->payload && event->payload[0] == 0x6a && event->payload[1] == 0xbc;
    package_step(1);
}

void __stdcall before_package_second(const RONModBaseCommandPackageV1*) { package_step(2); }

void __fastcall native_package_probe(void* package, void*) {
    package_event_fields_valid &= rf::simulation_work::admitted_frame() == expected_package_admission &&
        package_quota.charge() == (expected_package_admission >= 0);
    package_step(3);
    write(package, 0x10, std::int16_t{});
    write(package, 0x12, std::uint8_t{0x41});
}

void __stdcall after_package_first(const RONModBaseCommandPackageV1* event) {
    const auto* native = static_cast<const std::uint8_t*>(event->native_package);
    package_event_fields_valid &= rf::simulation_work::admitted_frame() == -1 && !package_quota.charge() &&
        !event->payload && event->payload_size == 2 &&
        event->frame == 301 && native && native[0x12] == 0x41;
    package_step(4);
}

void __stdcall after_package_second(const RONModBaseCommandPackageV1*) { package_step(5); }

void check_build_package_observer(std::uintptr_t) noexcept {
    package_event_fields_valid &= rf::simulation_work::admitted_frame() == -1;
}

void verify_command_package_dispatch(rf::HookManager& manager, std::uint8_t* image) {
    rf::CommandPackageDispatch dispatch;
    const RONModBaseCommandPackageSubscriberV1 first{sizeof(first), before_package_first, after_package_first};
    const RONModBaseCommandPackageSubscriberV1 second{sizeof(second), before_package_second, after_package_second};
    dispatch.subscribe(first);
    dispatch.subscribe(second);
    dispatch.attach(reinterpret_cast<std::uintptr_t>(image));

    std::array<std::byte, 0x822> game{};
    std::array<std::byte, 0x218> package{};
    write(game.data(), 0x550, 301);
    write(image, 0x8061ec, game.data());
    auto* const entry = image + 0x54c500;
    auto* const continuation = entry + 6;
    // The audited prologue saves EBX and anchors ESP. This fixture unwinds
    // exactly that prologue and supplies one observable native delivery.
    std::array<std::uint8_t, 8> body{0x8b, 0xe3, 0x5b, 0xe9};
    const auto target = reinterpret_cast<std::uintptr_t>(native_package_probe);
    write(body.data(), 4, target - reinterpret_cast<std::uintptr_t>(continuation + body.size()));
    std::array<std::uint8_t, body.size()> saved{};
    std::memcpy(saved.data(), continuation, saved.size());
    DWORD previous{}, discarded{};
    require(VirtualProtect(continuation, body.size(), PAGE_EXECUTE_WRITECOPY, &previous) != 0,
            "Could not write mapped package body");
    std::memcpy(continuation, body.data(), body.size());
    require(VirtualProtect(continuation, body.size(), previous, &discarded) &&
            FlushInstructionCache(GetCurrentProcess(), continuation, body.size()), "Could not apply mapped package body");

    const auto base = reinterpret_cast<std::uintptr_t>(image);
    using Call = void(__thiscall*)(void*);
    const auto observe_call = [&](void* address, std::int32_t admission) {
        expected_package_admission = admission;
        package_quota.reset();
        package_event_fields_valid = true;
        next_package_step = 0;
        write(package.data(), 0, std::uint32_t{15});
        write(package.data(), 4, std::int32_t{3});
        write(package.data(), 0x10, std::int16_t{2});
        write(package.data(), 0x12, std::uint16_t{0xbc6a});
        // Pre and Post must be excluded even inside an enclosing simulation scope.
        const rf::simulation_work::Scope enclosing{base, game.data(), 301};
        reinterpret_cast<Call>(address)(package.data());
        const auto enclosing_frame = rf::simulation_work::editing(game.data()) ? -1 : 301;
        require(rf::simulation_work::admitted_frame() == enclosing_frame,
                "A package leaked its authority or lost the enclosing scope");
        require(package_event_fields_valid && package_quota.checkpoint(301).spent == (admission >= 0 ? 1u : 0u) &&
                next_package_step == 5 && observed_package_steps == std::array{1, 2, 3, 4, 5},
                "Package provenance, native payload or observer order changed");
    };
    const std::array call_sites{0x53f10du, 0x53f17au, 0x53fa46u};
    std::vector<rf::HookRequest> return_probes;
    for (const auto site : call_sites)
        return_probes.emplace_back("package return probe", site + 5, std::vector{image[site + 5]},
            rf::HookKind::bytes, nullptr, nullptr, std::string{}, std::string{}, std::vector<std::uint8_t>{0xc3});
    const auto plan = dispatch.plan();
    manager.install("shared package", std::span(&plan, 1));
    manager.install_additional("package returns", return_probes);
    observe_call(entry, -1);
    for (const auto site : call_sites) observe_call(image + site, 301);
    game[0x821] = std::byte{8};
    observe_call(image + call_sites[1], -1);
    game[0x821] = std::byte{};
    const auto bridges = rf::selection_build_capture::plans(base, {check_build_package_observer,
        nullptr, nullptr, nullptr, check_build_package_observer});
    manager.install_additional("selection package forwarding", bridges);
    observe_call(image + call_sites[1], 301);
    observe_call(image + call_sites[2], 301);
    game[0x821] = std::byte{8};
    observe_call(image + call_sites[1], -1);
    require(manager.remove("selection package forwarding") && manager.remove("package returns"),
            "Could not restore the validated native call sites");
    require(rf::simulation_work::admitted_frame() == -1, "A package leaked its frame outside native work");
    require(manager.remove("shared package") && std::equal(plan.expected.begin(), plan.expected.end(), entry),
            "Package hook must roll back to the original prologue");
    require(VirtualProtect(continuation, body.size(), PAGE_EXECUTE_WRITECOPY, &previous) != 0,
            "Could not restore mapped package body");
    std::memcpy(continuation, saved.data(), saved.size());
    require(VirtualProtect(continuation, body.size(), previous, &discarded) &&
            FlushInstructionCache(GetCurrentProcess(), continuation, body.size()), "Could not restore mapped package code");
    write(image, 0x8061ec, static_cast<void*>(nullptr));
}

void* expected_frame_self;
std::int32_t observed_work_frame;
unsigned calls_to_frame_probe;
unsigned admitted_probe_grants;
bool frame_probe_args_valid = true;
rf::path_search_budget::FrameQuota frame_work_quota{4, rf::simulation_work::admitted_frame};

void __fastcall frame_work_probe(void* self, void*) {
    frame_probe_args_valid &= self == expected_frame_self;
    observed_work_frame = rf::simulation_work::admitted_frame();
    ++calls_to_frame_probe;
    if (frame_work_quota.charge()) ++admitted_probe_grants;
}

void __fastcall frame_diplomacy_probe(void* self, void*, int player, int relation) {
    frame_probe_args_valid &= player == 4 && relation == -1;
    frame_work_probe(self, nullptr);
}

__declspec(naked) std::uintptr_t __cdecl invoke_two_stack_args(void*, void*, std::uintptr_t, std::uintptr_t) {
    __asm {
        mov edx, [esp + 4]
        mov ecx, [esp + 8]
        push dword ptr [esp + 16]
        push dword ptr [esp + 16]
        jmp edx
    }
}

void verify_native_frame_work(rf::HookManager& manager, std::uint8_t* image) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto plans = rf::SimulationDispatch::work_plans(base);
    const std::array<unsigned, plans.size()> targets{
        0x398880, 0x2ed2a0, 0x2ec6a0, 0x2ed430, 0x332700,
        0x2f3b00, 0x25dce0, 0x25db70, 0x2ed070, 0x2ec180,
    };
    std::array<std::byte, 0x822> game{};
    write(game.data(), 0x550, 301);
    write(image, 0x8061ec, game.data());
    expected_frame_self = game.data();
    const auto run = [&](unsigned site, unsigned target, const rf::HookRequest* bridge, int expected_frame) {
        const bool diplomacy = target == 0x2ec6a0;
        const auto probe = diplomacy ? reinterpret_cast<std::uintptr_t>(frame_diplomacy_probe)
                                     : reinterpret_cast<std::uintptr_t>(frame_work_probe);
        auto jump = rf::selection_call::bytes(base + target, probe);
        jump.front() = 0xe9;
        const std::array probes{
            rf::HookRequest{"observe native work", target, {image + target, image + target + jump.size()},
                rf::HookKind::bytes, nullptr, nullptr, {}, {}, std::move(jump)},
            rf::HookRequest{"return from native call", site + 5, {image[site + 5]},
                rf::HookKind::bytes, nullptr, nullptr, {}, {}, {0xc3}},
        };
        manager.install("frame work probes", probes);
        if (bridge) manager.install_additional("frame work adapter", std::span(bridge, 1));
        calls_to_frame_probe = 0;
        auto* const entry = image + site;
        if (diplomacy) invoke_two_stack_args(entry, expected_frame_self, 4, static_cast<std::uintptr_t>(-1));
        else reinterpret_cast<void(__thiscall*)(void*)>(entry)(expected_frame_self);
        require(calls_to_frame_probe == 1 && frame_probe_args_valid && observed_work_frame == expected_frame,
                "A native frame call changed its ABI, scope or number of invocations");
        require(rf::simulation_work::admitted_frame() == -1,
                "Native frame work leaked admission after returning");
        if (bridge) require(manager.remove("frame work adapter"), "Could not restore a native frame call");
        require(manager.remove("frame work probes"), "Could not remove native frame probes");
    };
    for (std::size_t i = 0; i < plans.size(); ++i) {
        const auto& plan = plans[i];
        require(plan.expected == rf::selection_call::bytes(base + plan.rva, base + targets[i]),
                "A frame adapter changed the audited native target");
        run(plan.rva, targets[i], &plan, 301);
        if (i == 1) run(0x192259, 0x551300, nullptr, -1);
    }
    require(admitted_probe_grants == 4 && frame_work_quota.checkpoint(301).spent == 4,
            "Regular frame work must share four grants and the intervening network pump must stay outside the scope");
    game[0x821] = std::byte{8};
    run(plans.front().rva, targets.front(), &plans.front(), -1);
    game[0x821] = std::byte{};
    write(game.data(), 0x550, 302);
    run(plans.back().rva, targets.back(), &plans.back(), 302);
    require(admitted_probe_grants == 5 && frame_work_quota.checkpoint(302).spent == 1 && manager.count() == 0,
            "The next frame must renew the quota and all fixture patches must be removed");
    write(image, 0x8061ec, static_cast<void*>(nullptr));
    manager.install("all frame work adapters", plans);
    require(manager.count() == plans.size() && manager.recheck() == 0 && manager.remove("all frame work adapters"),
            "The ten verified native frame calls must install and roll back together");
}

struct ScriptWorkFixture {
    std::uint8_t* image;
    const std::byte* game;
    std::int32_t admitted{};
    unsigned modal_calls{};
    unsigned native_calls{};
    bool valid{true};
    bool suspend_modal{true};
    rf::path_search_budget::FrameQuota quota{4, rf::simulation_work::admitted_frame};
};
ScriptWorkFixture* script_work_fixture;

__declspec(naked) int __cdecl invoke_script_call(void*, void*, const void*, int) {
    __asm {
        mov eax, [esp + 4]
        push dword ptr [esp + 16]
        push dword ptr [esp + 16]
        push dword ptr [esp + 16]
        jmp eax
    }
}

void record_script_modal() {
    auto& test = *script_work_fixture;
    const rf::simulation_work::Scope nested{reinterpret_cast<std::uintptr_t>(test.image), test.game, 301};
    test.valid &= rf::simulation_work::admitted_frame() == (test.suspend_modal ? -1 : 301) &&
        test.quota.charge() != test.suspend_modal;
    ++test.modal_calls;
}

int __cdecl fixture_modal_callback() { record_script_modal(); return 17; }
long __fastcall fixture_script_popup(void* popup, void*, int source, int (__cdecl* callback)()) {
    auto& test = *script_work_fixture;
    test.valid &= popup == test.game && source == 21 && callback == fixture_modal_callback;
    record_script_modal();
    return callback();
}
void __cdecl fixture_modal_idle() { record_script_modal(); }
int __fastcall fixture_script_error(void* reporter, void*, int domain, const void* message, int line,
                                    const void* file, unsigned char* ignore, int severity) {
    auto& test = *script_work_fixture;
    test.valid &= reporter == test.game && domain == 2 && message == test.game && line == 5 &&
        file == test.image && ignore && *ignore == 0 && severity == 3;
    record_script_modal();
    return 23;
}
void __fastcall fixture_script_objectives(void* dialog, void*, int mode) {
    script_work_fixture->valid &= dialog == script_work_fixture->game && mode == 7;
    record_script_modal();
}

void* __fastcall fixture_native_script_function(void* self, void*, int index, void* parameters) {
    auto& test = *script_work_fixture;
    ++test.native_calls;
    test.valid &= index == 458 && self == test.game && parameters == test.image &&
        rf::simulation_work::admitted_frame() == test.admitted && test.quota.charge() == (test.admitted >= 0);
    using Popup = long(__thiscall*)(void*, int, int (__cdecl*)());
    using Report = int(__thiscall*)(void*, int, const void*, int, const void*, unsigned char*, int);
    unsigned char ignore{};
    test.valid &= reinterpret_cast<Popup>(test.image + 0x12d970)(self, 21, fixture_modal_callback) == 17;
    reinterpret_cast<void(__cdecl*)()>(test.image + 0x1994a0)();
    test.valid &= reinterpret_cast<Report>(test.image + 0x62e550)(self, 2, self, 5, test.image, &ignore, 3) == 23;
    reinterpret_cast<void(__thiscall*)(void*, int)>(test.image + 0x3bec20)(self, 7);
    test.valid &= rf::simulation_work::admitted_frame() == test.admitted && test.quota.charge() == (test.admitted >= 0);
    return parameters;
}

int __cdecl fixture_script_runtime(void* runtime, const void* script, int count) {
    auto& test = *script_work_fixture;
    test.valid &= runtime == test.game && script == test.image && count == 0 &&
        rf::simulation_work::admitted_frame() < 0 && !test.quota.charge();
    const auto value = invoke_two_stack_args(test.image + 0x5e0685, runtime, 458,
                                             reinterpret_cast<std::uintptr_t>(test.image));
    test.valid &= value == reinterpret_cast<std::uintptr_t>(test.image) && rf::simulation_work::admitted_frame() < 0;
    return 19;
}

void verify_script_work(rf::HookManager& manager, std::uint8_t* image) {
    std::array<std::byte, 0x822> game{};
    write(game.data(), 0x550, 301);
    write(image, 0x8061ec, game.data());
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    auto plans = rf::SimulationDispatch::script_work_plans(base);
    const auto probe = [&](unsigned target, auto thunk, bool unwind) {
        std::vector<std::uint8_t> body;
        if (unwind) body = {0x8b, 0xe5, 0x5d}; // Restore the EBP frame created by each displaced prologue.
        auto branch = rf::selection_call::bytes(base + target + body.size(), reinterpret_cast<std::uintptr_t>(thunk));
        branch.front() = 0xe9;
        body.insert(body.end(), branch.begin(), branch.end());
        return rf::HookRequest{"observe native script call", target, {image + target, image + target + body.size()},
            rf::HookKind::bytes, nullptr, nullptr, {}, {}, std::move(body)};
    };
    const auto finish_at = [&](unsigned rva) {
        return rf::HookRequest{"finish native script fixture call", rva, {image[rva]},
            rf::HookKind::bytes, nullptr, nullptr, {}, {}, {0xc3}};
    };
    const std::array probes{
        probe(0x3d0e0, fixture_script_runtime, false),
        probe(0x5d5500, fixture_native_script_function, false),
        probe(0x12d975, fixture_script_popup, true),
        probe(0x1994a6, fixture_modal_idle, true),
        probe(0x62e555, fixture_script_error, true),
        probe(0x3bec25, fixture_script_objectives, true),
        finish_at(0x1920be), finish_at(0x1920fb), finish_at(0x5557dc), finish_at(0x5e068a),
    };
    manager.install("script probes", probes);
    manager.install_additional("shared script work", plans);
    ScriptWorkFixture test{image, game.data()};
    script_work_fixture = &test;
    const auto execute = [&](unsigned site, std::int32_t expected) {
        test.admitted = expected;
        test.modal_calls = test.native_calls = 0;
        test.quota.reset();
        require(invoke_script_call(image + site, game.data(), image, 0) == 19 && test.valid &&
                test.modal_calls == 5 && test.native_calls == 1 &&
                test.quota.checkpoint(301).spent == (expected < 0 ? 0u : 2u) && rf::simulation_work::admitted_frame() < 0,
                "Script argument forwarding, modal suspension or quota admission changed");
    };
    execute(0x1920b6, 301);
    execute(0x1920f3, 301);
    execute(0x5557d4, -1);
    game[0x821] = std::byte{8};
    execute(0x1920b6, -1);
    game[0x821] = std::byte{};
    test.suspend_modal = false;
    reinterpret_cast<void(__cdecl*)()>(image + 0x1994a0)();
    require(test.valid && test.quota.checkpoint(301).spent == 1,
            "An ordinary top-level UI pump suppressed a newly admitted native frame");
    script_work_fixture = nullptr;
    write(image, 0x8061ec, static_cast<void*>(nullptr));
    require(manager.remove("shared script work") && manager.remove("script probes") && manager.count() == 0,
            "Script work plans did not roll back cleanly");
}

struct RecoveryStream {
    void* gzip{}; // The current native stream uses the plain-file seek convention.
    std::span<const std::uint8_t> bytes;
    int position{};
    int native_error{};
    int after_native{};
};

struct RecoveryFixture {
    std::uint8_t* image;
    rf::path_search_budget::FrameQuota* quota;
    RecoveryStream first{};
    RecoveryStream later{};
    int first_status{};
    int later_status{};
    unsigned restored_spent{};
    std::optional<rf::object_capacity::Layout> first_published;
    std::optional<rf::object_capacity::Layout> later_published;
    int donor_save_status{};
    unsigned donor_saves{};
    unsigned opened_sources{};
};
RecoveryFixture* recovery_fixture;

__declspec(naked) int __cdecl invoke_loader_call(void*, void*, RecoveryStream*) {
    __asm {
        mov edx, [esp + 4]
        mov ecx, [esp + 8]
        push dword ptr [esp + 12]
        jmp edx
    }
}

int __fastcall fixture_stream_tell(RecoveryStream* stream, void*) { return stream->position; }
int __fastcall fixture_stream_seek(RecoveryStream* stream, void*, int position, int) {
    stream->position = position;
    return 0;
}
int __fastcall fixture_stream_read(RecoveryStream* stream, void*, void* bytes, int count) {
    const auto remaining = stream->bytes.size() - static_cast<std::size_t>(stream->position);
    const auto length = std::min(static_cast<std::size_t>(count), remaining);
    if (length) std::memcpy(bytes, stream->bytes.data() + stream->position, length);
    stream->position += static_cast<int>(length);
    return static_cast<int>(length);
}

int __fastcall fixture_native_load(void*, void*, RecoveryStream* stream) {
    const auto base = reinterpret_cast<std::uintptr_t>(recovery_fixture->image);
    const rf::simulation_work::Scope nested{base, rf::simulation_work::live_game(base), 301};
    require(rf::simulation_work::admitted_frame() == -1, "Native reconstruction allowed nested work to spend the quota");
    if (stream->after_native) stream->position = stream->after_native;
    return stream->native_error;
}
int __fastcall fixture_startup_loader(void* self, void*, RecoveryStream* stream) {
    return invoke_loader_call(recovery_fixture->image + 0x1a7595, self, stream);
}
void __fastcall fixture_recovery_game(void* game, void*) {
    auto& test = *recovery_fixture;
    const auto* owner = rf::object_capacity::FreshInitialization::for_image(reinterpret_cast<std::uintptr_t>(test.image));
    test.first_status = invoke_loader_call(test.image + 0x184ba6, game, &test.first);
    if (owner) test.first_published = owner->active_layout();
    test.restored_spent = test.quota->checkpoint(301).spent;
    test.later_status = invoke_loader_call(test.image + 0x184ba6, game, &test.later);
    if (owner) test.later_published = owner->active_layout();
}

__declspec(naked) int __cdecl invoke_recovery_file(void*, void*, const void*, int) {
    __asm {
        mov edx, [esp + 4]
        mov ecx, [esp + 8]
        push dword ptr [esp + 16]
        push dword ptr [esp + 16]
        jmp edx
    }
}

__declspec(naked) int __cdecl invoke_recovery_send(void*, void*, const void*, int, int, void*) {
    __asm {
        mov edx, [esp + 4]
        mov ecx, [esp + 8]
        push dword ptr [esp + 24]
        push dword ptr [esp + 24]
        push dword ptr [esp + 24]
        push dword ptr [esp + 24]
        jmp edx
    }
}

int __fastcall fixture_donor_save(void* save, void*, const void* filename, int overwrite) {
    auto& test = *recovery_fixture;
    require(save == &test && filename == &test.first && overwrite == 1, "Donor save arguments changed");
    ++test.donor_saves;
    return test.donor_save_status;
}

int __fastcall fixture_transfer_open(void* file, void*, const void* filename, int mode) {
    auto& test = *recovery_fixture;
    require(file == &test && (filename == &test.first || filename == &test.later) && mode == 0,
            "Native source open arguments changed");
    ++test.opened_sources;
    return 0;
}

int __fastcall fixture_donor_send(void* transfer, void*, const void* filename, int option, int flags, void* peers) {
    auto& test = *recovery_fixture;
    require(transfer == &test && filename == &test.first && option == 17 && flags == 31 && peers == test.image,
            "Donor send arguments changed");
    require(invoke_recovery_file(test.image + 0x53976f, &test, &test.later, 0) == 0,
            "Unrelated transfer open was refused");
    return invoke_recovery_file(test.image + 0x53976f, &test, filename, 0);
}

void verify_mandatory_recovery_checkpoint(rf::HookManager& manager, std::uint8_t* image) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    std::array<std::byte, 0x822> game{};
    write(game.data(), 0x550, 301);
    write(image, 0x8061ec, game.data());
    rf::SimulationStateDispatch dispatch;
    using namespace rf::path_search_budget;
    FrameQuota quota{4, rf::simulation_work::admitted_frame};
    (void)plans(base);
    attach(250, 250, &quota);
    dispatch.subscribe(quota_state_id, quota_state,
        rf::SimulationStateDispatch::CheckpointRequirement::required_for_recovery);
    dispatch.attach(base);

    const auto load_plan = dispatch.plans(base)[1];
    const auto recovery_plans = dispatch.recovery_plans(base);
    const auto jump = [&](unsigned target, auto probe) {
        auto bytes = rf::selection_call::bytes(base + target, reinterpret_cast<std::uintptr_t>(probe));
        bytes.front() = 0xe9;
        return rf::HookRequest{"observe recovery native call", target, {image + target, image + target + bytes.size()},
            rf::HookKind::bytes, nullptr, nullptr, {}, {}, std::move(bytes)};
    };
    const auto finish_at = [&](unsigned site) {
        return rf::HookRequest{"finish recovery fixture call", site + 5, {image[site + 5]},
            rf::HookKind::bytes, nullptr, nullptr, {}, {}, {0xc3}};
    };
    const std::array probes{jump(0x184590, fixture_recovery_game), jump(0x1a72f0, fixture_startup_loader),
        jump(0x1a6e30, fixture_native_load), jump(0x63a5a0, fixture_stream_tell),
        jump(0x63a560, fixture_stream_seek), jump(0x63a650, fixture_stream_read),
        jump(0x1a8220, fixture_donor_save), jump(0x5396e0, fixture_donor_send), jump(0x62dcd0, fixture_transfer_open),
        finish_at(0x186e56), finish_at(0x184ba6), finish_at(0x1a7595),
        finish_at(0x53ecbf), finish_at(0x53ecd9), finish_at(0x53976f)};
    manager.install("recovery fixture probes", probes);
    manager.install_additional("shared reconstruction", std::span(&load_plan, 1));
    manager.install_additional("mark recovery checkpoint", recovery_plans);

    RecoveryFixture fixture{image, &quota};
    recovery_fixture = &fixture;
    const rf::simulation_work::Scope caller{base, game.data(), 301};
    require(quota.charge() && quota.charge() && quota.charge(), "Could not spend the original frame quota");
    const auto payload = dispatch.encode();
    std::vector<std::uint8_t> checkpoint{'R', 'O', 'N', 'M', 'O', 'D', 'S', 1, 0, 0, 0, 0};
    write(checkpoint.data(), 8, static_cast<std::uint32_t>(payload.size()));
    checkpoint.insert(checkpoint.end(), payload.begin(), payload.end());
    const auto native_run = reinterpret_cast<void(__thiscall*)(void*)>(image + 0x186e56);
    quota.reset();
    fixture.first = {nullptr, checkpoint};
    native_run(game.data());
    require(fixture.first_status == 0 && fixture.restored_spent == 3 &&
            fixture.first.position == static_cast<int>(checkpoint.size()) &&
            fixture.later_status == 0 && fixture.later.position == 0,
            "A valid recovery must accept its checkpoint and a later normal load must remain legacy-compatible");

    // Another provider is present, but the quota record required on recovery is missing.
    const std::array<std::uint8_t, 23> other_checkpoint{
        'R','O','N','M','O','D','S',1,11,0,0,0, 1,'a',1,0,0,0,1,0,0,0,99,
    };
    fixture.first = {nullptr, other_checkpoint};
    native_run(game.data());
    require(fixture.first_status != 0 && fixture.later_status == 0,
            "An unrelated save record passed the recovery gate or affected the following load");
    fixture.first = {};
    native_run(game.data());
    require(fixture.first_status != 0 && fixture.later_status == 0 &&
            invoke_loader_call(image + 0x184ba6, game.data(), &fixture.later) == 0,
            "A missing recovery extension passed or poisoned a regular old save");
    auto corrupt = checkpoint;
    corrupt.back() ^= 0x80;
    fixture.first = {nullptr, corrupt};
    native_run(game.data());
    require(fixture.first_status != 0 && fixture.later_status == 0, "A corrupt recovery checkpoint passed validation");
    fixture.first = {nullptr, checkpoint, 0, 5};
    native_run(game.data());
    require(fixture.first_status == 5 && fixture.later_status == 0 && !fixture.first.position,
            "A native load failure was overwritten or read a mod checkpoint");
    require(rf::simulation_work::admitted_frame() == 301, "A load did not restore its surrounding scope");

    const auto donor_save = [&] { return invoke_recovery_file(image + 0x53ecbf, &fixture, &fixture.first, 1); };
    const auto donor_send = [&] {
        return invoke_recovery_send(image + 0x53ecd9, &fixture, &fixture.first, 17, 31, image);
    };
    fixture.donor_save_status = 2;
    require(donor_save() == 2 && donor_send() == 1 && fixture.opened_sources == 1,
            "A failed donor save allowed the old source file to open");
    require(invoke_recovery_file(image + 0x53976f, &fixture, &fixture.first, 0) == 0 &&
            fixture.opened_sources == 2, "A later ordinary transfer inherited a donor failure");
    fixture.donor_save_status = 0;
    require(donor_save() == 0 && donor_send() == 0 && fixture.opened_sources == 4,
            "A successful donor save did not use the normal source open");

    {
        using namespace rf::object_capacity;
        FreshInitialization owner;
        require(owner.attach(base, manager, "mark recovery checkpoint", {15000, 3000}),
                "Attach recovery to a host configured for future expanded worlds");
        auto stock = make_save_layout_prefix(16, {}, 3000);
        const auto checkpoint_offset = static_cast<int>(stock.bytes.size());
        auto checkpoint_save = stock.bytes;
        checkpoint_save.insert(checkpoint_save.end(), checkpoint.begin(), checkpoint.end());
        fixture.first = {nullptr, checkpoint_save, 4, 0, checkpoint_offset};
        fixture.later = {nullptr, stock.bytes, 4, 0, checkpoint_offset};
        native_run(game.data());
        require(fixture.first_status == 0 && fixture.restored_spent == 3 && fixture.later_status == 0 &&
                fixture.first_published == Layout{} && fixture.later_published == Layout{},
                "Recover the previous stock layout and publish it only after the checkpoint loads");

        auto bad_checkpoint = checkpoint_save;
        bad_checkpoint.pop_back();
        fixture.first = {nullptr, bad_checkpoint, 4, 0, checkpoint_offset};
        fixture.later = {nullptr, stock.bytes, 4, 0, checkpoint_offset};
        native_run(game.data());
        require(fixture.first_status == 1 && !fixture.first_published && fixture.later_status == 0 &&
                fixture.later_published == Layout{},
                "A failed host checkpoint leaves the layout unavailable until a later valid load");

        auto expanded = make_save_layout_prefix(16, {15000, 3000}, 18000);
        fixture.first = {nullptr, expanded.bytes, 4, 5, 0};
        fixture.later = {nullptr, stock.bytes, 4, 0, checkpoint_offset};
        native_run(game.data());
        require(fixture.first_status == 6 && fixture.first.position == 4 && fixture.later_status == 0 &&
                fixture.first_published == Layout{},
                "Refuse a different donor partition without invalidating the current layout");

        auto unsupported_save = make_save_layout_prefix(16, {15000, 3000}, 18000);
        unsupported_save.bytes[unsupported_save.bytes.size() - 31] = 0x08;
        fixture.first = {nullptr, checkpoint_save, 4, 0, checkpoint_offset};
        fixture.later = {nullptr, unsupported_save.bytes, 4, 5, 0};
        native_run(game.data());
        require(fixture.first_status == 0 && fixture.later_status == 6 && fixture.later.position == 4 &&
                fixture.later_published == Layout{},
            "A regular unsupported wide save is refused before its native loader while retaining the admitted world");

        constexpr unsigned object_slot = 0x80618c, ends_slot = 0x806190, starts_slot = 0x806198;
        constexpr unsigned starts_rva = 0x8ab2fc, ends_rva = 0x8ab2f0;
        std::array<std::byte, 0x1f8> objects{};
        constexpr std::array slots{object_slot, ends_slot, starts_slot};
        std::array<std::uintptr_t, slots.size()> old_slots{};
        std::array<int, 6> old_bounds{};
        for (std::size_t i = 0; i < slots.size(); ++i)
            std::memcpy(&old_slots[i], image + slots[i], sizeof(old_slots[i]));
        std::memcpy(old_bounds.data(), image + ends_rva, sizeof(old_bounds));
        write(objects.data(), 0x1f4, 1);
        write(image, object_slot, objects.data());
        write(image, starts_slot, base + starts_rva);
        write(image, ends_slot, base + ends_rva);
        write(image, starts_rva, std::array{0, 2000, 3000});
        write(image, ends_rva, std::array{2000, 3000, 3000});
        const auto saves = fixture.donor_saves;
        const auto sources = fixture.opened_sources;
        write(game.data(), 0x6c0, 3001);
        require(donor_save() == 1 && donor_send() == 1 && fixture.donor_saves == saves &&
                fixture.opened_sources == sources + 1,
                "Reject an incoherent donor before writing or reopening the recovery file");
        write(game.data(), 0x6c0, 3000);
        require(donor_save() == 0 && donor_send() == 0 && fixture.donor_saves == saves + 1 &&
                fixture.opened_sources == sources + 3,
                "A repaired donor layout can save and transfer normally on the next attempt");
        for (std::size_t i = 0; i < slots.size(); ++i) write(image, slots[i], old_slots[i]);
        write(image, ends_rva, old_bounds);
    }

    recovery_fixture = nullptr;
    attach(0, 0);
    write(image, 0x8061ec, static_cast<void*>(nullptr));
    require(manager.remove("mark recovery checkpoint") && manager.remove("shared reconstruction") &&
            manager.remove("recovery fixture probes") && manager.count() == 0,
            "Recovery checkpoint plans did not roll back cleanly");
}

struct CaravanBudgetFixture {
    std::uint8_t* image;
    std::uint32_t expected_slice{3200};
    std::uint32_t final_work{};
    std::uint32_t exit_site{0x28609c};
    int index{0};
};
CaravanBudgetFixture* caravan_budget_fixture;

__declspec(naked) int __cdecl invoke_caravan_search(void*, void*, void*, int) {
    __asm {
        mov edx, [esp + 4]
        mov ecx, [esp + 8]
        mov eax, [esp + 16]
        push 4
        push eax
        push 33
        push 55
        push 66
        push 77
        push dword ptr [esp + 36]
        jmp edx
    }
}

__declspec(naked) int __cdecl invoke_caravan_comparison(void*, std::uint32_t) {
    __asm {
        push ebp
        mov ebp, esp
        sub esp, 0x28
        mov ecx, [ebp + 0xc]
        mov [ebp - 0x28], ecx
        jmp dword ptr [ebp + 8]
    }
}

__declspec(naked) int caravan_cmp_expands() {
    __asm { xor eax, eax }
    __asm { mov esp, ebp }
    __asm { pop ebp }
    __asm { ret }
}

__declspec(naked) int caravan_cmp_defers() {
    __asm { mov eax, 1 }
    __asm { mov esp, ebp }
    __asm { pop ebp }
    __asm { ret }
}

__declspec(naked) int caravan_cmp_completes() {
    __asm { mov eax, 2 }
    __asm { mov esp, ebp }
    __asm { pop ebp }
    __asm { ret }
}

__declspec(naked) int __cdecl invoke_caravan_exit(void*, std::uint32_t, bool) {
    __asm {
        mov edx, [esp + 4]
        mov eax, [esp + 8]
        movzx ecx, byte ptr [esp + 12]
        push 0
        push 0
        push 0
        push 0
        push 0
        push 0
        push 0
        call enter_native_exit
        ret
    enter_native_exit:
        push ebp
        mov ebp, esp
        sub esp, 0x28
        mov [ebp - 0x28], eax
        mov eax, fs:[0]
        mov [ebp - 0xc], eax
        push ebx
        test ecx, ecx
        jz restore_native_seh
        push esi
        push edi
    restore_native_seh:
        mov eax, 13
        jmp edx
    }
}

int __fastcall fixture_caravan_search(void* finder, void*, void* route, int from, int from_owner, int to, int to_owner,
                                     int index, int player) {
    const auto& test = *caravan_budget_fixture;
    require(finder == &test && route == test.image && from == 77 && from_owner == 66 && to == 55 && to_owner == 33 &&
            index == test.index && player == 4, "Caravan search receiver or stack arguments changed");
    const auto compare = [&](unsigned rva, unsigned work) { return invoke_caravan_comparison(test.image + rva, work); };
    require(compare(0x285d44, test.expected_slice - 1) == 0 &&
            compare(0x285d44, test.expected_slice) == 1 &&
            compare(0x2860af, test.expected_slice - 1) == 2 &&
            compare(0x2860af, test.expected_slice) == 1, "The original signed branches used the wrong slice");
    return invoke_caravan_exit(test.image + test.exit_site, test.final_work, test.exit_site != 0x2862ea);
}

void verify_caravan_search_budget(rf::HookManager& manager, std::uint8_t* image) {
    using namespace rf::caravan_search_budget;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto redirect = [&](std::uint32_t target, auto callback) {
        auto bytes = rf::selection_call::bytes(base + target, reinterpret_cast<std::uintptr_t>(callback));
        bytes.front() = 0xe9;
        return rf::HookRequest{"observe caravan fixture call", target, {image + target, image + target + bytes.size()},
                               rf::HookKind::bytes, nullptr, nullptr, {}, {}, std::move(bytes)};
    };
    const std::array probes{
        redirect(0x285990, fixture_caravan_search),
        redirect(0x285d51, caravan_cmp_expands),
        redirect(0x2860bc, caravan_cmp_defers),
        redirect(0x286203, caravan_cmp_completes),
        rf::HookRequest{"finish fixture road call", 0x288de8, {image[0x288de8]}, rf::HookKind::bytes,
                        nullptr, nullptr, {}, {}, {0xc3}},
    };
    const auto budget_plans = plans(base);
    manager.install("caravan fixture probes", probes);
    manager.install_additional("shared caravan quota", budget_plans);
    FrameBudget budget{6000, 150};
    attach(&budget);
    CaravanBudgetFixture fixture{image};
    caravan_budget_fixture = &fixture;
    std::array<std::byte, 0x822> game{};
    write(game.data(), 0x550, 80);
    write(image, 0x8061ec, game.data());
    const auto run = [&] {
        require(invoke_caravan_search(image + 0x288de3, &fixture, image, fixture.index) == 13,
                "The road search did not preserve the native result");
    };
    fixture.final_work = 3100;
    run();
    require(budget.checkpoint(80).spent == 0, "Work without admission spent the caravan budget");
    {
        const rf::simulation_work::Scope work{base, game.data(), 80};
        run();
        require(budget.checkpoint(80).spent == 3100, "Early exhaustion lost final search work");
        fixture.index = -1;
        fixture.final_work = 3200;
        fixture.exit_site = 0x2861f0;
        run();
        require(budget.checkpoint(80).spent == 3100, "A non-caravan route spent the caravan budget");
        fixture.index = 0;
        fixture.expected_slice = 2900;
        fixture.final_work = 2904;
        fixture.exit_site = 0x2861a8;
        run();
        require(budget.checkpoint(80).spent == 6000, "Final expansion overshoot failed to saturate the budget");
        fixture.expected_slice = 150;
        fixture.exit_site = 0x2862ea;
        fixture.final_work = 151;
        run();
    }
    std::array<std::uint8_t, 8> save{};
    require(save_state.write(save.data(), static_cast<std::uint32_t>(save.size())) &&
            save_state.validate(save.data(), static_cast<std::uint32_t>(save.size())), "Quota checkpoint invalid");
    budget.reset();
    save_state.restore(save.data(), static_cast<std::uint32_t>(save.size()));
    require(budget.slice(80) == 150 && budget.slice(81) == 3200 && budget.slice(79) == 0,
            "The quota checkpoint or frame rollover changed");
    write(game.data(), 0x550, 81);
    require(!save_state.validate(save.data(), static_cast<std::uint32_t>(save.size())),
            "Another native frame accepted an earlier checkpoint");
    {
        const rf::simulation_work::Scope work{base, game.data(), 81};
        fixture.expected_slice = 3200;
        fixture.final_work = 9;
        run();
        require(budget.checkpoint(81).spent == 9, "Successful short search lost work after the last comparison");
    }
    save_state.restore(nullptr, 0);
    require(budget.checkpoint(81).spent == 0, "Legacy load retained caravan quota state");
    RONModBaseCaravanSearchDiagnosticsV1 diagnostics{};
    require(read_diagnostics(diagnostics) && diagnostics.allowance_per_frame == 6000 &&
        diagnostics.minimum_slice == 150 && diagnostics.completed_calls == 5 && diagnostics.budgeted_calls == 4 &&
        diagnostics.evaluated_candidates == 6164 && diagnostics.narrowed_deferrals == 1 &&
        diagnostics.budgeted_frames == 2, "Report real concluded work separately from clamped allowance and saved state");
    caravan_budget_fixture = nullptr;
    attach(nullptr);
    require(!read_diagnostics(diagnostics) && diagnostics.evaluated_candidates == 6164,
            "An unavailable diagnostic must leave the caller's snapshot untouched");
    write(image, 0x8061ec, static_cast<void*>(nullptr));
    require(manager.remove("shared caravan quota") && manager.remove("caravan fixture probes") && manager.count() == 0,
            "Caravan quota hook group did not roll back cleanly");
}

unsigned completed_caravan_builds{};

int __fastcall fixture_resume_caravan(void* caravan, void*) {
    ++completed_caravan_builds;
    write(caravan, 0x20, 1);
    write(caravan, 0x28, static_cast<std::uintptr_t>(1));
    return 17;
}

__declspec(naked) void fixture_clear_caravan() {
    __asm {
        mov dword ptr [esi + 0x20], 0
        mov dword ptr [esi + 0x28], 0
        pop edi
        pop esi
        ret
    }
}

void verify_caravan_search_resumes(rf::HookManager& manager, std::uint8_t* image) {
    using namespace rf::caravan_search_resume;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto redirect = [&](std::uint32_t target, auto callback) {
        auto bytes = rf::selection_call::bytes(base + target, reinterpret_cast<std::uintptr_t>(callback));
        bytes.front() = 0xe9;
        return rf::HookRequest{"observe caravan continuation fixture", target, {image + target, image + target + bytes.size()},
                               rf::HookKind::bytes, nullptr, nullptr, {}, {}, std::move(bytes)};
    };
    const std::array probes{
        redirect(0x33db10, fixture_resume_caravan), redirect(0x33de87, fixture_clear_caravan),
        rf::HookRequest{"return from caravan work fixture", 0x20d30b, {image[0x20d30b]}, rf::HookKind::bytes,
                        nullptr, nullptr, {}, {}, {0xc3}},
    };
    const auto guards = plans(base);
    manager.install("caravan continuation fixture probes", probes);
    manager.install_additional("shared caravan continuation", guards);
    attach(3, 1, 2);
    completed_caravan_builds = 0;

    static constexpr unsigned list = 0xa3a290;
    std::array<std::byte, 0x822> game{};
    std::array<std::array<std::byte, 0x50>, 4> caravans{};
    const auto a = caravans[0].data();
    const auto b = caravans[1].data();
    const auto c = caravans[2].data();
    const auto reused = caravans[3].data();
    std::array<void*, 3> table{a, b, c};
    write(image, 0x8061ec, game.data());
    write(image, list + 4, 3);
    write(image, list + 0x10, table.data());
    for (std::uint16_t i = 0; i < table.size(); ++i) {
        write(table[i], 8, i);
        write(table[i], 0x20, 1);
    }
    write(reused, 8, std::uint16_t{0});
    write(reused, 0x20, 1);
    write(c, 0x28, static_cast<std::uintptr_t>(1));

    const auto clear = reinterpret_cast<void(__thiscall*)(void*)>(image + 0x33de80);
    const auto resume = reinterpret_cast<int(__thiscall*)(void*)>(image + 0x20d306);
    const auto in_frame = [&](int frame, auto check) {
        write(game.data(), 0x550, frame);
        const rf::simulation_work::Scope work{base, game.data(), frame};
        check();
    };
    std::array<std::uint8_t, 8> save{};
    in_frame(10, [&] {
        require(resume(a) == 17 && resume(b) == 0 && resume(c) == 17 && resume(a) == 17 &&
                resume(a) == 0 && completed_caravan_builds == 3,
                "Slot pressure stopped an existing tree or violated the per-frame limit");
        require(save_state.write(save.data(), static_cast<std::uint32_t>(save.size())), "Could not write resume quota");
    });
    require(resume(b) == 17, "Unadmitted work did not follow the original call");
    clear(b);
    write(b, 0x20, 1);
    in_frame(11, [&] {
        require(resume(b) == 0, "A waiting search bypassed the tracked tree");
        clear(a);
        fixture_resume_caravan(a, nullptr);
        require(resume(b) == 17, "A cleared and reused object kept its former slot");
    });
    in_frame(14, [&] {
        require(resume(reused) == 17 && resume(a) == 17,
                "Activity timeout did not release a slot or the original tree was denied");
        table[0] = reused;
        require(resume(reused) == 17, "The replacement slot could not acquire a tracking entry");
    });
    clear(b);
    write(b, 0x20, 1);
    table[0] = a;
    in_frame(15, [&] {
        require(resume(b) == 17, "A stale table entry continued to occupy a slot");
    });

    clear(b);
    write(b, 0x20, 1);
    write(game.data(), 0x550, 10);
    require(save_state.validate(save.data(), static_cast<std::uint32_t>(save.size())), "Resume checkpoint invalid");
    save_state.restore(save.data(), static_cast<std::uint32_t>(save.size()));
    in_frame(10, [&] { require(resume(b) == 0, "Restore refilled attempts in the same frame"); });
    in_frame(11, [&] { require(resume(b) == 17, "Restored quota did not reopen on the next frame"); });
    save_state.restore(nullptr, 0);
    in_frame(11, [&] { require(resume(a) == 17, "Legacy load retained resume state"); });

    attach(0, 0, 0);
    write(image, 0x8061ec, static_cast<void*>(nullptr));
    write(image, list + 4, 0);
    write(image, list + 0x10, static_cast<void*>(nullptr));
    require(manager.remove("shared caravan continuation") && manager.remove("caravan continuation fixture probes") &&
            manager.count() == 0, "Caravan continuation hooks did not restore their bytes");
}

void verify_gather_edge_refresh(rf::HookManager& manager, std::uint8_t* image) {
    constexpr std::array relocations{
        std::pair{0x2b0252u, 0xe88eb0u}, std::pair{0x2b027fu, 0xc06188u},
        std::pair{0x2b02c3u, 0xc06188u}, std::pair{0x2b02dcu, 0xc06188u},
        std::pair{0x2b02fau, 0xc06188u}, std::pair{0x2b031du, 0xc06188u},
        std::pair{0x2b4e9fu, 0xc061d0u}, std::pair{0x2b4eb2u, 0xadd214u},
        std::pair{0x2b4eb8u, 0xadd254u}, std::pair{0x49c1a8u, 0xe85f64u},
        std::pair{0x49c1b6u, 0xe86024u},
    };
    for (const auto& [rva, address] : relocations) relocate_fixture_operand(image, rva, address);
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto guard = rf::gather_edge_refresh::plan();
    manager.install("gather-edge native contract", std::span(&guard, 1));
    std::array<std::byte, 0x822> game{};
    std::array<std::byte, 0x140> world{};
    std::array<std::byte, 0x1c> block{};
    std::array<std::byte, 0x10> mountain_metadata{};
    std::array<std::uint16_t, 16> tiles{};
    tiles.fill(0x4000);
    tiles[5] = 0x4001;
    tiles[15] = 0x4320;
    write(world.data(), 0, 1);
    write(world.data(), 4, 1);
    write(world.data(), 8, 1);
    write(world.data(), 0x18, 4);
    write(world.data(), 0x1c, 4);
    write(world.data(), 0x20, 16);
    write(world.data(), 0x134, block.data());
    write(world.data(), 0x138, tiles.data());
    block[0] = std::byte{0x20};
    write(image, 0x8061ec, game.data());
    write(image, 0x806188, world.data());
    write(image, 0x8061d0, world.data());
    write(image, 0xa85f64, mountain_metadata.data());
    write(image, 0xa86024, 0);
    write(image, 0xa88eb0 + 0x44, 0);

    rf::SimulationDispatch dispatch;
    dispatch.enable_gather_edge_refresh(450);
    const auto frame = [&](int number) {
        write(game.data(), 0x550, number);
        dispatch.frame(base, game.data());
    };
    frame(0);
    require(tiles[5] == 0x4001, "An inaccessible rock acquired gather access");
    tiles[4] = 0;
    frame(449);
    require(tiles[5] == 0x4001, "Gather edges refreshed off cadence");
    game[0x821] = std::byte{8};
    frame(450);
    require(tiles[5] == 0x4001, "Gather-edge refresh ran in the editor");
    game[0x821] = std::byte{};
    write(image, 0x8061d0, static_cast<void*>(nullptr));
    frame(450);
    write(image, 0x8061d0, world.data());
    write(world.data(), 0x20, 15);
    frame(450);
    require(tiles[5] == 0x4001, "Gather-edge refresh used an incomplete or mismatched grid");
    write(world.data(), 0x20, 16);
    frame(450);
    require(tiles[5] == 0xc001 && tiles[4] == 0 && tiles[15] == 0x4320,
            "The native rule failed to add only the right accessible harvest flag");
    tiles[4] = 0x4000;
    frame(900);
    require(tiles[5] == 0xc001, "Refresh cleared an existing mark");
    dispatch.enable_gather_edge_refresh(0);
    tiles[5] = 0x4001;
    tiles[4] = 0;
    frame(1350);
    require(tiles[5] == 0x4001, "An inactive rule refreshed terrain");
    write(image, 0x8061ec, static_cast<void*>(nullptr));
    write(image, 0x806188, static_cast<void*>(nullptr));
    write(image, 0x8061d0, static_cast<void*>(nullptr));
    write(image, 0xa85f64, static_cast<void*>(nullptr));
    require(manager.remove("gather-edge native contract") && manager.count() == 0,
            "The native gather-edge reservation was not removed");
}

const void* forwarded_boat{};
std::array<int, 3> forwarded_boat_args{};
unsigned native_boat_calls{};
bool boat_args_intact{};

void observe_native_boat_collision(safetyhook::Context& context) {
    std::array<int, 3> actual{};
    std::memcpy(actual.data(), reinterpret_cast<const void*>(context.ebp + 8), sizeof(actual));
    boat_args_intact = actual == forwarded_boat_args &&
        reinterpret_cast<const void*>(context.ebx) == forwarded_boat;
    ++native_boat_calls;
}

void verify_boat_collision_rules(rf::HookManager& manager, std::uint8_t* image) {
    using namespace rf::boat_collision;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto guards = plans(base);
    const rf::HookRequest observe{"observe original boat collision", 0x1faf19,
        {0x5f,0x5e,0xb8,0x01,0,0,0}, rf::HookKind::mid_hook,
        reinterpret_cast<void*>(observe_native_boat_collision)};
    manager.install("boat collision fixture", std::span(&observe, 1));
    manager.install_additional("boat collision service", guards);

    std::array<std::byte, 0x34> unit{};
    std::array<std::byte, 0x300> type{};
    const std::array<std::uint16_t, 2> galleon_types{320, 321};
    const std::array<std::uint16_t, 1> warship_types{396};
    // Neutral owner goes through a real early return without a live world.
    unit[9] = std::byte{8};
    write(unit.data(), 0x18, type.data());
    write(type.data(), 0x218, 1);
    write(type.data(), 4, 321);
    write(type.data(), 0x280, 2);
    write(type.data(), 0x28c, galleon_types.data());

    const std::array<Rule, 3> rules{{
        {321, RONMODBASE_BOAT_COLLISION_NATIVE},
        {320, RONMODBASE_BOAT_COLLISION_SKIP},
        {396, RONMODBASE_BOAT_COLLISION_SKIP},
    }};
    const auto native = reinterpret_cast<int(__thiscall*)(void*, int, int, int)>(image + 0x1fa8b0);
    const auto run = [&](int moving) {
        forwarded_boat = unit.data();
        forwarded_boat_args = {17, -34, moving};
        return native(unit.data(), 17, -34, moving);
    };
    native_boat_calls = 0;
    attach(rules);
    require(run(1) == 1 && native_boat_calls == 1 && boat_args_intact,
            "An earlier exact preserve rule lost to a matching transport line");
    attach(std::span(rules).subspan(1));
    require(run(0) == 0 && run(1) == 0 && native_boat_calls == 1,
            "The native inherited type was not skipped for both callers");
    write(type.data(), 0x218, 0);
    require(run(0) == 1 && native_boat_calls == 2 && boat_args_intact, "Non-sea unit lost the native result");

    write(type.data(), 0x218, 1);
    write(type.data(), 4, 396);
    write(type.data(), 0x280, 1);
    write(type.data(), 0x28c, warship_types.data());
    attach(std::span(rules).subspan(1, 1));
    require(run(1) == 1 && native_boat_calls == 3 && boat_args_intact,
            "A different ship type did not keep native collision");
    attach(std::span(rules).subspan(1));
    require(run(1) == 0 && native_boat_calls == 3, "A second independent selector did not share the adapter");
    attach({});
    require(manager.remove("boat collision service") && run(1) == 1 && native_boat_calls == 4 && boat_args_intact &&
            manager.remove("boat collision fixture") && manager.count() == 0,
            "Boat collision hooks did not restore native execution");
}

std::array<int, 7> observed_airbase_order{};
void* observed_airbase_unit{};
int observed_airbase_order_count{};

void __fastcall inspect_airbase_strafe(void* unit, void*, int a, int b, int c, int d, int e, int f, int g) {
    observed_airbase_unit = unit;
    observed_airbase_order = {a,b,c,d,e,f,g};
    ++observed_airbase_order_count;
}

void verify_airbase_garrison(rf::HookManager& manager, std::uint8_t* executable) {
    using namespace rf::garrison_rules;
    const auto base = reinterpret_cast<std::uintptr_t>(executable);
    require(trusted_eligibility(base), "Accept the unchanged garrison entry");
    const auto plans = std::array{eligibility_plan(), ejection_plan(base)};
    const rf::HookRequest guard{"earlier exit owner", plans[1].rva, plans[1].expected, rf::HookKind::guard};
    manager.install("earlier exit owner", std::span(&guard, 1));
    bool refused{};
    try { manager.install_additional("airbase garrison", plans); }
    catch (const std::exception&) { refused = true; }
    require(refused && manager.count() == 1 && !original, "A reserved ejection call must refuse the initial garrison group");
    require(manager.remove("earlier exit owner"), "The prior owner must be removable from the fixture");

    const rf::HookRequest strafe{"inspect original airbase strafe call", strafe_order, {0x55,0x8b,0xec,0x83,0xe4,0xf8},
        rf::HookKind::inline_hook, reinterpret_cast<void*>(inspect_airbase_strafe)};
    manager.install("airbase strafe fixture", std::span(&strafe, 1));
    manager.install_additional("airbase garrison", plans);
    require(manager.count() == 3 && manager.recheck() == 0, "Garrison eligibility and ejection must be installed intact");
    image = base;
    require(trusted_eligibility(base), "Accept the installed garrison adapter and its trampoline");

    std::array<std::byte, 0x300> type{};
    std::array<std::byte, 0x34> unit{};
    write(unit.data(), 0x18, type.data());
    write(type.data(), 0x40, 439);
    using Eligibility = int(__thiscall*)(void*, int);
    const auto eligible = reinterpret_cast<Eligibility>(executable + plans[0].rva);
    const std::array<Rule, 2> accepted{{
        {airbase, RONMODBASE_GARRISON_LAND, RONMODBASE_GARRISON_ALLOW, "new_worlds"},
        {442, RONMODBASE_GARRISON_SEA, RONMODBASE_GARRISON_ALLOW, "another_mod"}
    }};
    require(eligible(type.data(), airbase) == 0 && eligible(type.data(), 439) == 1,
            "The original eligibility flags and type match must run with no rule");
    rules = accepted;
    require(eligible(type.data(), airbase) == 1 && eligible(type.data(), 439) == 1 &&
            eligible(type.data(), 442) == 0 && eligible(type.data(), -1) == 0,
            "An Airbase land rule must leave the other native queries intact");

    std::uintptr_t displacement{};
    std::memcpy(&displacement, executable + plans[1].rva + 1, sizeof(displacement));
    using Exit = void(__fastcall*)(void*, void*, int, int, int, int, int, int, int);
    const auto exit = reinterpret_cast<Exit>(base + plans[1].rva + 5 + displacement);
    require(executable[plans[1].rva] == 0xe8 && exit == airbase_exit, "Native ejection call did not target the adapter");
    observed_airbase_order_count = 0;
    exit(unit.data(), nullptr, -1, -2, 19, 3, 1, 2, 0);
    write(type.data(), 0x218, 1);
    write(type.data(), 0x2b4, 0x10u);
    require(eligible(type.data(), airbase) == 0 && eligible(type.data(), 442) == 1,
            "A distinct sea rule must compose with the Airbase land rule");
    exit(unit.data(), nullptr, -1, -2, 19, 3, 1, 2, 0);
    require(observed_airbase_order_count == 0, "Non-air occupants must not receive the ejection strafe order");
    write(type.data(), 0x218, 2);
    exit(unit.data(), nullptr, -1, -2, 19, 3, 1, 2, 0);
    require(observed_airbase_order_count == 1 && observed_airbase_unit == unit.data() &&
            observed_airbase_order == std::array<int, 7>{-1,-2,19,3,1,2,0},
            "Air occupants must receive the original order and all seven arguments");

    rules = {};
    image = 0;
    write(type.data(), 0x218, 0);
    write(type.data(), 0x2b4, 0);
    require(manager.remove("airbase garrison") && !original && eligible(type.data(), airbase) == 0 &&
            std::equal(plans[1].expected.begin(), plans[1].expected.end(), executable + plans[1].rva) &&
            manager.remove("airbase strafe fixture") && manager.count() == 0, "Airbase rules must restore the original calls");
}

int roster_native_clicks{};
void __fastcall inspect_roster_click(void*, void*, void*) { ++roster_native_clicks; }

void verify_air_garrison_roster(rf::HookManager& manager, std::uint8_t* executable) {
    using namespace rf::air_garrison_roster;
    const auto base = reinterpret_cast<std::uintptr_t>(executable);
    relocate_fixture_operand(executable, 0x3fb085, 0xe863e0);
    const auto filter = filter_plans();
    const auto fallback = fallback_plans(base);
    manager.install("air roster filter", filter);
    manager.install_additional("air roster fallback", fallback);
    require(manager.count() == 5 && manager.recheck() == 0, "Air roster native group did not install intact");
    image = base;
    fallback_type = 388;

    std::array<std::byte, 0x78> stack{};
    std::array<std::byte, 0x4b8> panel{};
    std::array<std::byte, 0x300> type{};
    std::array<std::byte, 0x100> unit{};
    write(unit.data(), 0x18, type.data());
    auto* entry = unit.data();
    const auto panel_address = reinterpret_cast<std::uintptr_t>(panel.data());
    write(stack.data(), 8, panel_address);
    write(stack.data(), 0x1c, 0x38u);

    const auto scan = [&] {
        safetyhook::Context context{};
        context.edi = reinterpret_cast<std::uintptr_t>(&entry);
        context.eip = 7;
        context.esp = reinterpret_cast<std::uintptr_t>(stack.data());
        before_classification(context);
        return context;
    };
    const auto finish = [&] {
        safetyhook::Context context{};
        context.esp = reinterpret_cast<std::uintptr_t>(stack.data());
        context.edi = panel_address;
        context.esi = 1;
        after_classification(context);
        return context.esi;
    };

    const auto ground = scan();
    require(ground.eip == base + next_occupant && ground.esi == 0x38 && ground.edi == panel_address &&
            finish() == 0, "Ground occupants must skip native fuel reads and leave an empty roster");
    write(type.data(), 0x218, 2);
    write(type.data(), 4, 310);
    require(scan().eip == 7, "An ordinary aircraft must run the original classification");
    write(type.data(), 4, 388);

    {
        Counts counts;
        require(scan().eip == base + next_occupant && counts.fuel[0] == 1, "The fallback type must use its own full-fuel count");
        write(unit.data(), 0x96, std::int16_t{-1});
        require(scan().eip == base + next_occupant && counts.fuel[1] == 1, "The fallback type must track the other fuel column");
        {
            Counts nested;
            require(nested.fuel[0] == 0 && nested.fuel[1] == 0 && finish() == 0,
                    "Nested refresh must start with an empty fallback count");
        }
        write(stack.data(), 0x60, 2);
        require(finish() == 1 && read<int>(reinterpret_cast<std::uintptr_t>(stack.data()) + 0x60) == 2 &&
                read<int>(panel_address + 0x49c) == 0, "Helicopters must keep the third row and hidden counts must not mark status");
        write(stack.data(), 0x60, 0);
        require(finish() == 1 && read<int>(reinterpret_cast<std::uintptr_t>(stack.data()) + 0x4c) == 388 &&
                read<int>(reinterpret_cast<std::uintptr_t>(stack.data()) + 0x60) == 1 &&
                read<int>(reinterpret_cast<std::uintptr_t>(stack.data()) + 0x64) == 1 &&
                read<int>(panel_address + 0x498) == 1 && read<int>(panel_address + 0x49c) == 1,
                "The empty third row must display both fallback fuel counts");
    }

    require(manager.remove("air roster fallback") && manager.remove("air roster filter") &&
            manager.count() == 0 && !original_click && !original_refresh, "Roster groups did not roll back");
    original_click = reinterpret_cast<void*>(inspect_roster_click);
    std::array<std::byte, 0x374> button{};
    write(button.data(), 0x370, 388);
    roster_native_clicks = 0;
    click(panel.data(), nullptr, button.data());
    require(roster_native_clicks == 0, "Clicking the display-only fallback must not execute a native command");
    write(button.data(), 0x370, 310);
    click(panel.data(), nullptr, button.data());
    require(roster_native_clicks == 1, "An ordinary aircraft button must keep its native click");
    original_click = nullptr;
    fallback_type = 0;
    image = 0;
}

RONModBaseUnitTrainingV1 native_training_event{};
void __stdcall observe_native_training(const RONModBaseUnitTrainingV1* event, char*, std::uint32_t) {
    native_training_event = *event;
}

std::uintptr_t fixture_training_discard{};
bool fixture_unit_died{};

void __fastcall fixture_training_death(void*, void*, int, int, float) {
    fixture_unit_died = true;
}

__declspec(naked) void fixture_training_allocation() {
    __asm {
        mov eax, fixture_training_discard
        test eax, eax
        jz no_slot
        // Resume at the original discard block with owner zero and slot three.
        mov [esp], eax
        xor esi, esi
        mov edi, 12
        mov dword ptr [ebp - 0x18], 3
        ret 0x1c
    no_slot:
        mov eax, -1
        ret 0x1c
    }
}

void verify_native_training(rf::HookManager& manager, std::uint8_t* image) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    rf::BuildingDispatch dispatch;
    dispatch.subscribe_training(observe_native_training);
    auto plans = dispatch.training_plans();
    // Supply the two native paths with fixture state at the allocation call.
    // The real early return and post-exit discard instructions run unchanged.
    const std::uint32_t site = 0x22f9fe;
    std::vector<std::uint8_t> bytes{0xe8,0,0,0,0};
    const auto relative = reinterpret_cast<std::uintptr_t>(fixture_training_allocation) - (base + site + 5);
    std::memcpy(bytes.data() + 1, &relative, sizeof(relative));
    const rf::HookRequest no_creation{"refuse fixture allocation", site, {0xe8,0xbd,0xe6,0x02,0},
        rf::HookKind::bytes, nullptr, nullptr, "fixture", "fixture", bytes};
    manager.install("training fixture", std::span(&no_creation, 1));
    manager.install_additional("training event", plans);
    require(manager.count() == 3 && manager.recheck() == 0, "Training entry and discard branch must share one installation");
    std::array<std::byte, 0x34> building{};
    write(building.data(), 9, std::uint8_t{2});
    write(building.data(), 0xa, std::int16_t{308});
    write(building.data(), 0x10, std::uint32_t{192} ^ 0x63637u);
    write(building.data(), 0x14, std::uint32_t{384} ^ 0x63637u);
    relocate_fixture_operand(image, 0x22f9b6, 0xa89653);
    relocate_fixture_operand(image, 0x22f9d4, 0xc0618c);

    native_training_event = {};
    require(dispatch.train(base, building.data(), 41) == -1 &&
            native_training_event.outcome == RONMODBASE_UNIT_TRAINING_FAILED &&
            native_training_event.owner == 2 && native_training_event.building_slot == 308 &&
            native_training_event.unit_type == 41 && native_training_event.unit_slot == -1,
            "The original training allocation failure must return untouched and cannot emit a blocked-exit loss");

    constexpr std::uint32_t units_slot = 0x80aec0;
    const void* saved_units{};
    std::memcpy(&saved_units, image + units_slot, sizeof(saved_units));
    std::array<void*, 0x159 / sizeof(void*) + 1> vtable{};
    vtable[0x158 / sizeof(void*)] = reinterpret_cast<void*>(fixture_training_death);
    auto* vtable_address = vtable.data();
    const std::array<void*, 4> units{nullptr, nullptr, nullptr, &vtable_address};
    write(image, units_slot, units.data());
    relocate_fixture_operand(image, 0x22ff04, 0xc0aec0);
    fixture_training_discard = base + 0x22ff02;
    fixture_unit_died = false;
    write(building.data(), 9, std::uint8_t{0});
    native_training_event = {};
    require(dispatch.train(base, building.data(), 41) == -1 && fixture_unit_died &&
            native_training_event.outcome == RONMODBASE_UNIT_TRAINING_EXIT_DISCARDED &&
            native_training_event.owner == 0 && native_training_event.unit_slot == 3,
            "The native discard branch must run its death call and report the assigned slot");
    fixture_training_discard = 0;
    write(image, units_slot, saved_units);

    require(manager.remove("training event") && manager.remove("training fixture") && manager.count() == 0,
            "Training observation must be reversible");
}

void verify_unit_exit_origin(rf::HookManager& manager, std::uint8_t* image) {
    using namespace rf::unit_exit_origin;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    constexpr unsigned objects = 0x80ab70, units = 0x80aeb0;
    constexpr unsigned starts = 0x8ab2fc, ends = 0x8ab2f0;
    constexpr unsigned shared_types = 0xa85dcc, unit_types = 0x80a264, build_types = 0x80aa90;
    constexpr int unit_type = 304, build_type = 447, long_chain = 401;

    struct SavedImage {
        std::uint8_t* base;
        std::vector<std::pair<unsigned, std::vector<std::uint8_t>>> ranges;
        void save(unsigned rva, unsigned bytes) {
            ranges.emplace_back(rva, std::vector<std::uint8_t>(base + rva, base + rva + bytes));
        }
        ~SavedImage() {
            for (const auto& [rva, bytes] : ranges) std::memcpy(base + rva, bytes.data(), bytes.size());
        }
    } saved{image, {}};
    saved.save(0x806188, 0x14);
    saved.save(0x8061ec, 0x14);
    saved.save(ends, 24);
    saved.save(objects, 0x1f8);
    saved.save(units, 0x1c);
    saved.save(shared_types - 4, 0x20);
    saved.save(unit_types, 0x1c);
    saved.save(build_types, 0x1c);

    std::array<std::byte, 0x6c4> game{};
    std::array<std::byte, 0x13c> world{};
    std::vector<std::array<std::byte, 0x3f>> object_rows(long_chain + 1);
    std::vector<std::array<std::byte, 0xb5>> unit_rows(long_chain + 1);
    std::array<std::byte, 0x3f> building{};
    std::array<std::uint32_t, 2> unit_type_record{base + 0x741fd4, unit_type};
    std::array<std::uint32_t, 2> build_type_record{base + 0x742b94, build_type};
    std::vector<const void*> object_entries(18000);
    std::array<const void*, long_chain + 1> unit_entries{};
    std::array<const void*, build_type + 1> unit_type_entries{}, build_type_entries{}, shared_type_entries{};
    shared_type_entries[unit_type] = unit_type_entries[unit_type] = unit_type_record.data();
    shared_type_entries[build_type] = build_type_entries[build_type] = build_type_record.data();

    const auto array_header = [&](unsigned rva, unsigned vtable, int count, const void* entries) {
        write(image, rva, base + vtable);
        write(image, rva + 4, count);
        write(image, rva + 8, count);
        write(image, rva + 0x10, entries);
    };
    write(image, 0x806188, world.data());
    write(image, 0x80618c, image + objects);
    write(image, 0x806190, image + ends);
    write(image, 0x806198, image + starts);
    write(image, 0x8061ec, game.data());
    write(image, 0x8061f4, image + build_types);
    write(image, 0x8061fc, image + unit_types);
    write(image, shared_types - 4, base + 0x744660);
    array_header(shared_types, 0x743eec, static_cast<int>(shared_type_entries.size()), shared_type_entries.data());
    array_header(unit_types, 0x7243fc, static_cast<int>(unit_type_entries.size()), unit_type_entries.data());
    array_header(build_types, 0x724404, static_cast<int>(build_type_entries.size()), build_type_entries.data());
    array_header(objects + 4, 0x7437e4, static_cast<int>(object_entries.size()), object_entries.data());
    array_header(units, 0x741d00, static_cast<int>(unit_entries.size()), unit_entries.data());
    write(image, objects + 0x15c, static_cast<int>(unit_entries.size()));
    write(image, objects + 0x1f4, 1);

    const auto layout = [&](int unit_slots, int total) {
        write(image, starts, std::array{0, unit_slots, total});
        write(image, ends, std::array{unit_slots, total, total});
        write(image, objects + 0x184, unit_slots + 1);
        write(game.data(), 0x6c0, total);
    };
    const auto identity = [&](void* row, int slot, unsigned vtable, const void* type, std::uint16_t uid) {
        write(row, 0, base + vtable);
        write(row, 8, std::uint8_t{1});
        write(row, 0xa, static_cast<std::int16_t>(slot));
        write(row, 0x18, type);
        write(row, 0x28, std::int16_t{-1});
        write(row, 0x30, uid);
    };
    for (int slot = 0; slot <= long_chain; ++slot) {
        const auto uid = static_cast<std::uint16_t>(0xffff - slot);
        object_entries[slot] = object_rows[slot].data();
        unit_entries[slot] = unit_rows[slot].data();
        identity(object_rows[slot].data(), slot, 0x7417d0, unit_type_record.data(), uid);
        identity(unit_rows[slot].data(), slot, 0x741b08, unit_type_record.data(), uid);
        write(unit_rows[slot].data(), 0x82, std::int16_t{-1});
    }
    const auto link = [&](int child, int parent, void* parent_row) {
        write(unit_rows[child].data(), 0x82, static_cast<std::int16_t>(parent));
        write(parent_row, 0x28, static_cast<std::int16_t>(child));
    };
    const auto sample = [&] { return capture(base, 0, 0, unit_type_record.data()); };

    layout(2000, 3000);
    const auto free = sample();
    require(free.holder == Holder::none && free.owner == 0 && free.slot == 0 && free.unit_uid == 0xffff &&
                free.unit_type == unit_type && free.building_type == -1, "Copy a verified uncontained native unit");
    require(capture(base, 0x100, 0, unit_type_record.data()).unit_type == -1 &&
                capture(base, 0, 0x10000, unit_type_record.data()).unit_type == -1,
            "Do not narrow DWORD owner or slot arguments onto a live unit");

    link(0, 1, object_rows[1].data());
    require(sample().holder == Holder::unit, "Recognize the terminal transport unit");
    auto* const transport = object_rows[1].data();
    write(transport, 0x28, std::int16_t{2});
    require(sample().holder == Holder::unavailable, "Refuse a nonreciprocal holder link");
    write(transport, 0x28, std::int16_t{0});
    write(unit_rows[1].data(), 0x30, std::uint16_t{7});
    require(sample().holder == Holder::unavailable, "Refuse a holder with contradictory native UID views");
    write(unit_rows[1].data(), 0x30, std::uint16_t{0xfffe});
    write(unit_rows[0].data(), 0x18, build_type_record.data());
    require(sample().unit_type == -1, "Refuse an exit identity with contradictory native type views");
    write(unit_rows[0].data(), 0x18, unit_type_record.data());
    object_entries[1] = reinterpret_cast<const void*>(1);
    require(sample().holder == Holder::unavailable, "Refuse an unreadable holder record");
    object_entries[1] = transport;

    identity(building.data(), 2000, 0x742174, build_type_record.data(), 41);
    object_entries[2000] = building.data();
    link(1, 2000, building.data());
    write(object_rows[0].data(), 8, std::uint8_t{0});
    write(object_rows[1].data(), 8, std::uint8_t{0});
    const auto contained = sample();
    require(contained.holder == Holder::building && contained.unit_type == unit_type &&
                contained.unit_uid == 0xffff && contained.building_type == build_type,
            "Find the building through reciprocally contained off-map units");
    shared_type_entries[build_type] = unit_type_record.data();
    require(sample().holder == Holder::unavailable, "Refuse a building type that disagrees with Types::list");
    shared_type_entries[build_type] = build_type_record.data();
    write(game.data(), 0x55c, 1);
    require(sample().unit_type == -1, "Suppress object reads while a world is being loaded");
    write(game.data(), 0x55c, 0);

    layout(15000, 18000);
    identity(building.data(), 15000, 0x742174, build_type_record.data(), 41);
    object_entries[15000] = building.data();
    link(1, 15000, building.data());
    require(sample().unit_type == -1, "Refuse a published table that disagrees with its live allocators");
    const auto push = [](int limit) {
        std::vector<std::uint8_t> instruction{0x68, 0, 0, 0, 0};
        std::memcpy(instruction.data() + 1, &limit, sizeof(limit));
        return instruction;
    };
    const std::array limits{
        rf::HookRequest{"exit origin unit limit", 0x25e12d, push(2000), rf::HookKind::bytes, nullptr, nullptr,
                        "exit_origin_fixture", "fixture", push(15000)},
        rf::HookRequest{"exit origin total limit", 0x25d1a3, push(3000), rf::HookKind::bytes, nullptr, nullptr,
                        "exit_origin_fixture", "fixture", push(18000)},
        rf::HookRequest{"exit origin building start", 0x25d1a8, push(2000), rf::HookKind::bytes, nullptr, nullptr,
                        "exit_origin_fixture", "fixture", push(15000)}
    };
    manager.install_additional("exit origin expanded fixture", limits);
    const auto expanded = sample();
    require(manager.remove("exit origin expanded fixture"), "Restore the stock allocator bytes");
    layout(2000, 3000);
    require(expanded.holder == Holder::building && expanded.building_type == build_type,
            "Use the verified expanded boundary for a holder in the first building slot");

    write(object_rows[0].data(), 8, std::uint8_t{1});
    write(object_rows[1].data(), 8, std::uint8_t{1});
    link(1, 0, object_rows[0].data());
    require(sample().holder == Holder::unavailable, "Refuse a reciprocal cycle back to the exit origin");
    for (int child = 0; child < 400; ++child) link(child, child + 1, object_rows[child + 1].data());
    require(sample().holder == Holder::unit, "Accept a holder chain with exactly 400 diagnostic links");
    link(400, long_chain, object_rows[long_chain].data());
    require(sample().holder == Holder::unavailable, "Do not follow a 401st diagnostic link");
}

void verify_unit_exit_placement(rf::HookManager& manager, std::uint8_t* image) {
    using namespace rf::unit_exit_placement;
    using Diagnostic = RONModBaseUnitExitPlacementDiagnosticsV1;
    using Holder = rf::unit_exit_origin::Holder;
    static_assert(sizeof(Diagnostic) == 80 && offsetof(Diagnostic, fallback_successes) == 8 &&
                  offsetof(Diagnostic, flags) == 16 && offsetof(Diagnostic, blocked_cells) == 32 &&
                  offsetof(Diagnostic, ring) == 48 && offsetof(Diagnostic, unit_owner) == 52 &&
                  offsetof(Diagnostic, holder_kind) == 68 && offsetof(Diagnostic, reserved) == 76);
    static_assert(RONMODBASE_UNIT_EXIT_HAS_FAILURE == 1 && RONMODBASE_UNIT_EXIT_HAS_GRID == 2 &&
                  RONMODBASE_UNIT_EXIT_HAS_UNIT == 4);
    static_assert(static_cast<unsigned>(Holder::unavailable) == RONMODBASE_UNIT_EXIT_HOLDER_UNAVAILABLE &&
                  static_cast<unsigned>(Holder::none) == RONMODBASE_UNIT_EXIT_HOLDER_NONE &&
                  static_cast<unsigned>(Holder::unit) == RONMODBASE_UNIT_EXIT_HOLDER_UNIT &&
                  static_cast<unsigned>(Holder::building) == RONMODBASE_UNIT_EXIT_HOLDER_BUILDING);
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto requests = plans(base, true);
    const auto preserve = plans(base, false);
    manager.install("earlier unit exit owner", std::span(&preserve[1], 1));
    bool refused = false;
    try { manager.install_additional("unit exit fallback", requests); }
    catch (const std::exception&) { refused = true; }
    require(refused && manager.count() == 1, "An occupied exit call must refuse the entire search group");
    require(manager.remove("earlier unit exit owner"), "The earlier exit guard must be removable");

    for (const auto& request : requests)
        require(std::equal(request.expected.begin(), request.expected.end(), image + request.rva),
                "A refused exit group must leave all three original calls intact");
    manager.install("unit exit fallback", requests);
    require(manager.count() == 3 && manager.recheck() == 0, "All three exit calls must be installed");
    for (const auto& request : requests) {
        std::uintptr_t displacement{};
        std::memcpy(&displacement, image + request.rva + 1, sizeof(displacement));
        require(image[request.rva] == 0xe8 &&
                base + request.rva + 5 + displacement == reinterpret_cast<std::uintptr_t>(search),
                "The installed exit call must target the shared adapter");
    }

    relocate_fixture_operand(image, 0x21e004, 0xc06188);
    relocate_fixture_operand(image, 0x21e057, 0xcae5fc);
    relocate_fixture_operand(image, 0x21e2cc, 0xcae5fc);
    auto* const div3_slot = image + 0x8ae5fc;
    void* previous_world{};
    void* previous_div3{};
    std::memcpy(&previous_world, image + world_slot, sizeof(previous_world));
    std::memcpy(&previous_div3, div3_slot, sizeof(previous_div3));

    constexpr int width = 64;
    constexpr int height = 60;
    std::array<std::uint16_t, width * height> grid{};
    std::array<int, 1024> div3{};
    for (std::size_t i = 0; i < div3.size(); ++i) div3[i] = static_cast<int>(i / 3);
    std::array<std::byte, 0x13c> world{};
    std::array<std::byte, 0x300> type{};
    write(world.data(), 0x18, width);
    write(world.data(), 0x1c, height);
    write(world.data(), 0x20, width * height);
    write(world.data(), 0x138, grid.data());
    write(image, world_slot, world.data());
    write(div3_slot, 0, div3.data());
    const auto previous_placement = placement;
    const auto previous_diagnostics = diagnostics;
    placement = {base, 24};
    diagnostics = {};
    constexpr auto valid_grid = RONMODBASE_UNIT_EXIT_HAS_FAILURE | RONMODBASE_UNIT_EXIT_HAS_GRID;
    Diagnostic last{};

    constexpr int cx = 30;
    constexpr int cy = 27;
    constexpr int x = cx * cell_size + 1;
    constexpr int y = cy * cell_size + 1;
    Point point{};
    const auto run = [&](int origin_x, int origin_y) {
        return search(type.data(), nullptr, origin_x, origin_y, &point.x, &point.y,
                      0, 0, 0, 0x80000000u, 0, 123, 3, 1, 0, -1, 0, -1);
    };
    require(run(x, y) == 0 && point.x == x + 23 && point.y == y + 23,
            "The original thiscall must keep its successful, finer-grained output");
    require(read_diagnostics(last) && !last.native_failures && !last.fallback_successes && !last.flags,
            "Native placement success must not create a diagnostic event");

    grid.fill(0x4000);
    require(run(x, y) == 1 && point.x == x && point.y == y,
            "Exhaustion must preserve native failure and its output pair");
    require(read_diagnostics(last) && last.native_failures == 1 && !last.fallback_successes &&
                last.flags == valid_grid && last.sampled_cells == 169 && last.blocked_cells == 169 &&
                last.ring == -1 && last.unit_owner == 3 && last.unit_slot == 123 && last.unit_type == -1 &&
                last.holder_kind == RONMODBASE_UNIT_EXIT_HOLDER_UNAVAILABLE && last.building_type == -1,
            "Record one native failure without an invented unit identity or holder");

    grid[0] = 0x40a0;
    grid[1] = 0x4080;
    grid[width] = 0x4020;
    constexpr int edge_x = 2 * cell_size + 1, edge_y = 3 * cell_size + 1;
    require(run(edge_x, edge_y) == 1 && point.x == edge_x && point.y == edge_y,
            "A blocked edge origin must retain the native failure");
    require(read_diagnostics(last) && last.native_failures == 2 && !last.fallback_successes &&
                last.flags == valid_grid && last.origin_cell_x == 2 && last.origin_cell_y == 3 &&
                last.movement == 0 && last.sampled_cells == 90 && last.blocked_cells == 90 &&
                last.building_cells == 2 && last.water_cells == 2 && last.ring == -1,
            "Clip the diagnostic window to the map and count overlapping blocked, building and water flags");

    grid[(cy - 1) * width + cx] = 0x2000;
    grid[(cy - 24) * width + cx] = 0;
    require(run(x, y) == 0 && point.x == cx * cell_size + 96 && point.y == (cy - 24) * cell_size + 96,
            "Clear land at radius 24 must win over the nearer relaxed candidate");
    require(read_diagnostics(last) && last.native_failures == 3 && last.fallback_successes == 1 &&
                last.flags == valid_grid && last.ring == 24,
            "A successful fallback counts one native failure and one fixed placement");
    placement.radius = 23;
    require(run(x, y) == 0 && point.y == (cy - 1) * cell_size + 96,
            "A smaller radius must keep the z38 relaxed land pass");
    require(read_diagnostics(last) && last.native_failures == 4 && last.fallback_successes == 2 && last.ring == 101,
            "Encode the relaxed land pass as 100 plus the ring");

    write(world.data(), 0x20, width * height - 1);
    require(run(x, y) == 1 && point.x == x && point.y == y,
            "An inconsistent fallback grid must leave the native result intact");
    require(read_diagnostics(last) && last.native_failures == 5 && last.fallback_successes == 2 &&
                last.flags == RONMODBASE_UNIT_EXIT_HAS_FAILURE && last.origin_cell_x == -1 &&
                last.origin_cell_y == -1 && last.movement == -1 && last.ring == -1 &&
                !last.sampled_cells && !last.blocked_cells && !last.building_cells && !last.water_cells,
            "Clear the previous grid sample when the new failure has an invalid fallback raster");
    write(world.data(), 0x20, width * height);

    const auto before_disabled = last;
    placement.radius = 0;
    require(run(x, y) == 1 && point.y == y, "Native mode must preserve the blocked result");
    last.flags = 0xff;
    const auto sentinel = last;
    require(!read_diagnostics(last) && std::memcmp(&last, &sentinel, sizeof(last)) == 0,
            "A disabled fallback diagnostic must leave the caller output unchanged");
    placement.radius = 23;
    require(read_diagnostics(last) && std::memcmp(&last, &before_disabled, sizeof(last)) == 0,
            "Native mode must not replace the last diagnostic or its counters");
    grid.fill(0);
    require(run(x, y) == 0 && read_diagnostics(last) &&
                std::memcmp(&last, &before_disabled, sizeof(last)) == 0,
            "Native success must preserve existing diagnostic history");

    grid.fill(0);
    grid[(cy - 1) * width + cx - 1] = 0x20;
    require(find_cell(grid, width, height, {x, y}, 1, 24, point) &&
            point.x == (cx - 1) * cell_size + 96 && point.y == (cy - 1) * cell_size + 96,
            "Sea movement must select water in stable ring order");
    grid.fill(0x4000);
    require(find_cell(grid, width, height, {x, y}, 2, 1, point) &&
            point.x == (cx - 1) * cell_size + 96 && point.y == (cy - 1) * cell_size + 96,
            "Air movement must preserve the z38 bypass of ground occupancy flags");
    require(!find_cell(grid, width, height, {-1, 1}, 0, 24, point),
            "Negative origin must not silently truncate into the map");

    write(image, world_slot, previous_world);
    write(div3_slot, 0, previous_div3);
    placement = previous_placement;
    diagnostics = previous_diagnostics;
    require(manager.remove("unit exit fallback") && manager.count() == 0, "The exit call patches must roll back");
    for (const auto& request : requests)
        require(std::equal(request.expected.begin(), request.expected.end(), image + request.rva),
                "Removal must restore all three original placement calls");
}

void verify_city_capture_spell_names(rf::HookManager& manager, std::uint8_t* image) {
    constexpr std::array resumes{0x271b6du, 0x27361du};
    constexpr std::array skips{0x271bfcu, 0x273693u};
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    auto* const cities = image + 0x809960;
    std::array<std::uint8_t, 0x1c * 8> saved{};
    std::memcpy(saved.data(), cities, saved.size());
    std::array<std::byte, 0xb0> target{}, other{};
    write(target.data(), 4, std::uint16_t{1});
    write(target.data(), 6, std::int16_t{1});
    write(target.data(), 0x5e, std::int8_t{4});
    write(other.data(), 4, std::uint16_t{1});
    write(other.data(), 6, std::int16_t{1});
    write(other.data(), 0x5e, std::int8_t{1});
    std::array<std::byte*, 2> targets{nullptr, target.data()}, others{nullptr, other.data()};
    for (const int player : {1, 4}) {
        auto* const list = cities + 0x1c * player;
        write(list, 4, 2);
        write(list, 8, 2);
        write(list, 0x10, player == 4 ? targets.data() : others.data());
    }
    const auto plans = rf::city_capture_spell_name_plans(base);
    for (const auto& plan : plans) relocate_fixture_operand(image, plan.rva + 3, 0xc09970);
    manager.install("shared spell names", plans);
    require(manager.count() == 2 && manager.recheck() == 0, "Both spell name lookups must install together");
    for (std::size_t i = 0; i < plans.size(); ++i) {
        const auto inspect = reinterpret_cast<safetyhook::MidHookFn>(plans[i].destination);
        safetyhook::Context context{};
        context.edi = 4;
        context.ebx = 1;
        context.esi = 7;
        context.ecx = 1;
        context.esp = 0x1234;
        context.eflags = 0x246;
        inspect(context);
        require(context.eax == reinterpret_cast<std::uintptr_t>(target.data()) && context.eip == base + resumes[i] &&
                context.esi == 7 && context.edi == 4 && context.ebx == 1 && context.ecx == 1 &&
                context.esp == 0x1234 && context.eflags == 0x246,
                "The old town belongs to the target player and the caster lookup must keep its registers");
        targets[1] = nullptr;
        inspect(context);
        require(context.eip == base + skips[i] && context.esi == 7, "An empty city slot must bypass formatting");
        targets[1] = target.data();
        context.ecx = 2;
        inspect(context);
        require(context.eip == base + skips[i], "The name reader must honor the target city list bounds");
        context.ecx = 1;
        write(target.data(), 0x5e, std::int8_t{1});
        inspect(context);
        require(context.eip == base + skips[i], "A mismatched city owner must bypass formatting");
        write(target.data(), 0x5e, std::int8_t{4});
    }
    require(manager.remove("shared spell names"), "Spell name adapters must roll back together");
    for (const auto& plan : plans)
        require(std::equal(plan.expected.begin(), plan.expected.end(), image + plan.rva),
                "Spell name rollback must restore both original loads");
    std::memcpy(cities, saved.data(), saved.size());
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

    RONModBaseRegionClampDiagnosticsV1 diagnostics{};
    rf::region_lookup::read_diagnostics(diagnostics);
    const auto initial_count = diagnostics.count;
    const auto plan = rf::region_lookup::plan();
    using NativeLookup = int(__thiscall*)(const void*, const int*, const int*);
    const auto lookup = reinterpret_cast<NativeLookup>(image + plan.rva);
    const int first = 0, last = 7, previous = 6, below = -25, above = 263;
    require(lookup(world.data(), &last, &last) == -12, "Fixture native split tile is incorrect");
    manager.install("shared region lookup", std::span(&plan, 1));
    require(manager.count() == 1 && manager.recheck() == 0, "Region hook bytes are not installed intact");
    require(lookup(world.data(), &last, &last) == -12 && lookup(world.data(), &previous, &last) == 5,
            "Native secondary region or primary region handling changed");
    rf::region_lookup::read_diagnostics(diagnostics);
    require(diagnostics.count == initial_count, "An in-map coordinate must not count as a clamp");
    require(lookup(world.data(), &below, &below) == 2 && lookup(world.data(), &above, &above) == -12,
            "The region clamp must enter the mapped native routine");
    rf::region_lookup::read_diagnostics(diagnostics);
    require(diagnostics.count == initial_count + 2 && diagnostics.requested_tile_x == above &&
            diagnostics.requested_tile_y == above && diagnostics.effective_tile_x == last &&
            diagnostics.effective_tile_y == last && diagnostics.region == -12 &&
            diagnostics.tile_width == 8 && diagnostics.tile_height == 8,
            "Clamp diagnostics must capture the requested and effective tile and the signed native region");
    require(lookup(world.data(), &above, &first) == 3 && lookup(world.data(), &below, &above) == 4,
            "Region clamp chose incorrect horizontal or vertical boundary");
    require(below == -25 && above == 263, "Region lookup mutated its caller's inputs");
    write(world.data(), 0x18, 0);
    require(lookup(world.data(), &above, &above) == 0, "Uninitialized region lookup must return unassigned");
    rf::region_lookup::read_diagnostics(diagnostics);
    require(diagnostics.count == initial_count + 4 && diagnostics.region == 4 &&
            diagnostics.requested_tile_x == below && diagnostics.effective_tile_x == first,
            "A closed world must retain the previous clamp snapshot");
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
        verify_ai_spy_production(manager, image.get());
        verify_caravan_capacity(manager, image.get());
        verify_civic_city_capacity(manager, image.get());
        verify_ai_city_spacing(manager, image.get());
        verify_ai_economy_divisor(manager, image.get());
        verify_ai_unit_planning(manager, image.get());
        verify_ai_training_limits(manager, image.get());
        verify_army_admission(manager, image.get());
        verify_ai_army_detach(manager, image.get());
        verify_autonomous_targeting(manager, image.get());
        verify_ai_gather_points(manager, image.get());
        verify_army_targeting(manager, image.get());
        verify_commerce_rate_ceiling(manager, image.get());
        verify_embark_search(manager, image.get());
        verify_unit_soft_collision(manager, image.get());
        verify_placement_checks(manager, image.get());
        verify_mountain_diagnostics(manager, image.get());
        verify_region_lookup(manager, image.get());
        verify_city_capture_spell_names(manager, image.get());
        verify_command_package_dispatch(manager, image.get());
        verify_native_frame_work(manager, image.get());
        verify_script_work(manager, image.get());
        verify_mandatory_recovery_checkpoint(manager, image.get());
        verify_caravan_search_budget(manager, image.get());
        verify_caravan_search_resumes(manager, image.get());
        verify_gather_edge_refresh(manager, image.get());
        verify_boat_collision_rules(manager, image.get());
        verify_airbase_garrison(manager, image.get());
        verify_air_garrison_roster(manager, image.get());
        verify_native_training(manager, image.get());
        verify_unit_exit_origin(manager, image.get());
        verify_unit_exit_placement(manager, image.get());
        verify_unit_snapshot(image.get());
        verify_garrison_snapshot(manager, image.get());
        verify_river_search(manager, image.get());
        verify_integer_random_mapping(manager, image.get());
        verify_wide_region_candidates(manager, image.get());
        verify_weighted_region_choice(manager, image.get());
        verify_large_world_resource_assignment(manager, image.get());
        verify_territory_border_opacity(manager, image.get());
        verify_territory_border_width(manager, image.get());
        verify_minimap_mountains(manager, image.get());
        verify_smoke_underlay_guard(manager, image.get());
        verify_coast_blend(manager, image.get());
        verify_neighbor_blend(manager, image.get());
        verify_edge_canal_guard(manager, image.get());
        verify_map_size_profile_claims(argv[1]);
        verify_random_map_size_profiles(manager, image.get());
        verify_map_size_profiles(manager, image.get());
        verify_map_size_menu_labels(manager, image.get());
        verify_world_publication(manager, image.get());
        verify_world_generator(manager, image.get());
        verify_tree_donor(manager, image.get());
        verify_native_guard(manager, image.get());
        verify_mountain_prefilter();
        verify_ai_city_construction(manager, image.get());
        verify_unit_slot_room(manager, image.get());
        verify_audio_backend(manager, image.get(), argv[1]);
        verify_texture_paths(manager, image.get(), argv[1]);
        verify_category_labels(manager, image.get());
        verify_object_capacity_operands(manager, image.get());
        relocate_order_fixture(image.get(), disk);
        verify_gather_worker_chain();
        verify_order_cursor_preservation();
        verify_object_list_storage(manager, image.get());
        verify_scenario_export_layout(manager, image.get());
        verify_save_layout_probe(manager, image.get());
        verify_compressed_save_integrity(manager, image.get());
        verify_timer_stop_quiescence(image.get());
        verify_hidden_button_timer(image.get());
        verify_group_load_before_objects(image.get());
        verify_saved_world_load(manager, image.get());
        verify_scenario_import_axes(manager, image.get());
        std::cout << "PASS: shared gameplay and terrain rendering plans, relocated guards, and rollback\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
