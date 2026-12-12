#pragma once
#include "core/platform.hpp"
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <stdexcept>

namespace rf {
// The production bootstrap has already checked the complete PE identity.
// Undo the audited HIGHLOW relocations in a copy so the independently
// checked region has the same digest at every load address.
inline void verify_native_region(std::uintptr_t base, std::uintptr_t preferred_base,
                                 std::uint32_t rva, std::size_t length, std::string_view expected,
                                 std::initializer_list<std::size_t> relocations = {}) {
    const auto* start = reinterpret_cast<const std::uint8_t*>(base + rva);
    std::vector<std::uint8_t> bytes(start, start + length);
    const auto delta = static_cast<std::uint32_t>(base - preferred_base);
    for (const auto offset : relocations) {
        if (offset > bytes.size() || sizeof(std::uint32_t) > bytes.size() - offset) {
            throw std::logic_error("Invalid relocation in native guard");
        }
        std::uint32_t address;
        std::memcpy(&address, bytes.data() + offset, sizeof address);
        address -= delta;
        std::memcpy(bytes.data() + offset, &address, sizeof address);
    }
    if (sha256(bytes) != expected) {
        throw std::runtime_error("Native function contract differs at RVA " + std::to_string(rva));
    }
}
}
