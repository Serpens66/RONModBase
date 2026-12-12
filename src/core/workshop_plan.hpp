#pragma once

#include <RoNFixes/feature_status.h>
#include <array>
#include <cstdint>

namespace rf {
// The launcher owns the approved copies and this read-only mapping until the
// last game process exits. Only bounded, pointer-free records cross processes.
struct WorkshopPlugin {
    char id[RONFIXES_FEATURE_ID_MAX_BYTES + 1]{};
    wchar_t directory[1024]{};
    std::uint32_t package{};
};

struct WorkshopOption {
    char id[RONFIXES_FEATURE_ID_MAX_BYTES + 1]{};
    std::uint32_t package{};
    std::uint32_t enabled{};
};

struct WorkshopPlan {
    std::uint32_t plugin_count{};
    std::uint32_t option_count{};
    std::array<WorkshopPlugin, 64> plugins{};
    std::array<WorkshopOption, 256> options{};
};
}
