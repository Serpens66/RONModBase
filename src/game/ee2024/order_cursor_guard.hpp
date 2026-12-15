#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

namespace rf::ee2024 {
// UnitData::get_action writes the current value, metric and cursor at +0xcc..+0xd7.
// The caller supplies verified live UnitData records, with stable ownership for this query.
// The lookup must verify object/unit UID agreement and return the live UnitData record.
// Gathering links are signed per-owner slot indices, ending at any negative value.
template<class Lookup>
std::optional<std::vector<const void*>> collect_gather_workers(
    int owner, int first_slot, std::size_t unit_capacity, Lookup&& lookup) noexcept {
    if (owner < 0 || owner >= 8 || unit_capacity > 32768) return {};
    try {
        std::vector<std::uint8_t> seen(unit_capacity);
        std::vector<const void*> units;
        auto slot = first_slot;
        while (slot >= 0) {
            if (static_cast<std::size_t>(slot) >= unit_capacity || seen[slot]) return {};
            seen[slot] = 1;
            const auto* unit = static_cast<const std::byte*>(lookup(slot));
            if (!unit) return {};
            std::uint8_t actual_owner{};
            std::int16_t actual_slot{}, next{};
            std::memcpy(&actual_owner, unit + 9, sizeof actual_owner);
            std::memcpy(&actual_slot, unit + 0xa, sizeof actual_slot);
            std::memcpy(&next, unit + 0x92, sizeof next);
            if (actual_owner != owner || actual_slot != slot) return {};
            units.push_back(unit);
            slot = next;
        }
        return units;
    } catch (...) { return {}; }
}

class PreservedOrderCursors {
public:
    explicit PreservedOrderCursors(std::span<const void* const> units) {
        saved_.reserve(units.size());
        for (const auto* unit : units) {
            Saved item{unit, {}};
            std::memcpy(item.bytes.data(), static_cast<const std::byte*>(unit) + 0xcc, item.bytes.size());
            saved_.push_back(item);
        }
    }
    PreservedOrderCursors(const PreservedOrderCursors&) = delete;
    PreservedOrderCursors& operator=(const PreservedOrderCursors&) = delete;
    ~PreservedOrderCursors() {
        for (const auto& item : saved_)
            std::memcpy(static_cast<std::byte*>(const_cast<void*>(item.unit)) + 0xcc,
                        item.bytes.data(), item.bytes.size());
    }
private:
    struct Saved { const void* unit; std::array<std::byte, 12> bytes; };
    std::vector<Saved> saved_;
};

template<class Query>
std::optional<int> query_preserving_order_cursors(std::span<const void* const> units, Query&& query) noexcept {
    for (const auto* unit : units) if (!unit) return {};
    try {
        const PreservedOrderCursors guard{units};
        const int result = query();
        return result >= 0 ? std::optional<int>{result} : std::nullopt;
    } catch (...) { return {}; }
}
}
