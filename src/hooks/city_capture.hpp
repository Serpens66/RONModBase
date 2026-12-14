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
    std::vector<RONModBaseOnCityCaptureRefusedV1Fn> refusal_observers_;
    void refused(const RONModBaseCityCaptureRequestV1& request, const char* owner, std::uintptr_t base) const noexcept;
    bool attached_{};
    void* original_{};
public:
    ~CityCaptureDispatch();
    bool subscribe(std::string_view owner, const RONModBaseCityCaptureSubscriberV1& callbacks);
    void subscribe_refusal(RONModBaseOnCityCaptureRefusedV1Fn callback);
    void attach();
    HookRequest plan();
    static std::vector<HookRequest> veto_plans(std::uintptr_t base);
    bool allowed(const RONModBaseCityCaptureRequestV1& request, std::uintptr_t base = 0) const noexcept;
    void captured(const RONModBaseCityCaptureEventV1& event) const noexcept;
    int transfer(void* cities, const RONModBaseCityCaptureRequestV1& request, std::uintptr_t base = 0) const;
};

class AssimilationUpgradeDispatch {
    std::vector<RONModBaseCheckAssimilationUpgradeV1Fn> callbacks_;
public:
    ~AssimilationUpgradeDispatch();
    void subscribe(RONModBaseCheckAssimilationUpgradeV1Fn callback) { callbacks_.push_back(callback); }
    void remove_last() noexcept { callbacks_.pop_back(); }
    void attach(std::uintptr_t base) noexcept;
    bool allows(std::int32_t original, std::int32_t target) const noexcept;
    static HookRequest plan(std::uintptr_t base);
};

std::vector<HookRequest> city_capture_spell_name_plans(std::uintptr_t base);
std::uint32_t building_room(std::uintptr_t base, std::int32_t player) noexcept;
}
