#pragma once

#include "game/ee2024/unit_domains.hpp"
#include "hooks/manager.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <intrin.h>
#include <span>
#include <vector>

namespace rf::aircraft_orders {

inline constexpr std::uint32_t patrol_rva = 0x1e4350;
inline constexpr std::uint32_t strafe_rva = 0x1e48c0;
inline constexpr std::uint32_t type_is_rva = 0x25f7d0;
inline constexpr std::array<std::uint8_t, 11> patrol_entry{0x55,0x8b,0xec,0x83,0xec,0x0c,0x53,0x8b,0xd9,0x56,0x57};
inline constexpr std::array<std::uint8_t, 8> strafe_entry{0x55,0x8b,0xec,0x83,0xe4,0xf8,0x51,0x53};
inline constexpr std::array<std::uint8_t, 6> type_is_entry{0x55,0x8b,0xec,0x8b,0xd1,0x56};
using Patrol = void (__thiscall *)(void*, int, int, int, int, int, int);
using Strafe = void (__thiscall *)(void*, int, int, int, int, int, int, int);

inline std::uintptr_t image{};
inline void* original_patrol{};
inline void* original_strafe{};
inline std::vector<std::int32_t> filtered_aircraft_lines;

inline bool filter_order(const void* unit) {
    if (!image || !unit_domains::fixed_wing(unit)) return false;
    const auto* entry = static_cast<const std::uint8_t*>(unit);
    const auto owner = entry[9];
    if (owner >= 8) return false;
    const auto leader = image + 0xa3a390 + owner * 0x6eec;
    if ((*reinterpret_cast<const std::uint32_t*>(leader) & 5) != 1) return false;

    const auto* type = *reinterpret_cast<const void* const*>(entry + unit_domains::object_type_offset);
    using Is = int (__thiscall *)(const void*, int, int);
    const auto is = reinterpret_cast<Is>(image + type_is_rva);
    return std::ranges::any_of(filtered_aircraft_lines, [&](int line) { return is(type, line, 0) != 0; });
}

inline void __fastcall filter_patrol(void* unit, void*, int x, int y, int home_slot, int home_owner,
                                     int mode, int queue) {
    constexpr std::array<std::uintptr_t, 4> continuations{0x1eaeab, 0x243b51, 0x24f675, 0x250828};
    const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - image;
    if (!std::ranges::binary_search(continuations, caller) && filter_order(unit)) return;
    reinterpret_cast<Patrol>(original_patrol)(unit, x, y, home_slot, home_owner, mode, queue);
}

inline void __fastcall filter_strafe(void* unit, void*, int target, int target_owner, int home_slot, int home_owner,
                                     int force, int queue, int mode) {
    constexpr std::array<std::uintptr_t, 4> continuations{0x1ea9a1, 0x1eaadc, 0x1ead29, 0x24d25e};
    const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - image;
    if ((target >= 0 || target == -2) && !std::ranges::binary_search(continuations, caller) && filter_order(unit))
        return;
    reinterpret_cast<Strafe>(original_strafe)(unit, target, target_owner, home_slot, home_owner, force, queue, mode);
}

inline bool jumps_to(const std::uint8_t* source, const void* destination) noexcept {
    if (source[0] != 0xe9) return false;
    std::uint32_t displacement{};
    std::memcpy(&displacement, source + 1, sizeof(displacement));
    return reinterpret_cast<std::uintptr_t>(source + 5) + displacement == reinterpret_cast<std::uintptr_t>(destination);
}

// These x86 prologues have six position-independent bytes. SafetyHook
// appends a continuation jump, then the relay from the patched entry.
inline bool matches_inline_hook(const std::uint8_t* entry, std::span<const std::uint8_t> expected,
                                void* original, const void* replacement) noexcept {
    constexpr std::size_t displaced = 6;
    if (!original || expected.size() < displaced) return false;
    auto* trampoline = static_cast<std::uint8_t*>(original);
    auto* relay = trampoline + displaced + 5;
    return entry[5] == 0x90 && jumps_to(entry, relay) &&
        std::memcmp(entry + displaced, expected.data() + displaced, expected.size() - displaced) == 0 &&
        std::memcmp(trampoline, expected.data(), displaced) == 0 &&
        jumps_to(trampoline + displaced, entry + displaced) && jumps_to(relay, replacement);
}

inline void* trusted_entry(std::uintptr_t base, std::uint32_t rva, std::span<const std::uint8_t> expected,
                           void* original, const void* replacement) noexcept {
    auto* entry = reinterpret_cast<std::uint8_t*>(base + rva);
    if (std::memcmp(entry, expected.data(), expected.size()) == 0) return entry;
    if (!original || base != image) return nullptr;

    return matches_inline_hook(entry, expected, original, replacement) ? original : nullptr;
}

inline Patrol trusted_patrol(std::uintptr_t base) noexcept {
    return reinterpret_cast<Patrol>(trusted_entry(base, patrol_rva, patrol_entry, original_patrol,
                                                  reinterpret_cast<const void*>(filter_patrol)));
}

inline Strafe trusted_strafe(std::uintptr_t base) noexcept {
    return reinterpret_cast<Strafe>(trusted_entry(base, strafe_rva, strafe_entry, original_strafe,
                                                  reinterpret_cast<const void*>(filter_strafe)));
}

inline std::array<HookRequest, 3> plans() {
    constexpr auto feature = "ai_aircraft_order_filter";
    return {{
        {"filter new AI aircraft patrol orders", patrol_rva, {patrol_entry.begin(), patrol_entry.end()},
         HookKind::inline_hook, reinterpret_cast<void*>(filter_patrol), &original_patrol, feature, "ronmodbase"},
        {"filter new AI aircraft strafing orders", strafe_rva, {strafe_entry.begin(), strafe_entry.end()},
         HookKind::inline_hook, reinterpret_cast<void*>(filter_strafe), &original_strafe, feature, "ronmodbase"},
        {"native aircraft type matching", type_is_rva, {type_is_entry.begin(), type_is_entry.end()},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
    }};
}

}
