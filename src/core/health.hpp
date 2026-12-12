#pragma once
#include "platform.hpp"
#include <atomic>
#include <cstdio>
namespace rf {
// Report only the first failed invariant; never throw from a native callback.
inline void latch_runtime_failure(std::atomic<bool>& healthy,const char* component,const char* operation) noexcept {
    if(!healthy.exchange(false))return;
    char message[256]{};
    std::snprintf(message,sizeof(message),"multiplayer_lifecycle: protection degraded; component=%s operation=%s tid=%lu",component,operation,GetCurrentThreadId());
    runtime_event(message);
}
}
