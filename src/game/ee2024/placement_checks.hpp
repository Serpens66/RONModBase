#pragma once

#include "hooks/manager.hpp"
#include <RoNFixes/buildings.h>
#include <array>

namespace rf {

class PlacementChecks {
    std::array<std::vector<RONModBaseOnPlacementCheckV1Fn>, 2> observers_;
    bool attached_{};

public:
    ~PlacementChecks();
    void subscribe(std::uint32_t source, RONModBaseOnPlacementCheckV1Fn observer);
    void remove_last(std::uint32_t source) noexcept;
    void attach();

    static std::vector<HookRequest> plans(std::uintptr_t base, std::uint32_t source);
    void notify(std::uintptr_t base, const RONModBasePlacementCheckV1& event) const noexcept;
};

}
