#pragma once

#include "core/module.hpp"
#include "hooks/context_dispatch.hpp"

namespace rf::mod_observation {

std::vector<HookRequest> context_hooks(const BuildIdentity& identity);
void bind_context_dispatch(ContextBegin begin, ContextEnd end) noexcept;

}
