#pragma once

#include <RoNFixes/minimap_terrain.h>
#include "hooks/manager.hpp"

#include <array>
#include <vector>

namespace rf::map_target_input {

class Dispatch {
public:
    ~Dispatch();
    void add(const RONModBaseMapTargetListenerV1& listener) { listeners_.push_back(listener); }
    void remove_last() noexcept { listeners_.pop_back(); }
    void attach(std::uintptr_t base) noexcept;
    static std::array<HookRequest, 4> plans(std::uintptr_t base);
    void main_map(safetyhook::Context& context) const noexcept;
    void minimap(safetyhook::Context& context) const noexcept;

private:
    bool handle(const RONModBaseMapTargetInputV1& input) const noexcept;
    std::uintptr_t image_{};
    std::vector<RONModBaseMapTargetListenerV1> listeners_;
};

}
