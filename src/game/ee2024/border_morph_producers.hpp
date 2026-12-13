#pragma once

#include "hooks/manager.hpp"

namespace rf::border_morph_producers {
// Activate alongside the complete wide morph renderer and shared walker writer.
std::vector<HookRequest> plans(std::uintptr_t base);
bool is_morph_walker_return(std::uintptr_t return_rva) noexcept;
}

