#include "game/ee2024/minimap_lifecycle.hpp"
#include "game/ee2024/minimap_selection.hpp"
#include "game/ee2024/minimap_zoom.hpp"

namespace rf::minimap_lifecycle {
namespace {
void before_init(safetyhook::Context& context) noexcept {
    minimap_selection::cancel(context.ebx);
    minimap_zoom::reset(context.ebx);
}
}

HookRequest init_plan() {
    return {"minimap_before_init", init_rva, {0xe8, 0xd9, 0x86, 0xff, 0xff}, HookKind::mid_hook,
            reinterpret_cast<void*>(before_init), nullptr, "minimap_lifecycle", "ronmodbase"};
}
}
