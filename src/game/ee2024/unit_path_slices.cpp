#include "game/ee2024/unit_path_slices.hpp"
#include "game/ee2024/simulation_work.hpp"

#include <algorithm>
#include <cstring>

namespace rf::unit_path_slices {
namespace {
constexpr std::uintptr_t fresh_search = 0x288ebd, resumed_search = 0x288f58, collision = 0x1fa57b;
constexpr std::uintptr_t leaders = 0xa3a390, daemon_pointer = 0x8061bc;
constexpr std::uintptr_t leader_stride = 0x6eec, population_offset = 0x9e0;
constexpr unsigned fresh_work = 500, resumed_work = 300;

struct Checkpoint {
    std::int32_t frame{-1};
    std::uint32_t spent{};
};
static_assert(sizeof(Checkpoint) == 8);

std::uintptr_t image;
std::uint32_t allowance;
Checkpoint current;
thread_local RONModBaseUnitPathSliceDiagnosticsV1 diagnostics{};
thread_local std::int32_t last_observed_frame{-1};

template<class T>
T read(std::uintptr_t address) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof value);
    return value;
}

unsigned normalized(std::uintptr_t daemon, std::uintptr_t owner) noexcept {
    if (owner >= 8 || daemon < 0x10000 || daemon != read<std::uintptr_t>(image + daemon_pointer)) return 0;
    const auto repaths = std::clamp(read<int>(daemon + owner * sizeof(int)), 0, 1000000);
    const auto population = std::max(200, read<int>(image + leaders + leader_stride * owner + population_offset));
    return static_cast<unsigned>(std::clamp(repaths * 200 / population, 1, 5));
}

template<unsigned work, unsigned maximum_divisor, std::uintptr_t continuation>
void select_slice(safetyhook::Context& context) noexcept {
    if (!allowance) return;
    const auto frame = simulation_work::admitted_frame();
    if (frame < 0 || frame < current.frame) return;
    auto divisor = normalized(context.eax, context.esi);
    if (!divisor) return;
    if (frame != current.frame) current = {frame, 0};

    // Clamp the initial divisor too. z38 only capped the pool escalation loop.
    divisor = std::min(divisor, maximum_divisor);
    const auto remaining = allowance - current.spent;
    auto charge = work / (divisor * divisor);
    while (charge > remaining && divisor < maximum_divisor) {
        ++divisor;
        charge = work / (divisor * divisor);
    }
    // A unit still gets its minimum even after the pool is spent.
    current.spent += std::min(remaining, charge);
    if constexpr (work == fresh_work) ++diagnostics.fresh_searches;
    else ++diagnostics.resumed_searches;
    if (charge > remaining) ++diagnostics.minimum_overruns;
    if (last_observed_frame != frame) {
        ++diagnostics.active_frames;
        last_observed_frame = frame;
    }
    context.ecx = divisor;
    context.eax = 1;
    context.eip = image + continuation;
}

void select_collision_wait(safetyhook::Context& context) noexcept {
    if (!allowance || simulation_work::admitted_frame() < 0) return;
    const auto divisor = normalized(context.edx, context.eax);
    if (!divisor) return;
    if (divisor >= 4) context.ecx = 128;
    context.eax = 128;
    // The following native MOVSX and CMP replace the old comparison flags.
    context.eip = image + collision + 12;
}

std::int32_t native_frame() noexcept {
    return simulation_work::frame(simulation_work::live_game(image));
}

std::uint32_t __stdcall write(std::uint8_t* bytes, std::uint32_t length) noexcept {
    if (!allowance || length != sizeof(Checkpoint)) return 0;
    const auto frame = native_frame();
    const auto value = frame == current.frame ? current : Checkpoint{frame, 0};
    std::memcpy(bytes, &value, length);
    return 1;
}

std::uint32_t __stdcall validate(const std::uint8_t* bytes, std::uint32_t length) noexcept {
    if (!allowance || length != sizeof(Checkpoint)) return 0;
    const auto value = read<Checkpoint>(reinterpret_cast<std::uintptr_t>(bytes));
    const auto frame = native_frame();
    return frame >= 0 && value.frame == frame && value.spent <= allowance;
}

void __stdcall restore(const std::uint8_t* bytes, std::uint32_t length) noexcept {
    current = {};
    if (validate(bytes, length)) std::memcpy(&current, bytes, sizeof current);
    last_observed_frame = -1;
}
}

const RONModBaseSimulationStateV1 save_state{sizeof(save_state), 1, sizeof(Checkpoint), write, validate, restore};

std::array<HookRequest, 6> plans(std::uintptr_t base) {
    image = base;
    return {{
        {"unit_path_fresh_slice", fresh_search, {0x8b,0x0c,0xb0,0xb8,1,0,0,0}, HookKind::mid_hook,
         reinterpret_cast<void*>(select_slice<fresh_work, 3, fresh_search + 8>), nullptr, feature, "ronmodbase"},
        {"unit_path_resumed_slice", resumed_search, {0x8b,0x0c,0xb0,0xb8,1,0,0,0}, HookKind::mid_hook,
         reinterpret_cast<void*>(select_slice<resumed_work, 5, resumed_search + 8>), nullptr, feature, "ronmodbase"},
        {"unit_path_collision_wait", collision, {0x83,0x3c,0x82,4,0xb8,0x80,0,0,0,0x0f,0x4d,0xc8}, HookKind::mid_hook,
         reinterpret_cast<void*>(select_collision_wait), nullptr, feature, "ronmodbase"},
        {"unit_path_fresh_division", fresh_search + 8,
         {0x0f,0xaf,0xc9,0x3b,0xc8,0x0f,0x4c,0xc8,0xb8,0xf4,1,0,0,0x99,0xf7,0xf9}, HookKind::guard,
         nullptr, nullptr, feature, "ronmodbase"},
        {"unit_path_resumed_division", resumed_search + 8,
         {0x0f,0xaf,0xc9,0x3b,0xc8,0x0f,0x4c,0xc8,0xb8,0x2c,1,0,0,0x99,0xf7,0xf9}, HookKind::guard,
         nullptr, nullptr, feature, "ronmodbase"},
        {"unit_path_collision_apply", collision + 12,
         {0x0f,0xbf,0x83,0x88,0,0,0,0x3b,0xc1}, HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}

void attach(std::uint32_t allowance_per_frame) noexcept {
    allowance = allowance_per_frame;
    current = {};
    diagnostics = {};
    last_observed_frame = -1;
}

bool read_diagnostics(RONModBaseUnitPathSliceDiagnosticsV1& out) noexcept {
    if (!allowance) return false;
    out = diagnostics;
    out.allowance_per_frame = allowance;
    return true;
}
}
