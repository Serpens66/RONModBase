#include "selection_spell_command.hpp"

#include "host_commands.hpp"

#include <array>
#include <bit>
#include <cstring>

namespace rf::selection_spell_command {
namespace {

static_assert(std::endian::native == std::endian::little);
constexpr int identity_size = 13;
constexpr int spell_offset = 2 * identity_size;
constexpr int x_offset = spell_offset + 2;
constexpr int y_offset = x_offset + 4;
static_assert(body_size == y_offset + 4);

template <class T>
void store(std::uint8_t* bytes, T value) noexcept {
    std::memcpy(bytes, &value, sizeof(value));
}

template <class T>
T load(const std::uint8_t* bytes) noexcept {
    T value;
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

bool valid_object(const ObjectIdentity& object, unsigned owners) noexcept {
    return object.index <= 32767 && object.owner < owners && object.generation != 0;
}

bool valid_spell(std::uint16_t spell) noexcept {
    return spell >= 0x275 && spell <= 0x2ab;
}

void store_identity(std::uint8_t* bytes, const ObjectIdentity& object) noexcept {
    store(bytes, object.index);
    bytes[2] = object.owner;
    store(bytes + 3, object.uid);
    store(bytes + 5, object.generation);
}

ObjectIdentity load_identity(const std::uint8_t* bytes) noexcept {
    return {load<std::uint16_t>(bytes), bytes[2], load<std::uint16_t>(bytes + 3), load<std::uint64_t>(bytes + 5)};
}

}

std::size_t encode_body(const NamedCast& command, std::span<std::uint8_t> output) noexcept {
    if (output.size() < body_size || !valid_object(command.caster, 8) ||
        (command.target && !valid_object(*command.target, 10)) || !valid_spell(command.spell))
        return 0;
    auto* body = output.data();
    store_identity(body, command.caster);
    store_identity(body + identity_size, command.target.value_or(ObjectIdentity{}));
    store(body + spell_offset, command.spell);
    store(body + x_offset, command.x);
    store(body + y_offset, command.y);
    return body_size;
}

std::size_t encode(const NamedCast& command, std::span<std::uint8_t> output) noexcept {
    std::array<std::uint8_t, body_size> body;
    if (!encode_body(command, body)) return 0;
    return host_commands::encode(kind, version, body, output);
}

std::optional<NamedCast> decode(std::span<const std::uint8_t> body) noexcept {
    if (body.size() != body_size)
        return std::nullopt;
    const auto caster = load_identity(body.data());
    const auto target = load_identity(body.data() + identity_size);
    const auto spell = load<std::uint16_t>(body.data() + spell_offset);
    const bool targeted = target != ObjectIdentity{};
    if (!valid_object(caster, 8) || (targeted && !valid_object(target, 10)) || !valid_spell(spell))
        return std::nullopt;
    return NamedCast{caster, targeted ? std::optional{target} : std::nullopt, spell,
                     load<std::int32_t>(body.data() + x_offset), load<std::int32_t>(body.data() + y_offset)};
}

}
