#include "game/ee2024/selection_build_capture.hpp"

#include "game/ee2024/selection_call.hpp"
#include "game/ee2024/simulation_work.hpp"
#include "hooks/command_packages.hpp"

#include <intrin.h>

namespace rf::selection_build_capture {
namespace {

constexpr std::uintptr_t process_all_rva = 0x54c500;
constexpr std::uintptr_t send_rva = 0x54c1e0;
constexpr std::uintptr_t process_build_rva = 0x548110;
constexpr std::uintptr_t assign_builders_rva = 0x30fbe0;

std::uintptr_t image;
Observer observer;
thread_local std::uint64_t active_ticket;

using Send = void (__thiscall *)(std::uintptr_t package, void* peer, int transport);
using ProcessBuild = int (__thiscall *)(std::uintptr_t package, const std::uint8_t* payload);
using AssignBuilders = void (__thiscall *)(void* group, int slot, int owner, int queue, int order, int flag);

__declspec(noinline) void __fastcall process_solo(std::uintptr_t package, void*) {
    const simulation_work::Scope observers_excluded;
    if (observer.seal)
        observer.seal(package);
    CommandPackageDispatch::forward(image, reinterpret_cast<void*>(package),
                                    reinterpret_cast<std::uintptr_t>(_ReturnAddress()));
    if (observer.finish)
        observer.finish(package);
}

void __fastcall send_multiplayer(std::uintptr_t package, void*, void* peer, int transport) {
    if (observer.seal)
        observer.seal(package);
    reinterpret_cast<Send>(image + send_rva)(package, peer, transport);
}

__declspec(noinline) void __fastcall process_multiplayer(std::uintptr_t package, void*) {
    const simulation_work::Scope observers_excluded;
    CommandPackageDispatch::forward(image, reinterpret_cast<void*>(package),
                                    reinterpret_cast<std::uintptr_t>(_ReturnAddress()));
    if (observer.finish)
        observer.finish(package);
}

struct BuildScope {
    std::uint64_t enclosing = active_ticket;

    BuildScope() { active_ticket = 0; }
    ~BuildScope() { active_ticket = enclosing; }
};

int __fastcall process_build(std::uintptr_t package, void*, const std::uint8_t* payload) {
    // Even an unmatched nested receive suspends its enclosing build.
    const BuildScope scope;
    const auto ticket = observer.begin ? observer.begin(package, payload) : 0;
    active_ticket = ticket;
    const auto result = reinterpret_cast<ProcessBuild>(image + process_build_rva)(package, payload);
    active_ticket = 0;
    if (ticket && observer.end)
        observer.end(ticket);
    return result;
}

void __fastcall assign_builders(void* group, void*, int slot, int owner, int queue, int order, int flag) {
    if (active_ticket && slot >= 0 && order == 6 && flag == 1 && observer.success)
        observer.success(active_ticket, slot, owner, queue);
    reinterpret_cast<AssignBuilders>(image + assign_builders_rva)(group, slot, owner, queue, order, flag);
}

}

std::array<HookRequest, 5> plans(std::uintptr_t base, Observer callbacks) {
    image = base;
    observer = callbacks;
    const auto plan = [base](const char* name, unsigned call, std::uintptr_t target, auto bridge) {
        return HookRequest{name, call, selection_call::bytes(base + call, base + target), HookKind::bytes,
            nullptr, nullptr, "selection_build_orders", "ronmodbase",
            selection_call::bytes(base + call, reinterpret_cast<std::uintptr_t>(bridge))};
    };
    return {{plan("selection_build_solo_package", 0x53f17a, process_all_rva, process_solo),
             plan("selection_build_multiplayer_send", 0x540360, send_rva, send_multiplayer),
             plan("selection_build_multiplayer_receive", 0x53fa46, process_all_rva, process_multiplayer),
             plan("selection_build_decode", 0x54acd9, process_build_rva, process_build),
             plan("selection_build_assign", 0x30793b, assign_builders_rva, assign_builders)}};
}

}
