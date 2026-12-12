#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <string>

namespace rf::ee2024 {
// EE 2024 x86 uses a 16-byte inline buffer followed by length and capacity.
// Read snapshots only: never construct, destroy or call methods on a game's STL object.
// Reader must return false for inaccessible memory; allocation exceptions are left
// to the native adapter's health boundary. Limit is a read budget, not an engine limit.
template<class Char, class Reader>
std::optional<std::basic_string<Char>> read_native_string(
    std::uint32_t address, Reader&& read, std::size_t limit) {
    static_assert(sizeof(Char) == 1 || sizeof(Char) == 2);
    constexpr std::uint32_t inline_count = 16 / sizeof(Char);
    constexpr auto maximum = std::numeric_limits<std::uint32_t>::max();
    if (!address || address > maximum - 23) return std::nullopt;
    std::array<std::uint32_t, 6> header{};
    if (!read(address, header.data(), sizeof(header))) return std::nullopt;
    const auto length = header[4], capacity = header[5];
    if (length > capacity || length > limit) return std::nullopt;
    std::basic_string<Char> result;
    if (capacity < inline_count) {
        result.resize(length);
        if (length) std::memcpy(result.data(), header.data(), length * sizeof(Char));
        return result;
    }
    if (!length) return result;
    const std::uint64_t bytes = static_cast<std::uint64_t>(length) * sizeof(Char);
    if (!header[0] || bytes > maximum || header[0] > maximum - (bytes - 1))
        return std::nullopt;
    result.resize(length);
    if (!read(header[0], result.data(), static_cast<std::size_t>(bytes))) return std::nullopt;
    return result;
}
}
