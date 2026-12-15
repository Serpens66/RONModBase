#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/army_mustering.hpp"
#include "game/ee2024/path_search_budget.hpp"
#include "game/ee2024/simulation_work.hpp"
#include "game/ee2024/unit_path_slices.hpp"
#include "hooks/simulation_state.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
constexpr unsigned basis_rva = 0x2837c1;
constexpr unsigned class_end_rva = 0x28385d;
constexpr unsigned first_compare_rva = 0x2840d4;
constexpr unsigned second_compare_rva = 0x2847bd;
constexpr unsigned objects_rva = 0x80aec0;
constexpr unsigned world_rva = 0x806188;
constexpr unsigned block_step = 0x300;
constexpr unsigned tile_step = 0xc0;
constexpr unsigned unit_step = 0x30;
constexpr unsigned unknown_step = 0x60;
constexpr unsigned stock_multiplier = 50;
constexpr unsigned unit_multiplier = 500;
constexpr unsigned block_multiplier = 247;
constexpr unsigned tile_multiplier = 181;
constexpr unsigned untouched = 0x13572468;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class T>
void put(void* address, std::ptrdiff_t offset, T value) {
    std::memcpy(static_cast<std::uint8_t*>(address) + offset, &value, sizeof(value));
}

template<class T>
T read(const void* address, std::ptrdiff_t offset) {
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

void relocate_fixture_operands(std::uint8_t* image) {
    struct Operand { unsigned rva; unsigned preferred_va; };
    constexpr std::array operands{
        Operand{0x2837e8, 0xc0aec0}, Operand{0x28380a, 0xc06188}, Operand{0x28384d, 0xc06188},
    };
    const auto mapped_delta = read<unsigned>(image, operands.front().rva) - operands.front().preferred_va;
    const auto target_delta = reinterpret_cast<std::uintptr_t>(image) - 0x400000;
    for (const auto& operand : operands) {
        const auto mapped = read<unsigned>(image, operand.rva);
        require(mapped == operand.preferred_va + mapped_delta,
                "Unexpected absolute operand in the mapped A* fixture");
        if (mapped_delta != target_delta)
            write_mapped(image, operand.rva, operand.preferred_va + target_delta);
    }
}

enum class Stop { absent, class_end, first_continue, first_limit, second_continue, second_limit, unit_slice, muster_released, muster_retry };
Stop stopped;
safetyhook::Context observed{};
std::uintptr_t entry_stack;

__declspec(naked) void return_to_fixture() { __asm ret }

template<Stop site>
void observe(safetyhook::Context& context) {
    stopped = site;
    observed = context;
    context.eip = reinterpret_cast<std::uintptr_t>(return_to_fixture);
}

__declspec(naked) void __cdecl invoke_slice(void*, void*, void*, void*, unsigned) {
    __asm {
        push ebp
        mov ebp, esp
        push ebx
        push esi
        push edi
        push dword ptr [ebp+8]
        mov edi, [ebp+16]
        mov esi, [ebp+20]
        mov edx, [ebp+24]
        mov ebp, [ebp+12]
        mov eax, 0x13572468
        mov ebx, eax
        mov ecx, eax
        mov entry_stack, esp
        call dword ptr [esp]
        add esp, 4
        pop edi
        pop esi
        pop ebx
        pop ebp
        ret
    }
}

__declspec(naked) void __cdecl invoke_unit_slice(void*, std::uintptr_t, std::uintptr_t, unsigned, void*) {
    __asm {
        push ebp
        mov ebp, esp
        push esi
        push ebx
        mov eax, [ebp+12]
        mov edx, [ebp+16]
        mov esi, [ebp+20]
        mov ebx, [ebp+24]
        mov ecx, 32
        call dword ptr [ebp+8]
        pop ebx
        pop esi
        pop ebp
        ret
    }
}

class SearchFixture {
public:
    explicit SearchFixture(std::uint8_t* image) : image_(image) {
        put(unit_.data(), 0x18, unit_type_.data());
        put(unit_.data(), 0x6c, 0x4000U);
        put(unit_type_.data(), 0x248, 7U);
        put(slot_.data(), 0, unit_.data());
        put(world_.data(), 0, 75U);
        put(world_.data(), 0x18, 300U);
        write_mapped(image_, world_rva, world_.data());
        write_mapped(image_, objects_rva, slot_.data());
    }

    unsigned start(unsigned step, const char* label) {
        prepare(step);
        run(basis_rva, 1);
        require(stopped == Stop::class_end, label);

        const auto expected_width = step == unit_step ? 1200U : (step == tile_step ? 300U : 75U);
        require(read<unsigned>(frame(), -0x60) == expected_width &&
                read<unsigned>(frame(), -0x64) == (step == unit_step ? 4U : 1U) &&
                read<unsigned>(frame(), -0x7c) == (step == unit_step ? 2U : 1U) &&
                read<unsigned>(finder_.data(), 0x74) == 0x4000U,
                "The full native class initializer changed its grid, unit or resume state");
        const auto expected_ecx = step == unit_step ? reinterpret_cast<std::uintptr_t>(world_.data()) : 0U;
        require(observed.ecx == expected_ecx && observed.ebx == 0 && observed.esi == reinterpret_cast<std::uintptr_t>(unit_.data()),
                "Native class initialization did not preserve the expected registers");
        return read<unsigned>(frame(), -0x80);
    }

    void check_thresholds(unsigned step, unsigned expected_multiplier) {
        require(start(step, "Native class setup did not return to the expected checkpoint") == expected_multiplier,
                "The class did not receive its expected effective work multiplier");
        const auto limit = expected_multiplier * 64;
        for (const auto total : {limit - 1, limit, limit + 1}) {
            const auto prior = limit / 3;
            const auto current = total - prior;
            put(frame(), -0x6c, prior);
            put(frame(), -0x54, current);
            run(first_compare_rva, current);
            require(stopped == (total < limit ? Stop::first_continue : Stop::first_limit) &&
                    observed.ecx == total && observed.eax == limit && observed.edx == current &&
                    observed.ebx == untouched,
                    "First native work comparison used an incorrect value or threshold branch");

            put(finder_.data(), 0x84, untouched);
            run(second_compare_rva, current);
            require(stopped == (total < limit ? Stop::second_continue : Stop::second_limit) &&
                    observed.eax == total && observed.edx == limit && observed.ecx == step &&
                    observed.ebx == untouched && read<unsigned>(finder_.data(), 0x84) == 0,
                    "Second native work comparison changed its threshold or native zero store");
            require(read<unsigned>(frame(), -0x6c) == prior && read<unsigned>(frame(), -0x54) == current &&
                    read<unsigned>(frame(), -0x80) == expected_multiplier,
                    "A work comparison changed its live counters or budget");
        }
    }

    void check_callback_state(const rf::HookRequest& site, unsigned step, unsigned multiplier) {
        prepare(step);
        safetyhook::Context context{};
        context.xmm0.u64[0] = 0xfedcba9876543210ULL;
        context.xmm7.u64[1] = 0x0123456789abcdefULL;
        context.eflags = 0x246;
        context.edi = 0x1100;
        context.esi = 0x2200;
        context.edx = 0x3300;
        context.ecx = 0x4400;
        context.ebx = 0x5500;
        context.eax = 0x6600;
        context.ebp = reinterpret_cast<std::uintptr_t>(frame());
        context.esp = 0x7700;
        context.trampoline_esp = 0x8800;
        context.eip = 0x9900;
        std::array<std::byte, sizeof(context)> before_bytes{};
        std::memcpy(before_bytes.data(), &context, sizeof(context));
        const auto before_eip = context.eip;
        const auto before_frame = local_frame_;
        using MidHook = void(*)(safetyhook::Context&);
        reinterpret_cast<MidHook>(site.destination)(context);
        const auto changed = step == block_step || step == tile_step;
        require(context.eip == (changed ? reinterpret_cast<std::uintptr_t>(image_ + basis_rva + 7) : before_eip),
                "Budget callback changed unrelated native control flow");
        context.eip = before_eip;
        require(std::memcmp(before_bytes.data(), &context, sizeof(context)) == 0,
                "Budget callback changed native registers, flags or stack state");
        if (changed) {
            require(read<unsigned>(frame(), -0x80) == multiplier, "Budget callback wrote the wrong multiplier");
            put(frame(), -0x80, untouched);
        }
        require(before_frame == local_frame_, "Budget callback touched unrelated native frame locals");
    }

private:
    std::uint8_t* frame() { return local_frame_.data() + 0xa0; }

    void prepare(unsigned step) {
        local_frame_.fill(std::uint8_t{0x5a});
        put(frame(), +0xc, step);
        put(frame(), +0x10, 1U);
        put(frame(), -0x7c, 1U);
        put(frame(), -0x80, untouched);
    }

    void run(unsigned rva, unsigned current) {
        stopped = Stop::absent;
        invoke_slice(image_ + rva, frame(), finder_.data(), unit_.data(), current);
        require(observed.ebp == reinterpret_cast<std::uintptr_t>(frame()) &&
                observed.esp == entry_stack - sizeof(std::uintptr_t) &&
                observed.edi == reinterpret_cast<std::uintptr_t>(finder_.data()) &&
                observed.esi == reinterpret_cast<std::uintptr_t>(unit_.data()),
                "Native A* code slice did not preserve its call stack or nonvolatile registers");
    }

    std::uint8_t* image_;
    alignas(4) std::array<std::uint8_t, 0xd0> local_frame_{};
    alignas(4) std::array<std::uint8_t, 0x88> finder_{};
    alignas(4) std::array<std::uint8_t, 0x70> unit_{};
    alignas(4) std::array<std::uint8_t, 0x24c> unit_type_{};
    alignas(4) std::array<std::uint8_t, 0x1c> world_{};
    alignas(4) std::array<std::uint8_t, 4> slot_{};
};

const std::array probes{
    rf::HookRequest{"observe A* class setup", class_end_rva, {0x0f,0xaf,0x55,0x0c,0x8b,0xce},
                    rf::HookKind::mid_hook, reinterpret_cast<void*>(observe<Stop::class_end>)},
    rf::HookRequest{"observe A* first continue", 0x2840e7, {0x83,0x7f,0x64,0,0x74,0x0c},
                    rf::HookKind::mid_hook, reinterpret_cast<void*>(observe<Stop::first_continue>)},
    rf::HookRequest{"observe A* first limit", 0x2845b5, {0x83,0x7f,0x64,0,0x0f,0x84,0xe6,0x01,0,0},
                    rf::HookKind::mid_hook, reinterpret_cast<void*>(observe<Stop::first_limit>)},
    rf::HookRequest{"observe A* second continue", 0x284a20, {0x33,0xc9,0x8b,0x75,0xe8},
                    rf::HookKind::mid_hook, reinterpret_cast<void*>(observe<Stop::second_continue>)},
    rf::HookRequest{"observe A* second limit", 0x2847de, {0x83,0x7d,0x10,0,0x0f,0x85,0x38,0x02,0,0},
                    rf::HookKind::mid_hook, reinterpret_cast<void*>(observe<Stop::second_limit>)},
};

std::int32_t admitted_frame = -1;

std::int32_t fixture_admitted_frame() noexcept { return admitted_frame; }

void check_frame_quota(SearchFixture& fixture, std::uint8_t* image) {
    using namespace rf::path_search_budget;
    constexpr unsigned game_rva = 0x8061ec;
    alignas(4) std::array<std::uint8_t, 0x554> game{};
    const auto previous_game = read<void*>(image, game_rva);
    write_mapped(image, game_rva, game.data());
    put(game.data(), 0x550, std::int32_t{11});
    FrameQuota quota{4, fixture_admitted_frame};
    attach(250, 250, &quota);
    rf::SimulationStateDispatch saved_state;
    saved_state.subscribe(quota_state_id, quota_state);
    fixture.check_thresholds(block_step, stock_multiplier);

    admitted_frame = 11;
    fixture.check_thresholds(block_step, 250);
    fixture.check_thresholds(tile_step, 250);
    fixture.check_thresholds(unit_step, unit_multiplier);
    fixture.check_thresholds(unknown_step, stock_multiplier);
    const auto mid_frame = quota.checkpoint(11);
    require(mid_frame.frame == 11 && mid_frame.spent == 3,
            "Block, tile and Unit starts must share the quota; unknown starts cannot charge it");
    const auto saved = saved_state.encode();
    const auto saved_checksum = saved_state.checksum();

    // A render or load callback cannot debit or reset the remaining grant for frame 11.
    admitted_frame = -1;
    fixture.check_thresholds(tile_step, stock_multiplier);
    fixture.check_thresholds(unit_step, unit_multiplier);
    admitted_frame = 11;
    fixture.check_thresholds(tile_step, 250);
    fixture.check_thresholds(block_step, stock_multiplier);
    require(quota.checkpoint(11).spent == 4 && quota.checkpoint(12).spent == 0,
            "The save records the spent quota only for its actual native frame");

    RONModBaseRouteSearchDiagnosticsV1 diagnostics{};
    require(read_diagnostics(diagnostics) && diagnostics.block_multiplier == 250 && diagnostics.tile_multiplier == 250 &&
            diagnostics.block_searches == 3 && diagnostics.tile_searches == 3 &&
            diagnostics.raised_block_searches == 1 && diagnostics.raised_tile_searches == 2 &&
            diagnostics.quota_stock_searches == 1 && diagnostics.unit_grants == 1,
            "Route diagnostics conflated stock fallback, unadmitted calls or Unit grants");
    require(saved_state.checksum() != saved_checksum, "Spending another grant did not affect the checksum");
    auto corrupted = saved;
    corrupted.back() = 1;
    require(!saved_state.decode(corrupted) && quota.checkpoint(11).spent == 4,
            "An invalid checkpoint overwrote the running state");
    put(game.data(), 0x550, std::int32_t{12});
    require(!saved_state.decode(saved), "A quota checkpoint was accepted for a different native frame");
    const auto next_frame = saved_state.encode();
    put(game.data(), 0x550, std::int32_t{11});
    saved_state.reset();
    require(quota.checkpoint(11).spent == 0, "A new world reused the previous world's allowance");
    require(saved_state.decode(saved) && saved_state.checksum() == saved_checksum,
            "Could not rebind the saved allowance and checksum to the restored native frame");
    fixture.check_thresholds(block_step, 250);
    fixture.check_thresholds(tile_step, stock_multiplier);
    admitted_frame = 10;
    fixture.check_thresholds(tile_step, stock_multiplier);
    admitted_frame = 12;
    put(game.data(), 0x550, std::int32_t{12});
    fixture.check_thresholds(block_step, 250);
    require(quota.checkpoint(12).spent == 1, "A fresh native frame did not reset the shared allowance");
    require(saved_state.decode(next_frame) && quota.checkpoint(12).spent == 0,
            "Saving after the native increment must start the next frame with an unused allowance");
    fixture.check_thresholds(tile_step, 250);
    require(saved_state.decode({}) && quota.checkpoint(12).spent == 0,
            "A legacy save retained a stale allowance from another world");
    admitted_frame = -1;
    attach(block_multiplier, 0);
    fixture.check_thresholds(block_step, block_multiplier);
    fixture.check_thresholds(tile_step, stock_multiplier);
    require(read_diagnostics(diagnostics) && diagnostics.block_searches == 1 && diagnostics.tile_searches == 1 &&
            diagnostics.raised_block_searches == 1 && !diagnostics.raised_tile_searches && !diagnostics.quota_stock_searches,
            "A fixed policy misreported its unclaimed class or retained the previous policy counters");
    attach(block_multiplier, tile_multiplier);
    write_mapped(image, game_rva, previous_game);
}

void check_rejected_guards(rf::HookManager& manager, std::uint8_t* image, std::span<const rf::HookRequest> plans) {
    for (const auto& plan : plans) {
        require(!plan.expected.empty(), "A path budget plan is missing its original guard");
        const auto rva = plan.rva + static_cast<unsigned>(plan.expected.size()) - 1;
        const auto good = image[rva];
        const auto altered = static_cast<std::uint8_t>(good ^ 1);
        write_mapped(image, rva, altered);
        bool rejected = false;
        try { manager.install("altered path budget bytes", plans); }
        catch (const std::runtime_error&) { rejected = true; }
        require(rejected && manager.count() == 0 && image[rva] == altered,
                "Altered native guard was accepted, overwritten or left a partially active plan");
        write_mapped(image, rva, good);
    }
}
void check_unit_slices(rf::HookManager& manager, std::uint8_t* image) {
    constexpr unsigned game_rva = 0x8061ec, daemon_rva = 0x8061bc, pop_rva = 0xa3a390 + 0x9e0;
    constexpr unsigned fresh = 0x288ebd, resumed = 0x288f58, collision = 0x1fa57b;
    alignas(4) std::array<std::byte, 0x824> game{};
    alignas(4) std::array<std::byte, 0x8c> blocker{};
    std::array<int, 8> daemon{};
    const auto previous_game = read<void*>(image, game_rva);
    const auto previous_daemon = read<void*>(image, daemon_rva);
    const auto previous_population = read<int>(image, pop_rva);
    write_mapped(image, game_rva, game.data());
    write_mapped(image, daemon_rva, daemon.data());
    write_mapped(image, pop_rva, 200);
    put(game.data(), 0x550, std::int32_t{11});

    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto daemon_address = reinterpret_cast<std::uintptr_t>(daemon.data());
    const auto plans = rf::unit_path_slices::plans(base);
    check_rejected_guards(manager, image, plans);
    std::array unit_probes{
        rf::HookRequest{"observe Unit fresh division", 0x288ed5, {0x83,0x7d,0x14,0,0xa3},
            rf::HookKind::mid_hook, reinterpret_cast<void*>(observe<Stop::unit_slice>)},
        rf::HookRequest{"observe Unit resumed division", 0x288f70, {0x8b,0x55,0x10,0x8d,0x0c,0xf5,0,0,0,0},
            rf::HookKind::mid_hook, reinterpret_cast<void*>(observe<Stop::unit_slice>)},
        rf::HookRequest{"observe Unit collision threshold", 0x1fa590, {0x0f,0x8d,0x80,0,0,0},
            rf::HookKind::mid_hook, reinterpret_cast<void*>(observe<Stop::unit_slice>)},
    };
    // Guard a complete first store whose absolute operand may have been relocated by SEC_IMAGE.
    unit_probes[0].expected.insert(unit_probes[0].expected.end(), image + 0x288eda, image + 0x288ede);

    manager.install("Unit path fixture probes", unit_probes);
    manager.install("Unit path slices", plans);
    rf::unit_path_slices::attach(90);
    rf::SimulationStateDispatch saved;
    saved.subscribe(rf::unit_path_slices::state_id, rf::unit_path_slices::save_state);
    const auto invoke = [&](unsigned rva) {
        stopped = Stop::absent;
        if (rva == collision) invoke_unit_slice(image + rva, 0, daemon_address, 0, blocker.data());
        else invoke_unit_slice(image + rva, daemon_address, untouched, 0, blocker.data());
        require(stopped == Stop::unit_slice, "Unit path callback lost the native continuation");
        return rva == collision ? observed.ecx : observed.eax;
    };

    RONModBaseUnitPathSliceDiagnosticsV1 diagnostics{};
    daemon[0] = 5;
    require(invoke(fresh) == 20 && invoke(resumed) == 12 && invoke(collision) == 128,
            "Unadmitted work did not retain the original divisor and collision threshold");
    require(rf::unit_path_slices::read_diagnostics(diagnostics) && diagnostics.allowance_per_frame == 90 &&
            !diagnostics.active_frames && !diagnostics.fresh_searches && !diagnostics.resumed_searches,
            "Unadmitted work appeared in the local Unit path report");
    decltype(saved.encode()) checkpoint;
    {
        const rf::simulation_work::Scope work{base, game.data(), 11};
        require(invoke(fresh) == 55, "Fresh search kept the too-small z38 slice");
        checkpoint = saved.encode();
        daemon[0] = 1;
        require(invoke(resumed) == 33, "Resumed search did not share the fresh search pool");
        require(invoke(resumed) == 12 && invoke(fresh) == 55, "Exhaustion broke the two minimum slices");
        require(saved.decode(checkpoint) && invoke(resumed) == 33, "Save restore did not resume the same pool");
        daemon[0] = 5;
        write_mapped(image, pop_rva, 400);
        require(invoke(collision) == 32, "Collision threshold did not use population scaling");
        {
            const rf::simulation_work::Suspension modal;
            require(invoke(collision) == 128, "Suspended local work received the simulation policy");
        }
    }

    put(game.data(), 0x550, std::int32_t{12});
    require(!saved.decode(checkpoint), "A stale Unit search checkpoint was admitted");
    {
        const rf::simulation_work::Scope work{base, game.data(), 12};
        daemon[0] = 1;
        require(invoke(resumed) == 75 && invoke(fresh) == 55, "New frame did not refill the pool exactly once");
    }
    require(rf::unit_path_slices::read_diagnostics(diagnostics) && diagnostics.fresh_searches == 3 &&
            diagnostics.resumed_searches == 4 && diagnostics.minimum_overruns == 3 && diagnostics.active_frames == 3,
            "Unit path diagnostics lost a search, counted a collision check or rolled back on load");
    require(manager.remove("Unit path slices"), "Unit path slices rollback failed");
    for (const auto& plan : plans)
        require(std::equal(plan.expected.begin(), plan.expected.end(), image + plan.rva),
                "Unit path slices rollback altered the stock bytes");
    require(manager.remove("Unit path fixture probes") && manager.count() == 0, "Unit fixture probes remained installed");
    rf::unit_path_slices::attach(0);
    require(!rf::unit_path_slices::read_diagnostics(diagnostics) && diagnostics.fresh_searches == 3,
            "Inactive diagnostics changed the supplied output");
    write_mapped(image, game_rva, previous_game);
    write_mapped(image, daemon_rva, previous_daemon);
    write_mapped(image, pop_rva, previous_population);
}
void check_army_mustering(rf::HookManager& manager, std::uint8_t* image) {
    constexpr unsigned game_rva = 0x8061ec, army_lists = 0x809700, city_lists = 0x809960, leader = 0xa3a390;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    alignas(4) std::array<std::byte, 0x824> game{};
    alignas(4) std::array<std::byte, 0x98> army{};
    alignas(4) std::array<std::byte, 0x60> source{}, relief{};
    const std::array armies{army.data()};
    auto cities = std::array{source.data(), relief.data()};
    const auto write_list = [&](unsigned descriptor, int count, const auto& table) {
        write_mapped(image, descriptor + 4, count);
        write_mapped(image, descriptor + 8, count);
        write_mapped(image, descriptor + 0x10, table.data());
    };
    write_mapped(image, game_rva, game.data());
    write_list(army_lists, 1, armies);
    write_list(city_lists, 2, cities);
    write_mapped(image, leader, 1U);
    write_mapped(image, leader + 8, 0);
    write_mapped(image, leader + 0x408, 2);
    write_mapped(image, leader + 0x7e4, 3001);
    write_mapped(image, leader + 0x9e0, 1000);
    put(game.data(), 0x550, 12);
    put(army.data(), 0, std::int16_t{1});
    put(army.data(), 0x10, 99);
    put(army.data(), 0x18, 5);
    put(source.data(), 4, std::uint8_t{1});
    put(relief.data(), 4, std::uint8_t{1});

    const auto group = rf::army_mustering::plans(base);
    check_rejected_guards(manager, image, group);
    const std::array muster_probes{
        rf::HookRequest{"observe muster release", 0x2f4270, {0x83,0x7e,0x24,0,0x0f,0x85,0xfa,0,0,0},
            rf::HookKind::mid_hook, reinterpret_cast<void*>(observe<Stop::muster_released>)},
        rf::HookRequest{"observe native retry", 0x2f42f1, {0x8b,0x4e,0x20,0x85,0xc9},
            rf::HookKind::mid_hook, reinterpret_cast<void*>(observe<Stop::muster_retry>)},
    };
    manager.install("muster branch probes", muster_probes);
    manager.install("muster rule", group);
    rf::army_mustering::attach(30, 100);
    const auto invoke = [&](unsigned native) {
        stopped = Stop::absent;
        invoke_unit_slice(image + 0x2f4268, native, 0, reinterpret_cast<unsigned>(army.data()), nullptr);
        return stopped;
    };
    require(invoke(1) == Stop::muster_released, "Unadmitted work modified the native muster result");
    {
        const rf::simulation_work::Scope work{base, game.data(), 12};
        require(invoke(0) == Stop::muster_retry && invoke(1) == Stop::muster_retry, "Undersized AI army bypassed the size rule");
        put(army.data(), 0x10, 100);
        require(invoke(1) == Stop::muster_released, "Strength count was confused with the full roster");
        put(army.data(), 0x10, 99);
        put(relief.data(), 4, std::uint8_t{3});
        require(invoke(1) == Stop::muster_released, "Own siege did not retain the native release");
        put(relief.data(), 0x5e, std::int8_t{1});
        require(invoke(1) == Stop::muster_retry, "Foreign siege bypassed the z38 size rule");
        put(relief.data(), 4, std::uint8_t{1});
        put(army.data(), 0x24, 1);
        require(invoke(1) == Stop::muster_released, "A forced army was held");
        put(army.data(), 0x24, 0);
        put(source.data(), 0x5e, std::int8_t{1});
        require(invoke(1) == Stop::muster_released, "A lost muster city was treated as available");
        put(source.data(), 0x5e, std::int8_t{0});
        write_mapped(image, leader + 0x9e0, 2625);
        require(invoke(1) == Stop::muster_retry, "Seven eighths rounded down instead of preserving the z38 boundary");
        write_mapped(image, leader + 0x9e0, 2626);
        require(invoke(1) == Stop::muster_released, "Near-capacity army lost its release");
        write_mapped(image, leader + 0x9e0, 10);
        write_mapped(image, leader + 0x7e4, 389);
        put(army.data(), 0x10, 12);
        require(invoke(1) == Stop::muster_released, "A threshold of 12 should remain vanilla");
        write_mapped(image, leader + 0x7e4, 390);
        require(invoke(1) == Stop::muster_retry, "A threshold of 13 should apply the size rule");
        cities[1] = nullptr;
        require(invoke(1) == Stop::muster_released, "An incomplete city roster did not preserve the native result");
        cities[1] = relief.data();
        write_mapped(image, leader, 5U);
        require(invoke(1) == Stop::muster_released, "Human army received the AI threshold");
    }
    RONModBaseArmyMusteringDiagnosticsV1 diagnostics{};
    require(rf::army_mustering::read_diagnostics(diagnostics) && diagnostics.native_refusals == 1 &&
            diagnostics.held_by_size == 4 && diagnostics.accepted_by_size == 2 && diagnostics.exempted_releases == 4 &&
            diagnostics.unverified_releases == 2 && diagnostics.last_accepted_units == 12,
            "Muster diagnostics conflated stock, size, exemption or unverified decisions");
    require(manager.remove("muster rule") && manager.remove("muster branch probes") && manager.count() == 0,
            "Muster rule rollback failed");
    for (const auto& plan : group)
        require(std::equal(plan.expected.begin(), plan.expected.end(), image + plan.rva),
                "Muster rollback changed stock bytes");
    rf::army_mustering::attach(0, 0);
    require(!rf::army_mustering::read_diagnostics(diagnostics) && diagnostics.held_by_size == 4,
            "An inactive muster service changed the output");
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        require(argc == 2, "Expected the original Steam EE 2024 executable");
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
        relocate_fixture_operands(image.get());

        const auto plans = rf::path_search_budget::plans(reinterpret_cast<std::uintptr_t>(image.get()));
        const auto site = std::find_if(plans.begin(), plans.end(), [](const auto& plan) { return plan.rva == basis_rva; });
        require(site != plans.end() && site->kind == rf::HookKind::mid_hook && site->destination,
                "The production group does not own the native budget initializer");
        rf::HookManager manager(image.get(), identity.image_size);
        check_rejected_guards(manager, image.get(), plans);

        SearchFixture fixture(image.get());
        manager.install("A* flow probes", probes);
        fixture.check_thresholds(block_step, stock_multiplier);
        fixture.check_thresholds(tile_step, stock_multiplier);
        fixture.check_thresholds(unit_step, unit_multiplier);
        fixture.check_thresholds(unknown_step, stock_multiplier);

        rf::path_search_budget::attach(block_multiplier, tile_multiplier);
        fixture.check_callback_state(*site, block_step, block_multiplier);
        fixture.check_callback_state(*site, tile_step, tile_multiplier);
        fixture.check_callback_state(*site, unit_step, unit_multiplier);
        fixture.check_callback_state(*site, unknown_step, stock_multiplier);
        manager.install("shared fixed A* work budgets", plans);
        require(manager.count() == plans.size() + probes.size() && manager.recheck() == 0,
                "A* budget plan did not install with all native guards intact");
        fixture.check_thresholds(block_step, block_multiplier);
        fixture.check_thresholds(tile_step, tile_multiplier);
        fixture.check_thresholds(unit_step, unit_multiplier);
        fixture.check_thresholds(unknown_step, stock_multiplier);

        rf::path_search_budget::attach(0, tile_multiplier);
        fixture.check_thresholds(block_step, stock_multiplier);
        fixture.check_thresholds(tile_step, tile_multiplier);
        rf::path_search_budget::attach(block_multiplier, 0);
        fixture.check_thresholds(block_step, block_multiplier);
        fixture.check_thresholds(tile_step, stock_multiplier);
        check_frame_quota(fixture, image.get());

        require(manager.remove("shared fixed A* work budgets"), "A* work budget rollback failed");
        for (const auto& plan : plans)
            require(std::equal(plan.expected.begin(), plan.expected.end(), image.get() + plan.rva),
                    "A* work budget rollback did not restore original bytes");
        fixture.check_thresholds(block_step, stock_multiplier);
        fixture.check_thresholds(tile_step, stock_multiplier);
        fixture.check_thresholds(unit_step, unit_multiplier);
        fixture.check_thresholds(unknown_step, stock_multiplier);
        require(manager.remove("A* flow probes") && manager.count() == 0, "A* fixture probe rollback failed");
        check_unit_slices(manager, image.get());
        check_army_mustering(manager, image.get());
        std::cout << "PASS Unit path slices and native A* budget init, two threshold branches, class isolation, shared frame quota, checkpoint restore, guarded rollback\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

