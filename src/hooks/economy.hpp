#pragma once

#include "hooks/manager.hpp"
#include <RoNFixes/economy.h>

namespace rf {
class EconomyDispatch {
    struct Subscriber {
        std::string owner;
        RONModBaseEconomySubscriberV1 callbacks;
    };
    std::vector<Subscriber> subscribers_;
    bool attached_{};
public:
    ~EconomyDispatch();
    void attach();
    void subscribe(std::string_view owner, const RONModBaseEconomySubscriberV1& subscription);
    void remove_last() noexcept;
    static std::vector<HookRequest> income_plans(std::uintptr_t base);
    static HookRequest queue_plan();
    void income(RONModBaseIncomeV1& event) const;
    void queue_work(RONModBaseQueueWorkV1& event) const;
};
}
