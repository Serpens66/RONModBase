#pragma once

#include "game/ee2024/build.hpp"
#include "hooks/manager.hpp"

namespace rf::mod_observation {

std::vector<HookRequest> artifact_hooks(const BuildIdentity& identity);

}
