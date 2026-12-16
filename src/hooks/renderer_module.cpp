#include "hooks/renderer_module.hpp"
#include "core/platform.hpp"
#include "game/ee2024/build.hpp"

#include <atomic>
#include <cstring>
#include <format>
#include <stdexcept>

namespace rf {
namespace {
std::atomic<RendererModuleDispatch*> dispatcher{};
constexpr char service[] = "renderer_module";

void dispatch(RONModBaseOnRendererModuleV1Fn callback, const RONModBaseRendererModuleV1& event) noexcept {
    try { callback(&event); }
    catch (...) { runtime_event("renderer_module: plugin callback failed"); }
}

void on_loaded(safetyhook::Context& context) noexcept {
    auto* const current = dispatcher.load(std::memory_order_acquire);
    const auto module = reinterpret_cast<HMODULE>(context.eax);
    if (!current || !module) return;
    bool supported = false;
    try {
        const auto path = std::filesystem::path(module_path(module));
        const auto identity = inspect_binary(path);
        supported = is_ee2024_graphics(identity);
        runtime_event(std::format("Graphics={} SHA256={} GUID={} age={}",
            utf8(path.wstring()), identity.sha256, identity.guid, identity.age));
    } catch (...) {
        runtime_event("renderer_module: cannot identify loaded renderer");
    }
    current->loaded(module, supported);
}

void on_closing(safetyhook::Context& context) noexcept {
    if (auto* const current = dispatcher.load(std::memory_order_acquire))
        current->closing(reinterpret_cast<void*>(context.eax));
}
}

RendererModuleDispatch::~RendererModuleDispatch() {
    if (attached_) dispatcher.store(nullptr, std::memory_order_release);
}

void RendererModuleDispatch::subscribe(RONModBaseOnRendererModuleV1Fn callback) {
    if (attached_ || !callback) throw std::invalid_argument("Invalid renderer module subscription");
    callbacks_.push_back(callback);
}

bool RendererModuleDispatch::attach() {
    if (attached_) throw std::logic_error("Renderer module dispatcher is already attached");
    if (callbacks_.empty()) return false;
    RendererModuleDispatch* previous{};
    if (!dispatcher.compare_exchange_strong(previous, this, std::memory_order_release))
        throw std::logic_error("Renderer module dispatcher is already in use");
    attached_ = true;
    return true;
}

std::vector<HookRequest> RendererModuleDispatch::requests(std::uintptr_t executable) const {
    if (!attached_) return {};
    std::vector<std::uint8_t> loaded{0x68, 0, 0, 0, 0};
    std::vector<std::uint8_t> closing{0x50, 0xff, 0x15, 0, 0, 0, 0};
    const auto export_name = executable + 0x767d30;
    const auto free_library_slot = executable + 0x6c50c4;
    // Both absolute operands have already been relocated by the PE loader.
    std::memcpy(loaded.data() + 1, &export_name, sizeof export_name);
    std::memcpy(closing.data() + 3, &free_library_slot, sizeof free_library_slot);
    return {
        {"graphics_library_loaded", 0x14aec4, std::move(loaded), HookKind::mid_hook,
            reinterpret_cast<void*>(on_loaded), nullptr, service},
        {"graphics_library_unload", 0x14abcd, std::move(closing), HookKind::mid_hook,
            reinterpret_cast<void*>(on_closing), nullptr, service},
    };
}

void RendererModuleDispatch::loaded(void* module, bool supported) noexcept {
    if (!attached_ || !module || module == module_) return;
    if (module_) {
        runtime_event("renderer_module: new renderer opened before closing the current one");
        return;
    }
    module_ = module;
    supported_ = supported;
    const RONModBaseRendererModuleV1 event{sizeof(event), RONMODBASE_RENDERER_MODULE_LOADED, module, supported};
    for (const auto callback : callbacks_) dispatch(callback, event);
    if (observer_) observer_(true);
}

void RendererModuleDispatch::closing(void* module) noexcept {
    if (!attached_ || !module || module != module_) return;
    module_ = nullptr;
    const RONModBaseRendererModuleV1 event{sizeof(event), RONMODBASE_RENDERER_MODULE_CLOSING, module, supported_};
    for (auto it = callbacks_.rbegin(); it != callbacks_.rend(); ++it) dispatch(*it, event);
    if (observer_) observer_(false);
}
}
