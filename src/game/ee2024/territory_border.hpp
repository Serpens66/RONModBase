#pragma once

#include "hooks/manager.hpp"

#include <array>

namespace rf::territory_border {
// Published before releasing the game entry point. The render stubs only read it.
inline float width_multiplier = 1.0f;
std::array<HookRequest, 2> width_plans(std::uintptr_t image, bool enable);

inline HookRequest opacity_plan(std::uint8_t opacity) {
    // Replace the main vertex alpha argument before the original render initializer.
    return {"territory_border_opacity", 0x47fb67, {0x0f, 0xb6, 0x81, 0x5e, 0x01, 0x00, 0x00},
        HookKind::bytes, nullptr, nullptr, "territory_border_opacity", "ronmodbase",
        {0xb8, opacity, 0x00, 0x00, 0x00, 0x90, 0x90}};
}
}
