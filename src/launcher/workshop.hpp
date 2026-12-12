#pragma once

#include "core/config.hpp"
#include "core/workshop_plan.hpp"
#include "mods/workshop_packages.hpp"

namespace rf {
enum class WorkshopAction { start, disabled, status, approve, revoke };
struct WorkshopRequest {
    WorkshopAction action{WorkshopAction::start};
    std::wstring selection;
};

class WorkshopSession {
    std::vector<workshop::StagedPackage> packages_;
    Handle mapping_;
public:
    bool prepare(const WorkshopRequest& request, const std::filesystem::path& game,
                 const Config& config, Log& log);
    HANDLE mapping() const noexcept { return mapping_.get(); }
};
}
