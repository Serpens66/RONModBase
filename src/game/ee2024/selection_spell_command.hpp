#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace rf::selection_spell_command {

// Private identifiers in the host command registry and checked replay manifest.
inline constexpr std::uint8_t kind = 1;
inline constexpr std::uint8_t version = 1;
inline constexpr std::uint8_t area_kind = 2;
inline constexpr std::uint8_t area_version = 1;

struct ObjectIdentity {
    std::uint16_t index;
    std::uint8_t owner;
    std::uint16_t uid;
    // Must refer to a shared simulation generation, never a sender-local pointer or counter.
    std::uint64_t generation;
    bool operator==(const ObjectIdentity&) const = default;
};

struct NamedCast {
    ObjectIdentity caster;
    std::optional<ObjectIdentity> target;
    std::uint16_t spell;
    std::int32_t x, y;
    bool operator==(const NamedCast&) const = default;
};

inline constexpr std::size_t body_size = 36;
std::size_t encode_body(const NamedCast& command, std::span<std::uint8_t> output) noexcept;
std::size_t encode(const NamedCast& command, std::span<std::uint8_t> output) noexcept;
std::optional<NamedCast> decode(std::span<const std::uint8_t> body) noexcept;

}
