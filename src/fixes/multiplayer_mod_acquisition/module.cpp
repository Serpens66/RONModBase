#include "core/module.hpp"
#include <windows.h>
#include <cstring>
#include <stdexcept>

namespace rf::multiplayer_mod_acquisition {
namespace {
constexpr std::uint32_t subscribe_return_rva = 0x1a96ad;
constexpr std::uint32_t dropdown_result_rva = 0x1a96ba;
constexpr std::uint32_t failure_return_rva = 0x1a966f;
constexpr std::uintptr_t package_enabled_offset = 0x150;
constexpr std::uint8_t failure_return[] = {0xb8,0x0a,0,0,0,0x5f,0x5e,0x8b,0xe5,0x5d,0xc2,0x04,0};
std::uintptr_t base;

void reject_missing_package(safetyhook::Context& context) {
    // SubscribeModNow returns the requested ModPackage in EAX, or null.
    if (!context.eax) context.eip = base + failure_return_rva;
}

void reject_inactive_package(safetyhook::Context& context) {
    // The native Dropdown test returns bool in AL. ESI still holds the package.
    // GameMod::init also requires the package's Enabled flag before it can load it.
    if (!(context.eax & 0xff) ||
        !*reinterpret_cast<const std::uint8_t*>(context.esi + package_enabled_offset))
        context.eip = base + failure_return_rva;
}
}

ModuleCheck check(const BuildIdentity& identity) {
    return is_ee2024(identity) ? ModuleCheck{Status::ok, "Reject unavailable multiplayer Workshop game mods"}
                              : ModuleCheck{Status::unsupported_build, "Unsupported multiplayer mod acquisition build"};
}

std::vector<HookRequest> hooks_at(std::uintptr_t image_base) {
    if (std::memcmp(reinterpret_cast<const void*>(image_base + failure_return_rva),
                    failure_return, sizeof(failure_return)))
        throw std::runtime_error("Workshop game mod failure return differs");
    base = image_base;
    return {{"workshop_mod_subscription_result", subscribe_return_rva, {0x8b,0xf0,0x85,0xf6,0x74,0x1d},
             HookKind::mid_hook, reinterpret_cast<void*>(reject_missing_package)},
            {"workshop_mod_dropdown_result", dropdown_result_rva, {0x84,0xc0,0x74,0x12,0x8b,0xce},
             HookKind::mid_hook, reinterpret_cast<void*>(reject_inactive_package)}};
}

std::vector<HookRequest> hooks(const BuildIdentity&) {
    return hooks_at(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
}
}
