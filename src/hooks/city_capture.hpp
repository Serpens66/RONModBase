#pragma once

#include "hooks/manager.hpp"
#include <RoNFixes/city_capture.h>

namespace rf {
class CityCaptureDispatch {
    struct Subscriber {
        std::string owner;
        RONModBaseCityCaptureSubscriberV1 callbacks;
    };
    std::vector<Subscriber> subscribers_;
    bool attached_{};
    void* original_{};
public:
    ~CityCaptureDispatch();
    bool subscribe(std::string_view owner, const RONModBaseCityCaptureSubscriberV1& callbacks);
    void attach();
    HookRequest plan();
    static std::vector<HookRequest> veto_plans(std::uintptr_t base);
    bool allowed(const RONModBaseCityCaptureRequestV1& request) const noexcept;
    void captured(const RONModBaseCityCaptureEventV1& event) const noexcept;
    int transfer(void* cities, const RONModBaseCityCaptureRequestV1& request) const;
};

std::uint32_t building_room(std::uintptr_t base, std::int32_t player) noexcept;
}
