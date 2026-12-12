#pragma once
#include "core/module.hpp"

namespace rf::game_restart {
class Binding {
    bool retained_ = false;
public:
    Binding() = default;
    Binding(const Binding&) = delete;
    Binding& operator=(const Binding&) = delete;
    ~Binding();
    std::vector<HookRequest> prepare(std::uintptr_t base, HANDLE mapping);
    void retain() noexcept { retained_ = true; }
};
}
