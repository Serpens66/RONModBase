#pragma once

#include "hooks/manager.hpp"

#include <array>
#include <set>

namespace rf::terrain_blends {

std::array<HookRequest, 5> coast_any_fertile_plans();
std::wstring_view tileset_name(std::uintptr_t tileset) noexcept;
int subtype_count(std::uintptr_t tileset, std::uint32_t category) noexcept;

class NeighborBlend {
public:
    ~NeighborBlend();
    void attach(std::uintptr_t base) noexcept;
    static std::array<HookRequest, 5> plans(std::uintptr_t base);
    bool matches(std::uintptr_t tileset) const noexcept;

    // Populated only during plugin preparation.
    std::set<std::wstring, std::less<>> tilesets;
    std::uintptr_t image{};
};

}
