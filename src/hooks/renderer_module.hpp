#pragma once

#include "hooks/manager.hpp"
#include <RoNFixes/renderer_module.h>

namespace rf {
class RendererModuleDispatch {
public:
    RendererModuleDispatch() = default;
    ~RendererModuleDispatch();
    RendererModuleDispatch(const RendererModuleDispatch&) = delete;
    RendererModuleDispatch& operator=(const RendererModuleDispatch&) = delete;

    void subscribe(RONModBaseOnRendererModuleV1Fn callback);
    bool attach();
    std::vector<HookRequest> requests(std::uintptr_t executable) const;
    void loaded(void* module, bool supported) noexcept;
    void closing(void* module) noexcept;

private:
    std::vector<RONModBaseOnRendererModuleV1Fn> callbacks_;
    void* module_{};
    bool supported_{};
    bool attached_{};
};
}
