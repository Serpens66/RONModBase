#pragma once

#include "hooks/manager.hpp"

namespace rf::audio_backend {

HookRequest plan(std::uintptr_t base, bool prefer_xasl);

}
