#include "selection_group_spell.hpp"

#include <algorithm>
#include <bit>
#include <cstring>

namespace rf::selection_group_spell {
namespace {

static_assert(std::endian::native == std::endian::little);

// Casters inherit the header's owner. The optional target carries its own owner.
constexpr std::size_t operation_at = 0;
constexpr std::size_t offset_at = 4;
constexpr std::size_t total_at = 6;
constexpr std::size_t owner_at = 8;
constexpr std::size_t spell_at = 9;
constexpr std::size_t x_at = 11;
constexpr std::size_t y_at = 15;
constexpr std::size_t target_at = 19;
static_assert(target_at + 13 == header_size);
static_assert(max_casters <= UINT16_MAX);

template <class T>
T load(const std::uint8_t* bytes) noexcept {
    T value;
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

template <class T>
void store(std::uint8_t* bytes, T value) noexcept {
    std::memcpy(bytes, &value, sizeof(value));
}

bool valid_identity(const ObjectIdentity& id) noexcept {
    return id.index <= 32767 && id.generation != 0;
}

bool valid_cast(const Cast& cast) noexcept {
    if (!cast.operation || cast.owner >= 8 || cast.spell < 0x275 || cast.spell > 0x283 || cast.spell == 0x27e)
        return false;
    if (!cast.target) return cast.x == 0 && cast.y == 0;
    return valid_identity(*cast.target) && cast.target->owner < 10 &&
           ((cast.x >= 0 && cast.y >= 0) || (cast.x == -1 && cast.y == -1));
}

std::size_t fragment_count(std::size_t total, std::size_t offset) noexcept {
    if (total > max_casters || offset >= total || offset % casters_per_fragment != 0) return 0;
    return std::min(total - offset, casters_per_fragment);
}

struct Fragment {
    Cast cast;
    std::size_t offset, total;
    std::span<const std::uint8_t> casters;
};

ObjectIdentity caster_at(const std::uint8_t* bytes, std::uint8_t owner) noexcept {
    return {load<std::uint16_t>(bytes), owner, load<std::uint16_t>(bytes + 2), load<std::uint64_t>(bytes + 4)};
}

std::optional<Fragment> decode_fragment(std::span<const std::uint8_t> body) noexcept {
    if (body.size() <= header_size || body.size() > maximum_body_size) return std::nullopt;
    const auto* bytes = body.data();
    const auto offset = load<std::uint16_t>(bytes + offset_at);
    const auto total = load<std::uint16_t>(bytes + total_at);
    const auto count = fragment_count(total, offset);
    if (!count || body.size() != header_size + count * caster_size) return std::nullopt;

    const auto* target_bytes = bytes + target_at;
    const ObjectIdentity target{load<std::uint16_t>(target_bytes), target_bytes[2],
                                load<std::uint16_t>(target_bytes + 3), load<std::uint64_t>(target_bytes + 5)};
    const Cast cast{load<std::uint32_t>(bytes + operation_at), bytes[owner_at],
                    target == ObjectIdentity{} ? std::nullopt : std::optional{target},
                    load<std::uint16_t>(bytes + spell_at), load<std::int32_t>(bytes + x_at),
                    load<std::int32_t>(bytes + y_at)};
    if (!valid_cast(cast)) return std::nullopt;

    auto casters = body.subspan(header_size);
    for (std::size_t index = 0; index < casters.size(); index += caster_size) {
        if (!valid_identity(caster_at(casters.data() + index, cast.owner))) return std::nullopt;
    }
    return Fragment{cast, offset, total, casters};
}

bool newer(std::uint32_t operation, std::uint32_t previous) noexcept {
    const auto distance = operation - previous;
    return !previous || (distance != 0 && distance < 0x80000000u);
}

}

std::size_t encode_fragment(const Cast& cast, std::span<const ObjectIdentity> full_casters, std::size_t offset,
                            std::span<std::uint8_t> output) noexcept {
    const auto count = fragment_count(full_casters.size(), offset);
    const auto length = header_size + count * caster_size;
    if (!count || length > output.size() || !valid_cast(cast)) return 0;

    const auto casters = full_casters.subspan(offset, count);
    for (const auto& caster : casters) {
        if (caster.owner != cast.owner || !valid_identity(caster)) return 0;
    }

    auto* bytes = output.data();
    store(bytes + operation_at, cast.operation);
    store(bytes + offset_at, static_cast<std::uint16_t>(offset));
    store(bytes + total_at, static_cast<std::uint16_t>(full_casters.size()));
    bytes[owner_at] = cast.owner;
    store(bytes + spell_at, cast.spell);
    store(bytes + x_at, cast.x);
    store(bytes + y_at, cast.y);
    const auto target = cast.target.value_or(ObjectIdentity{});
    store(bytes + target_at, target.index);
    bytes[target_at + 2] = target.owner;
    store(bytes + target_at + 3, target.uid);
    store(bytes + target_at + 5, target.generation);
    bytes += header_size;
    for (const auto& caster : casters) {
        store(bytes, caster.index);
        store(bytes + 2, caster.uid);
        store(bytes + 4, caster.generation);
        bytes += caster_size;
    }
    return length;
}

bool valid_fragment(std::span<const std::uint8_t> body) noexcept {
    return decode_fragment(body).has_value();
}

std::optional<Complete> Assembly::accept(std::uint64_t revision, std::span<const std::uint8_t> body) noexcept {
    if (revision != revision_) {
        revision_ = revision;
        cast_ = {};
        total_ = 0;
    }
    if (!revision) return std::nullopt;
    const auto fragment = decode_fragment(body);
    if (!fragment) return std::nullopt;

    if (!fragment->offset) {
        if (!newer(fragment->cast.operation, cast_.operation)) return std::nullopt;
        cast_ = fragment->cast;
        total_ = fragment->total;
        received_ = 0;
        seen_.reset();
    } else if (!total_ || fragment->cast.operation != cast_.operation) {
        return std::nullopt;
    }

    if (fragment->cast != cast_ || fragment->total != total_ || fragment->offset != received_) {
        total_ = 0;
        return std::nullopt;
    }

    const auto* bytes = fragment->casters.data();
    const auto count = fragment->casters.size() / caster_size;
    for (std::size_t index = 0; index < count; ++index) {
        const auto caster = caster_at(bytes + index * caster_size, cast_.owner);
        if (seen_.test(caster.index)) {
            total_ = 0;
            return std::nullopt;
        }
        seen_.set(caster.index);
        casters_[received_++] = caster;
    }
    if (received_ != total_) return std::nullopt;

    total_ = 0;
    return Complete{cast_, std::span(casters_).first(received_)};
}

}
