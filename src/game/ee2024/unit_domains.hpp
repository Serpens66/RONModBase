#pragma once

#include <cstddef>
#include <cstdint>

namespace rf::unit_domains {

inline constexpr std::uint32_t object_type_offset = 0x18;
inline constexpr std::uint32_t domain_offset = 0x218;
inline constexpr std::uint32_t unit_flags_offset = 0x2b4;
inline constexpr std::uint32_t air_domain = 2;
inline constexpr std::uint32_t helicopter_flag = 0x20;

inline bool fixed_wing(const void* unit) noexcept {
    const auto* const entry = static_cast<const std::byte*>(unit);
    if (!entry) return false;
    const auto* const type = *reinterpret_cast<const std::byte* const*>(entry + object_type_offset);
    return type && *reinterpret_cast<const std::uint32_t*>(type + domain_offset) == air_domain &&
        !(std::to_integer<std::uint8_t>(type[unit_flags_offset]) & helicopter_flag);
}

}
