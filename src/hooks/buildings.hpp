#pragma once

#include "hooks/manager.hpp"
#include <array>
#include <RoNFixes/buildings.h>

namespace rf {
int building_city(std::uintptr_t base, const void* objects, int owner, int slot, std::uint32_t uid) noexcept;
int building_city(std::uintptr_t base, int owner, int slot, std::uint32_t uid) noexcept;
bool is_live_building(std::uintptr_t base, const void* building) noexcept;

class BuildingDispatch {
    struct SitePolicy {
        std::string owner;
        RONModBaseConstructionSubscriberV1 callbacks;
    };
    struct WorkPolicy {
        std::string owner;
        RONModBaseConstructionWorkSubscriberV1 callbacks;
    };
    std::vector<RONModBaseOnBuildingCompletedV1Fn> completed_;
    std::vector<RONModBaseOnUnitTrainingV1Fn> training_;
    std::vector<SitePolicy> policies_;
    std::vector<RONModBaseOnConstructionDiagnosticV1Fn> diagnostics_;
    std::vector<WorkPolicy> work_policies_;
    bool attached_{};
    void* original_train_{};
    void* original_build_{};
    void* original_wall_{};
public:
    ~BuildingDispatch();
    void subscribe_training(RONModBaseOnUnitTrainingV1Fn observer);
    void remove_last_training() noexcept;
    std::array<HookRequest, 2> training_plans();
    int train(std::uintptr_t base, void* building, int type) const;
    void subscribe_completed(RONModBaseOnBuildingCompletedV1Fn completed);
    void subscribe_check(std::string_view owner, const RONModBaseConstructionSubscriberV1& subscription);
    void subscribe_work(std::string_view owner, const RONModBaseConstructionWorkSubscriberV1& subscription);
    void subscribe_diagnostic(RONModBaseOnConstructionDiagnosticV1Fn observer);
    void remove_last_diagnostic() noexcept;
    void remove_last_work() noexcept;
    void attach();
    std::vector<HookRequest> completion_plans(std::uintptr_t base);
    static HookRequest check_plan(std::uintptr_t base);
    static HookRequest work_plan();
    int construction_work(const void* building, const void* worker, const void* objects, int native_amount) const;
    int check_site(std::uintptr_t original, void* type, int x, int y, int owner, int slot, int* gather_capacity,
                   std::uintptr_t base = 0) const;
    void report_diagnostic(std::uintptr_t base, const void* type, const RONModBaseConstructionOutcomeV1& outcome) const;
    void activate(bool wall, void* building, const void* const* objects, std::uintptr_t caller,
                  int transfer, int start_effects, int construction) const;
};
}
