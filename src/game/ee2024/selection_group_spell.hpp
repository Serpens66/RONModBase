#pragma once

#include "selection_spell_command.hpp"

#include <array>
#include <bitset>

namespace rf::selection_group_spell {

inline constexpr std::uint8_t kind = 3;
inline constexpr std::uint8_t version = 1;
inline constexpr std::size_t max_casters = 4224;
inline constexpr std::size_t casters_per_fragment = 31;
inline constexpr std::size_t header_size = 32;
inline constexpr std::size_t caster_size = 12;
inline constexpr std::size_t maximum_body_size = header_size + casters_per_fragment * caster_size;
inline constexpr std::size_t max_fragments = (max_casters + casters_per_fragment - 1) / casters_per_fragment;
static_assert(maximum_body_size <= 413);

using ObjectIdentity = selection_spell_command::ObjectIdentity;

struct Cast {
    std::uint32_t operation{};
    std::uint8_t owner{};
    std::optional<ObjectIdentity> target;
    std::uint16_t spell{};
    std::int32_t x{}, y{};
    bool operator==(const Cast&) const = default;
};

struct Complete {
    Cast cast;
    std::span<const ObjectIdentity> casters;
};

std::size_t encode_fragment(const Cast& cast, std::span<const ObjectIdentity> full_casters, std::size_t offset,
                            std::span<std::uint8_t> output) noexcept;
bool valid_fragment(std::span<const std::uint8_t> body) noexcept;

// Use one assembly per authenticated seat. Operation identifiers advance within
// a revision. The completed roster is borrowed until the next call.
class Assembly {
public:
    std::optional<Complete> accept(std::uint64_t revision, std::span<const std::uint8_t> body) noexcept;

private:
    std::uint64_t revision_{};
    Cast cast_{};
    std::size_t total_{};
    std::size_t received_{};
    std::array<ObjectIdentity, max_casters> casters_{};
    std::bitset<32768> seen_;
};

}
