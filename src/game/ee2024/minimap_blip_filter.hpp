#pragma once

#include <RoNFixes/minimap_terrain.h>

#include "hooks/manager.hpp"

#include <array>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace rf::minimap_blip_filter {

class Dispatch {
public:
    ~Dispatch();
    void add(const RONModBaseMinimapBlipFilterV1& filter);
    void remove_last() noexcept;
    void add_observer(const RONModBaseMinimapMarkerObserverV1& observer) { observers_.push_back(observer); }
    void remove_last_observer() noexcept { observers_.pop_back(); }
    using NativeRender = void (__thiscall *)(void*);
    void observe_render(void* map, NativeRender original) const;
    static HookRequest observation_plan(std::uintptr_t base);
    const std::string* button_owner(std::wstring_view name) const noexcept;
    void add_button(std::wstring_view name, const RONModBaseMinimapControlV1& control, std::string owner,
                    bool floating = false);
    void remove_button(std::wstring_view name) noexcept;
    bool click(void* pane, void* button, int direction) const noexcept;
    std::uintptr_t image() const noexcept { return image_; }
    void attach(std::uintptr_t base) noexcept;
    void apply(safetyhook::Context& context, std::uint32_t site, std::uint32_t category) const noexcept;
    static std::array<HookRequest, 10> plans();
    static std::array<HookRequest, 2> button_plans(std::uintptr_t base);
    static std::array<HookRequest, 5> floating_button_plans(std::uintptr_t base);
    void* pick_floating_button(int* x, int* y, int ignore_capture) const noexcept;

private:
    std::uintptr_t image_{};
    std::vector<RONModBaseMinimapBlipFilterV1> filters_;
    std::vector<RONModBaseMinimapMarkerObserverV1> observers_;
    void notify(const RONModBaseMinimapMarkerEventV1& event) const noexcept;
    struct Button {
        void* context;
        decltype(RONModBaseMinimapControlV1::click) click;
        std::string owner;
        bool floating;
    };
    const Button* find_button(void* pane, void* button) const noexcept;
    std::map<std::wstring, Button, std::less<>> buttons_;
};

}
