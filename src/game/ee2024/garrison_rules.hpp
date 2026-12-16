#pragma once

#include "game/ee2024/aircraft_orders.hpp"
#include "hooks/manager.hpp"
#include <RoNFixes/shared_fixes.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>

namespace rf::garrison_rules {
inline constexpr std::uint32_t airbase = 447;
inline constexpr std::uint32_t strafe_order = aircraft_orders::strafe_rva;

struct Rule {
    std::uint32_t building;
    std::uint32_t domain;
    std::uint32_t behavior;
    std::string_view owner;
};

inline constexpr std::uint32_t key(std::uint32_t building, std::uint32_t domain) noexcept {
    return building * 4 + domain;
}

inline bool needs_airbase_ejection(const Rule& rule) noexcept {
    return rule.building == airbase && rule.domain != RONMODBASE_GARRISON_AIR &&
           rule.behavior == RONMODBASE_GARRISON_ALLOW;
}

inline std::span<const Rule> rules;
inline void* original;
inline std::uintptr_t image;

template<class T>
T read(const void* ptr, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(ptr) + offset, sizeof(value));
    return value;
}

inline int __fastcall can_garrison(void* type, void*, int building) {
    const auto domain = read<std::uint32_t>(type, 0x218);
    const auto rule = std::ranges::find_if(rules, [&](const Rule& entry) {
        return entry.building == static_cast<std::uint32_t>(building) && entry.domain == domain;
    });
    if (rule != rules.end() && rule->behavior == RONMODBASE_GARRISON_ALLOW) return 1;

    using Native = int(__thiscall*)(void*, int);
    return reinterpret_cast<Native>(original)(type, building);
}

inline void __fastcall airbase_exit(void* unit, void*, int target, int target_owner, int home, int home_owner,
                                    int force, int queue, int mode) {
    const auto* type = read<const void*>(unit, 0x18);
    if (!type || read<std::uint32_t>(type, 0x218) != RONMODBASE_GARRISON_AIR) return;

    // This CALL is reached only after a successful exit from a native airbase.
    const auto order = aircraft_orders::original_strafe ? aircraft_orders::trusted_strafe(image) :
        reinterpret_cast<aircraft_orders::Strafe>(image + strafe_order);
    if (order) order(unit, target, target_owner, home, home_owner, force, queue, mode);
}

inline constexpr std::uint32_t eligibility_rva = 0x21d7d0;
inline constexpr std::array<std::uint8_t, 6> eligibility_entry{0x55,0x8b,0xec,0x57,0x8b,0xf9};

inline bool trusted_eligibility(std::uintptr_t base) noexcept {
    const auto* entry = reinterpret_cast<const std::uint8_t*>(base + eligibility_rva);
    if (!image && !original && rules.empty())
        return std::memcmp(entry, eligibility_entry.data(), eligibility_entry.size()) == 0;
    // Calling a restored stock entry would silently bypass the active rules.
    return image == base && aircraft_orders::matches_inline_hook(entry, eligibility_entry, original,
        reinterpret_cast<const void*>(can_garrison));
}

inline HookRequest eligibility_plan() {
    return {"garrison_eligibility", eligibility_rva, {eligibility_entry.begin(), eligibility_entry.end()}, HookKind::inline_hook,
            reinterpret_cast<void*>(can_garrison), &original, "garrison_rules", "ronmodbase"};
}

inline HookRequest ejection_plan(std::uintptr_t base) {
    constexpr std::uint32_t site = 0x24d259;
    std::vector<std::uint8_t> bytes{0xe8,0,0,0,0};
    const auto displacement = reinterpret_cast<std::uintptr_t>(airbase_exit) - (base + site + 5);
    std::memcpy(bytes.data() + 1, &displacement, sizeof(displacement));
    return {"airbase_exit_order", site, {0xe8,0x62,0x76,0xf9,0xff}, HookKind::bytes, nullptr, nullptr,
            "garrison_rules", "ronmodbase", std::move(bytes)};
}
}
