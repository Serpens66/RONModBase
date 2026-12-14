#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

namespace rf::selection_call {
inline std::vector<std::uint8_t> bytes(std::uintptr_t caller, std::uintptr_t target) {
    std::vector<std::uint8_t> call{0xe8, 0, 0, 0, 0};
    const auto displacement = static_cast<std::uint32_t>(target - (caller + call.size()));
    std::memcpy(call.data() + 1, &displacement, sizeof displacement);
    return call;
}
}
