#pragma once

#include "hooks/manager.hpp"
#include <cstring>

namespace rf::command_uid {
inline constexpr char feature[] = "unsigned_command_uid";

inline std::vector<HookRequest> plans(std::uintptr_t image) {
    const std::uint32_t uid_cache = image + 0x8bf6b0;
    std::vector<std::uint8_t> group_guard{0x0f, 0xbf, 0x0c, 0x4d, 0, 0, 0, 0};
    // The absolute indexed address is relocated by the Windows loader.
    std::memcpy(group_guard.data() + 4, &uid_cache, sizeof(uid_cache));
    const auto patch = [](const char* name, std::uint32_t rva, std::vector<std::uint8_t> guard) {
        auto replacement = guard;
        replacement[1] = 0xb7;
        return HookRequest{name, rva, std::move(guard), HookKind::bytes, nullptr,
            nullptr, feature, "ronmodbase", std::move(replacement)};
    };
    return {
        patch("come_out_uid", 0x5466c8, {0x0f, 0xbf, 0x00}),
        patch("building_unqueue_uid", 0x546830, {0x0f, 0xbf, 0x00}),
        patch("unit_unqueue_uid", 0x54687c, {0x0f, 0xbf, 0x00}),
        patch("repeat_command_group_uid", 0x54a2f8, std::move(group_guard)),
    };
}
}
