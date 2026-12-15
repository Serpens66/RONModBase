#pragma once

#include "hooks/manager.hpp"

#include <RoNFixes/minimap_terrain.h>
#include <array>
#include <vector>

namespace rf::minimap_drag {
std::uint32_t read_local_view(RONModBaseLocalMapViewV1* out, std::uint32_t size) noexcept;
std::uint32_t focus_local_view(std::uint64_t revision, std::int32_t x, std::int32_t y) noexcept;
std::uint32_t read_local_fog(std::uint64_t revision, const RONModBaseFogRectV1* rect,
                             std::uint8_t* levels, std::uint32_t capacity) noexcept;
std::uint32_t read_local_terrain(std::uint64_t revision, const RONModBaseMapRectV1* rect,
                                 RONModBaseLocalMapCellV1* cells, std::uint32_t capacity) noexcept;

class Dispatch {
public:
    ~Dispatch();
    void add(const RONModBaseLocalHudListenerV1& listener) { listeners_.push_back(listener); }
    void remove_last() noexcept { listeners_.pop_back(); }
    void attach(std::uintptr_t base, bool center) noexcept;
    void apply(safetyhook::Context& context) const noexcept;
    static std::array<HookRequest, 1> plans();

private:
    std::uintptr_t image_{};
    bool center_{};
    std::vector<RONModBaseLocalHudListenerV1> listeners_;
};
}
