#pragma once

#include <RoNFixes/minimap_terrain.h>
#include "hooks/manager.hpp"

#include <array>
#include <vector>

namespace rf::map_target_input {

class Dispatch {
public:
    ~Dispatch();
    void add(const RONModBaseMapTargetListenerV1& listener);
    void add(const RONModBaseMapTargetListenerV2& listener);
    void remove_last() noexcept { listeners_.pop_back(); }
    void attach(std::uintptr_t base) noexcept;
    static std::array<HookRequest, 4> plans(std::uintptr_t base);
    static HookRequest native_target_guard();
    void main_map(safetyhook::Context& context) const noexcept;
    void minimap(safetyhook::Context& context) const noexcept;

private:
    struct Listener {
        RONModBaseMapTargetListenerV1 projected{};
        RONModBaseMapTargetListenerV2 native{};
    };
    bool handle(const RONModBaseMapTargetInputV1& input, std::uintptr_t click_console = 0) const noexcept;
    std::uintptr_t image_{};
    std::vector<Listener> listeners_;
};

// Intermediate native calls share the owning gesture only on this thread.
void observe_group(void* package, const void* group) noexcept;
bool capture_command(void* package, const std::uint8_t* payload, std::int16_t size) noexcept;

}
