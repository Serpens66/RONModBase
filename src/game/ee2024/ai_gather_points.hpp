#pragma once

#include "hooks/manager.hpp"

#include <RoNFixes/shared_fixes.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <map>
#include <vector>

namespace rf::ai_gather_points {

inline constexpr std::uint32_t add_point_rva = 0x222e70;
using AddPoint = void (__thiscall *)(void*, int, int, int, int);
inline void* original_add_point{};
inline std::uintptr_t image{};
inline std::vector<std::int32_t> blocked_types;
struct DiagnosticCounters { std::array<std::atomic<std::uint64_t>, 8> owners{}; };
inline std::map<std::int32_t, DiagnosticCounters> diagnostics;

// Prepare only: keep allocation out of the existing native decision.
inline void prepare_diagnostic_type(std::int32_t type) { diagnostics.try_emplace(type); }

inline std::uint32_t read_diagnostics(std::int32_t owner, std::int32_t type,
    RONModBaseAiGatherPointDiagnosticsV1* output, std::uint32_t output_size) noexcept {
    if (!output || output_size != sizeof(*output) || owner < 0 || owner >= 8 || type < 0 ||
        !image || !original_add_point || !std::ranges::binary_search(blocked_types, type)) return 0;
    const auto found = diagnostics.find(type);
    if (found == diagnostics.end()) return 0;
    *output = {found->second.owners[owner].load(std::memory_order_relaxed)};
    return 1;
}

inline void __fastcall add_unless_blocked(void* building, void*, int x, int y, int action, int queue) {
    const auto* entry = static_cast<const std::uint8_t*>(building);
    if (image && entry && entry[9] < 8) {
        const auto* type = *reinterpret_cast<const std::uint8_t* const*>(entry + 0x18);
        if (type && std::ranges::binary_search(blocked_types, *reinterpret_cast<const std::int32_t*>(type + 4))) {
            const auto leader = image + 0xa3a390 + entry[9] * 0x6eec;
            if ((*reinterpret_cast<const std::uint32_t*>(leader) & 5) == 1) {
                const auto found = diagnostics.find(*reinterpret_cast<const std::int32_t*>(type + 4));
                if (found != diagnostics.end())
                    found->second.owners[entry[9]].fetch_add(1, std::memory_order_relaxed);
                return;
            }
        }
    }
    reinterpret_cast<AddPoint>(original_add_point)(building, x, y, action, queue);
}

inline HookRequest plan() {
    return {"filter new gather points on selected AI building types", add_point_rva,
            {0x55, 0x8b, 0xec, 0x6a, 0xff}, HookKind::inline_hook,
            reinterpret_cast<void*>(add_unless_blocked), &original_add_point,
            "ai_building_gather_point_filter", "ronmodbase"};
}

}
