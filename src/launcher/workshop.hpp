#pragma once

#include "core/config.hpp"
#include "core/workshop_plan.hpp"
#include "mods/workshop_packages.hpp"
#include <memory>

namespace rf {
enum class WorkshopAction { start, disabled, status, approve, revoke };
struct WorkshopRequest {
    WorkshopAction action{WorkshopAction::start};
    std::wstring selection;
};

std::filesystem::path workshop_state();
std::vector<workshop::Package> discover_native_workshop(const std::filesystem::path& game, Log& log,
    std::vector<std::pair<std::string, std::string>>* rejected = nullptr);

class WorkshopSession {
    std::vector<workshop::StagedPackage> packages_;
    std::unique_ptr<WorkshopPlan> plan_;
    Handle mapping_;
public:
    void add(const workshop::Package& package, const std::filesystem::path& state,
             const std::map<std::string, bool, std::less<>>& overrides = {});
    void publish();
    WorkshopPlan& plan() {
        if (!plan_) plan_ = std::make_unique<WorkshopPlan>();
        return *plan_;
    }
    bool prepare(const WorkshopRequest& request, const std::filesystem::path& game,
                 const Config& config, Log& log);
    HANDLE mapping() const noexcept { return mapping_.get(); }
};
}
