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

// Existing launcher plans use 0 and 1 for package defaults. The additional
// values mark explicit choices without changing the mapping's size or layout.
enum class WorkshopOptionMode : std::uint32_t {
    package_disabled = 0,
    package_enabled = 1,
    launcher_disabled = 2,
    launcher_enabled = 3,
};

struct WorkshopOption {
    char id[RONFIXES_FEATURE_ID_MAX_BYTES + 1]{};
    std::uint32_t package{};
    WorkshopOptionMode mode{};
};

struct WorkshopPlan {
    std::uint32_t plugin_count{};
    std::uint32_t option_count{};
    std::array<WorkshopPlugin, 64> plugins{};
    std::array<WorkshopOption, 1024> options{};
    std::uint32_t rules_size{};
    std::array<char, 128 * 1024> rules{};
};
}
