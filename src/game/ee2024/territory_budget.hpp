#pragma once

#include "hooks/manager.hpp"
#include <cstring>

namespace rf::territory_budget {
inline constexpr char feature[] = "territory_update_budget";

inline std::vector<HookRequest> plans(std::uint32_t blocks) {
    const auto patch = [blocks](const char* name, std::uint32_t rva, std::vector<std::uint8_t> guard) {
        auto replacement = guard;
        // Both signed comparisons use the same immediate budget.
        std::memcpy(replacement.data() + replacement.size() - sizeof(blocks), &blocks, sizeof(blocks));
        return HookRequest{name, rva, std::move(guard), HookKind::bytes, nullptr,
            nullptr, feature, "ronmodbase", std::move(replacement)};
    };
    return {
        patch("territory_budget_entry", 0x2b0ca2, {0x81, 0x78, 0x24, 0x00, 0x01, 0x00, 0x00}),
        patch("territory_budget_loop", 0x2b1113, {0x81, 0xf9, 0x00, 0x01, 0x00, 0x00}),
    };
}
}
