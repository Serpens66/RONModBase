#pragma once

#include "hooks/manager.hpp"

namespace rf::camera_zoom {
inline constexpr std::uint32_t limit_rva = 0x444001;

inline HookRequest plan(std::uint32_t limit) {
    // The preceding SETE supplies EDX=0/1. Both alternatives preserve flags
    // and resume at the original zoom-lock TEST on the next instruction.
    HookRequest request{"camera_zoom_out_limit", limit_rva, {0x8d, 0x14, 0x55, 2, 0, 0, 0}, HookKind::bytes};
    request.feature_id = "camera_zoom_out_limit";
    if (limit == 2)
        request.replacement = {0xba, 2, 0, 0, 0, 0x90, 0x90}; // mov edx, 2
    else
        request.replacement = {0x8d, 0x52, 2, 0x90, 0x90, 0x90, 0x90}; // lea edx, [edx+2]
    return request;
}
}
