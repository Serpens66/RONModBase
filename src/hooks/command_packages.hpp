#pragma once

#include "hooks/manager.hpp"
#include <RoNFixes/command_packages.h>
#include <array>

namespace rf {
std::array<HookRequest, 4> solo_checksum_plans(std::uintptr_t base);

class CommandPackageDispatch {
    struct Observer {
        RONModBaseOnCommandPackageV1Fn before;
        RONModBaseOnCommandPackageV1Fn after;
    };
    std::vector<Observer> observers_;
    std::uintptr_t base_{};
    bool attached_{};
    void* original_{};
public:
    ~CommandPackageDispatch();
    void subscribe(const RONModBaseCommandPackageSubscriberV1& subscription);
    void remove_last() noexcept;
    void attach(std::uintptr_t base);
    HookRequest plan();
    void execute(void* package, std::uintptr_t continuation) const;
    // Preserve the actual return site when a host call-site wrapper forwards a package.
    static void forward(std::uintptr_t image, void* package, std::uintptr_t continuation);
};
}
