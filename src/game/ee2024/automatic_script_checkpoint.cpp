#include "game/ee2024/automatic_script_checkpoint.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <limits>
#include <set>
#include <string_view>
#include <utility>

namespace rf::automatic_script_checkpoint {
namespace {

static_assert(sizeof(wchar_t) == 2 && std::endian::native == std::endian::little);
constexpr std::array<std::uint8_t, 4> magic{'R', 'B', 'H', 'S'};
constexpr std::size_t header_size = magic.size() + 4 * sizeof(std::uint16_t);
constexpr std::size_t record_size = sizeof(std::uint32_t) + sizeof(std::uint16_t) + 1;
constexpr std::size_t max_entries = 4096;
constexpr std::size_t max_name_length = 255;
constexpr auto index_limit = static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max());

template<class T>
T take(std::span<const std::uint8_t>& input) {
    T value;
    std::memcpy(&value, input.data(), sizeof(T));
    input = input.subspan(sizeof(T));
    return value;
}

template<class T>
void put(std::span<std::uint8_t>& output, T value) {
    std::memcpy(output.data(), &value, sizeof(T));
    output = output.subspan(sizeof(T));
}

bool valid_name(std::wstring_view name) {
    if (name.empty() || name.size() > max_name_length || name.find_first_of(L"/\\:") != name.npos)
        return false;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const auto character = name[i];
        if (character < L' ' || character == 127) return false;
        if (character >= 0xd800 && character <= 0xdbff) {
            if (++i == name.size() || name[i] < 0xdc00 || name[i] > 0xdfff) return false;
        } else if (character >= 0xdc00 && character <= 0xdfff) {
            return false;
        }
    }
    return true;
}

bool valid_counts(std::size_t before, std::size_t after, std::size_t owned) noexcept {
    return before <= max_entries && after <= max_entries && owned <= max_entries && before + after <= owned;
}

bool valid_state(const State& state, std::span<const std::uint32_t> owned) {
    if (!std::ranges::is_sorted(owned) || std::ranges::adjacent_find(owned) != owned.end() ||
        (!owned.empty() && owned.back() >= index_limit))
        return false;
    std::set<std::uint32_t> used;
    std::size_t bytes = header_size + owned.size() * sizeof(std::uint32_t);
    for (const auto* half : {&state.before, &state.after}) {
        for (const auto& script : *half) {
            if (!valid_name(script.name) || !std::ranges::binary_search(owned, script.file_index) ||
                !used.insert(script.file_index).second)
                return false;
            bytes += record_size + script.name.size() * sizeof(wchar_t);
            if (bytes > payload_size) return false;
        }
    }
    return true;
}

bool read_scripts(std::span<const std::uint8_t>& input, std::size_t count, std::vector<Script>& scripts) {
    scripts.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        if (input.size() < record_size) return false;
        const auto file_index = take<std::uint32_t>(input);
        const auto length = take<std::uint16_t>(input);
        const auto paused = take<std::uint8_t>(input);
        const auto name_bytes = length * sizeof(wchar_t);
        if (!length || length > max_name_length || paused > 1 || input.size() < name_bytes) return false;
        std::wstring name(length, L'\0');
        std::memcpy(name.data(), input.data(), name_bytes);
        input = input.subspan(name_bytes);
        scripts.push_back({file_index, std::move(name), paused != 0});
    }
    return true;
}

void write_scripts(std::span<std::uint8_t>& output, std::span<const Script> scripts) {
    for (const auto& script : scripts) {
        put(output, script.file_index);
        put(output, static_cast<std::uint16_t>(script.name.size()));
        put(output, static_cast<std::uint8_t>(script.run_while_paused));
        const auto name_bytes = script.name.size() * sizeof(wchar_t);
        std::memcpy(output.data(), script.name.data(), name_bytes);
        output = output.subspan(name_bytes);
    }
}

}

bool encode(const State& state, std::span<std::uint8_t> payload) {
    if (payload.size() != payload_size ||
        !valid_counts(state.before.size(), state.after.size(), state.owned_indices.size()))
        return false;
    auto owned = state.owned_indices;
    std::ranges::sort(owned);
    if (!valid_state(state, owned)) return false;

    std::ranges::fill(payload, std::uint8_t{0});
    std::ranges::copy(magic, payload.begin());
    auto output = payload.subspan(magic.size());
    put(output, static_cast<std::uint16_t>(version));
    put(output, static_cast<std::uint16_t>(state.before.size()));
    put(output, static_cast<std::uint16_t>(state.after.size()));
    put(output, static_cast<std::uint16_t>(owned.size()));
    for (const auto index : owned) put(output, index);
    write_scripts(output, state.before);
    write_scripts(output, state.after);
    return true;
}

std::optional<State> decode(std::span<const std::uint8_t> payload) {
    if (payload.size() != payload_size || !std::ranges::equal(payload.first(magic.size()), magic))
        return std::nullopt;
    auto input = payload.subspan(magic.size());
    if (take<std::uint16_t>(input) != version) return std::nullopt;
    const auto before = take<std::uint16_t>(input);
    const auto after = take<std::uint16_t>(input);
    const auto owned = take<std::uint16_t>(input);
    if (!valid_counts(before, after, owned) || input.size() < owned * sizeof(std::uint32_t))
        return std::nullopt;

    State state;
    state.owned_indices.reserve(owned);
    for (std::size_t i = 0; i < owned; ++i) state.owned_indices.push_back(take<std::uint32_t>(input));
    if (!read_scripts(input, before, state.before) || !read_scripts(input, after, state.after) ||
        !valid_state(state, state.owned_indices) ||
        !std::ranges::all_of(input, [](std::uint8_t byte) { return byte == 0; }))
        return std::nullopt;
    return state;
}

}
