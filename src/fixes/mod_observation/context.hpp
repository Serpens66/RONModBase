#pragma once

#include "core/module.hpp"

namespace rf::mod_observation {

std::vector<HookRequest> context_hooks(const BuildIdentity& identity);

}
