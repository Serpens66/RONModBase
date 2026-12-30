#include "core/module.hpp"
#include "core/platform.hpp"
#include "workshop_start.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>
#include <utility>
#include <vector>

namespace rf::local_mod_startup {
namespace {
constexpr std::uint32_t startup_site = 0x160d1e;
constexpr std::uint32_t workshop_init_call_site = 0x19fcfa;
constexpr std::uint32_t multiplayer_call = 0x196307;
constexpr std::uint32_t game_type_rva = 0x8ab374;
constexpr std::uint32_t workshop_init = 0x166ae0;
WorkshopStart workshop;
constexpr std::uint32_t manager_rva = 0xad6760;
constexpr std::uint32_t steam_user_rva = 0x1b3d0;
constexpr std::uint32_t read_status_rva = 0x6244e0;
constexpr std::uint32_t sort_priority_rva = 0x622cc0;
constexpr std::size_t can_write_offset = 0x184;
constexpr std::size_t disabled_offset = 0x185;
constexpr std::size_t package_author_offset = 0;
constexpr std::size_t package_storage_offset = 0x140;
constexpr std::size_t package_priority_offset = 0x144;
constexpr std::size_t package_timestamp_offset = 0x160;
constexpr std::uint32_t local_mod_storage = 7;
std::uintptr_t module_base;

struct PackageNode {
    PackageNode* next;
    PackageNode* previous;
    std::uintptr_t package;
};
struct PackageList {
    const PackageNode* sentinel;
    std::uint32_t count;
};
static_assert(offsetof(PackageList, count) == 4 && offsetof(PackageNode, package) == 8);

template<class T>
T& field(std::uintptr_t address, std::size_t offset) {
    return *reinterpret_cast<T*>(address + offset);
}

struct SavedPackage {
    std::uintptr_t package;
    std::uint64_t author;
    std::int32_t priority;
    FILETIME timestamp;
};

std::vector<SavedPackage> order_before_status_read;

using ManagerMethod = void(__thiscall*)(void*);

void apply_saved_local_status(safetyhook::Context&) {
    const auto manager = module_base + manager_rva;
    const auto& list = field<PackageList>(manager, 0);
    auto& can_write = field<bool>(manager, can_write_offset);
    if (!list.count || can_write || field<bool>(manager, disabled_offset)) return;
    // The native status reader dereferences SteamUser unconditionally.
    using SteamUserFn = void*(__cdecl*)();
    if (!reinterpret_cast<SteamUserFn>(module_base + steam_user_rva)()) return;
    std::vector<SavedPackage> original;
    try {
        original.reserve(list.count);
    } catch (const std::bad_alloc&) {
        runtime_event("local_mod_startup: could not reserve the local startup snapshot");
        return;
    }
    for (auto node = list.sentinel->next; node != list.sentinel; node = node->next) {
        const auto package = node->package;
        if (original.size() == list.count || !package || field<std::uint32_t>(package, package_storage_offset) != local_mod_storage) return;
        original.push_back({package, field<std::uint64_t>(package, package_author_offset),
                             field<std::int32_t>(package, package_priority_offset), field<FILETIME>(package, package_timestamp_offset)});
    }
    if (original.size() != list.count) return;

    auto* const instance = reinterpret_cast<void*>(manager);
    reinterpret_cast<ManagerMethod>(module_base + read_status_rva)(instance);

    bool reordered = false;
    for (const auto& saved : original) {
        field<std::uint64_t>(saved.package, package_author_offset) = saved.author;
        field<FILETIME>(saved.package, package_timestamp_offset) = saved.timestamp;
        reordered |= field<std::int32_t>(saved.package, package_priority_offset) != saved.priority;
    }
    can_write = false;
    if (reordered) order_before_status_read = std::move(original);
    runtime_event("local_mod_startup: applied saved local Enabled state and priority before asset initialization");
}

void restore_scan_order_before_workshop() {
    if (order_before_status_read.empty()) return;
    const auto original = std::exchange(order_before_status_read, {});
    const auto manager = module_base + manager_rva;
    const auto& list = field<PackageList>(manager, 0);
    if (list.count != original.size()) return;
    for (auto node = list.sentinel->next; node != list.sentinel; node = node->next) {
        if (std::none_of(original.begin(), original.end(), [node](const SavedPackage& saved) {
                return saved.package == node->package;
            })) return;
    }

    // Workshop discovery and the later full status read expect the original scan ranks.
    for (const auto& saved : original) {
        field<std::int32_t>(saved.package, package_priority_offset) = saved.priority;
    }
    reinterpret_cast<ManagerMethod>(module_base + sort_priority_rva)(reinterpret_cast<void*>(manager));
}

void before_menu_workshop(safetyhook::Context& context) {
    if (workshop.claim_menu()) {
        restore_scan_order_before_workshop();
        return;
    }
    // Preserve the menu's own first-run flag and telemetry, skipping only the duplicate call.
    context.eip = module_base + workshop_init_call_site + 5;
    runtime_event("local_mod_startup: Workshop already initialized on direct join");
}

void before_multiplayer(safetyhook::Context&) {
    const auto target = module_base + workshop_init;
    const auto type = field<unsigned>(module_base, game_type_rva);
    if (type != 5) return;
    const bool matches = workshop_entry_matches(reinterpret_cast<const void*>(target), module_base);
    if (!matches) runtime_event("local_mod_startup: unexpected Workshop entry on direct join");
    if (!workshop.claim_direct(type, matches)) return;
    restore_scan_order_before_workshop();
    runtime_event("local_mod_startup: starting Workshop before direct join");
    reinterpret_cast<void(__cdecl*)()>(target)();
    runtime_event("local_mod_startup: Workshop returned before direct join");
}
}

ModuleCheck check(const BuildIdentity& identity) {
    return is_ee2024(identity) ? ModuleCheck{Status::ok, "Honor saved local mod status and priority before loading startup assets"}
                              : ModuleCheck{Status::unsupported_build, "Unsupported local mod startup build"};
}

std::vector<HookRequest> hooks(const BuildIdentity&) {
    module_base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    return {{"local_mod_status_before_assets", startup_site,
             {0x33,0xc0,0xc7,0x45,0xe8,0x00,0x00,0x00,0x00}, HookKind::mid_hook,
             reinterpret_cast<void*>(apply_saved_local_status)},
            {"local_mod_restore_scan_order_before_workshop", workshop_init_call_site,
             {0xe8,0xe1,0x6d,0xfc,0xff}, HookKind::mid_hook,
             reinterpret_cast<void*>(before_menu_workshop)},
            {"local_mod_workshop_before_direct_join", multiplayer_call,
             {0xe8,0x54,0x0d,0xff,0xff}, HookKind::mid_hook,
             reinterpret_cast<void*>(before_multiplayer)}};
}
}
