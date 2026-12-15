#include "hooks/command_packages.hpp"
#include "hooks/preserve_thread_state.hpp"
#include "core/platform.hpp"
#include "game/ee2024/simulation_work.hpp"

#include <atomic>
#include <cstring>
#include <intrin.h>
#include <stdexcept>

namespace rf {
namespace {
std::atomic<CommandPackageDispatch*> dispatch{};
constexpr auto process_all = 0x54c500u;
constexpr auto turn_diagnostics_call = 0x53fb63u;
constexpr auto checksum_vtable = 0x73f920u;
constexpr auto checksum_vtable_assignment = 0x5365a1u;
constexpr auto diagnostic_checks = 0x536603u;
constexpr auto scenario_checks = 0x536a9fu;

struct ForwardedCall {
    void* package;
    std::uintptr_t continuation;
};
thread_local const ForwardedCall* forwarding;

struct Forwarding {
    const ForwardedCall* previous = forwarding;
    explicit Forwarding(const ForwardedCall* call) { forwarding = call; }
    ~Forwarding() { forwarding = previous; }
};

bool admitted_site(std::uintptr_t rva) noexcept {
    return rva == 0x53f112 || rva == 0x53f17f || rva == 0x53fa4b;
}

template<class T>
T read(const void* ptr, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(ptr) + offset, sizeof(value));
    return value;
}

void reduce_solo_checksum_walk(safetyhook::Context& context) noexcept {
    const auto table = read<std::uintptr_t>(reinterpret_cast<const void*>(context.ebp - 0x28), 0);
    const auto base = table - checksum_vtable;
    if (!base || read<std::uintptr_t>(reinterpret_cast<const void*>(context.ebp), 4) != base + turn_diagnostics_call + 5)
        return;

    const auto* game = simulation_work::live_game(base);
    if (!game || simulation_work::frame(game) < 0 || !read<std::int32_t>(game, 0x558) ||
        read<std::int32_t>(game, 0x55c) || simulation_work::editing(game) ||
        (read<std::uint8_t>(game, 0x820) & 0x14) || (read<std::uint8_t>(game, 0x823) & 8) ||
        read<std::uint8_t>(reinterpret_cast<const void*>(base + 0xaa51c4), 0) ||
        read<std::uint8_t>(reinterpret_cast<const void*>(base + 0x8065fc), 0)) return;

    // Keep the native scenario and script passes, including RunTimeEnv::close.
    context.edi = 0;
    context.eip = base + scenario_checks;
}

__declspec(noinline) void __fastcall execute_package(void* package, void*) {
    const auto continuation = forwarding && forwarding->package == package
        ? forwarding->continuation : reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const Forwarding consume{nullptr};
    dispatch.load(std::memory_order_acquire)->execute(package, continuation);
}

void notify(RONModBaseOnCommandPackageV1Fn observe, const RONModBaseCommandPackageV1& event) noexcept {
    if (!observe) return;
    const PreserveThreadState preserve;
    try { observe(&event); }
    catch (...) {
        try { runtime_event("command_package: plugin observer failed"); }
        catch (...) {}
    }
}
}

std::array<HookRequest, 4> solo_checksum_plans(std::uintptr_t base) {
    constexpr char feature[] = "solo_diagnostic_checksum";
    std::vector<std::uint8_t> vtable{0xc7,0x45,0xd8,0,0,0,0};
    const auto table = static_cast<std::uint32_t>(base + checksum_vtable);
    std::memcpy(vtable.data() + 3, &table, sizeof(table));
    return {{
        {"solo checksum calling site", turn_diagnostics_call, {0xe8,0xf8,0x69,0xff,0xff}, HookKind::guard,
         nullptr, nullptr, feature, "ronmodbase"},
        {"native checksum walker identity", checksum_vtable_assignment, std::move(vtable), HookKind::guard,
         nullptr, nullptr, feature, "ronmodbase"},
        {"reduce solo diagnostic traversal", diagnostic_checks, {0x51,0x8d,0x45,0xd8,0xc7,0x45,0xec,0,0,0,0},
         HookKind::mid_hook, reinterpret_cast<void*>(reduce_solo_checksum_walk), nullptr, feature, "ronmodbase"},
        {"preserve native scenario checks", scenario_checks,
         {0x8d,0x4d,0xd8,0xc7,0x45,0xec,0,0,0,0,0xc7,0x45,0xe8,1,0,0,0,0xe8,0x1b,0x10,6,0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}

CommandPackageDispatch::~CommandPackageDispatch() {
    if (attached_) dispatch.store(nullptr, std::memory_order_release);
}

void CommandPackageDispatch::subscribe(const RONModBaseCommandPackageSubscriberV1& subscription) {
    observers_.push_back({subscription.before, subscription.after});
}

void CommandPackageDispatch::remove_last() noexcept { observers_.pop_back(); }

void CommandPackageDispatch::attach(std::uintptr_t base) {
    base_ = base;
    CommandPackageDispatch* previous{};
    if (!dispatch.compare_exchange_strong(previous, this, std::memory_order_release))
        throw std::logic_error("Command package dispatcher is already in use");
    attached_ = true;
}

HookRequest CommandPackageDispatch::plan() {
    return {"execute_command_package", process_all, {0x53,0x8b,0xdc,0x83,0xec,0x08},
            HookKind::inline_hook, reinterpret_cast<void*>(execute_package), &original_,
            "command_package_execute", "ronmodbase"};
}

void CommandPackageDispatch::forward(std::uintptr_t image, void* package, std::uintptr_t continuation) {
    const ForwardedCall native_call{package, continuation};
    const Forwarding preserve{&native_call};
    reinterpret_cast<void(__thiscall*)(void*)>(image + process_all)(package);
}

void CommandPackageDispatch::execute(void* package, std::uintptr_t continuation) const {
    const auto* game = simulation_work::live_game(base_);
    const auto frame = simulation_work::frame(game);
    const auto length = read<std::int16_t>(package, 0x10);
    const bool valid = length > 0 && length <= 512;
    RONModBaseCommandPackageV1 event{sizeof(event), frame,
        read<std::uint32_t>(package, 0), read<std::int32_t>(package, 4), package,
        valid ? static_cast<const std::uint8_t*>(package) + 0x12 : nullptr,
        valid ? static_cast<std::uint32_t>(length) : 0};

    // Native editor commands can use the ordinary solo package call instruction.
    const bool admitted = valid && admitted_site(continuation - base_) && !simulation_work::editing(game);
    const simulation_work::Scope observers_excluded;
    for (const auto& observer : observers_) notify(observer.before, event);
    {
        const simulation_work::Scope native{base_, game, admitted ? frame : -1};
        reinterpret_cast<void(__thiscall*)(void*)>(original_)(package);
    }
    event.payload = nullptr;
    for (const auto& observer : observers_) notify(observer.after, event);
}
}
