#pragma once
#include "api.hpp"
#include "game/ee2024/build.hpp"
#include "hooks/manager.hpp"
#include <span>
#include <string_view>
namespace rf {
struct ModuleCheck { Status status; std::string_view reason; };
struct FixModule {
    std::string_view id;
    std::string_view description;
    ModuleCheck (*check)(const BuildIdentity&);
    std::vector<HookRequest> (*hooks)(const BuildIdentity&);
};
}
