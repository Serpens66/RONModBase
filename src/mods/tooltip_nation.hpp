#pragma once

#include "hooks/manager.hpp"

#include <array>
#include <optional>
#include <string_view>

namespace rf::tooltip_game {
struct NationSlots {
    std::uint16_t numbers;
    std::uint16_t strings;
};

namespace nation_detail {
constexpr bool equal(std::wstring_view first, std::wstring_view second) noexcept {
    if (first.size() != second.size()) return false;
    for (std::size_t n = 0; n < first.size(); ++n) {
        const wchar_t c = first[n];
        const wchar_t up = L'a' <= c && c <= L'z' ? c - (L'a' - L'A') : c;
        if (up != second[n]) return false;
    }
    return true;
}
}

constexpr std::optional<NationSlots> nation_slots(std::wstring_view key) noexcept {
    constexpr std::wstring_view prefix = L"TRIBES/TRIBE";
    if (key.size() <= prefix.size() || !nation_detail::equal(key.substr(0, prefix.size()), prefix)) {
        return std::nullopt;
    }
    key.remove_prefix(prefix.size());
    if (key.size() > 3 && nation_detail::equal(key.substr(key.size() - 3), L"CTW")) {
        key.remove_suffix(3);
    }
    if (key.size() > 2 || (key.size() == 2 && key.front() == L'0')) return std::nullopt;
    std::size_t tribe = 0;
    for (const wchar_t c : key) {
        if (c < L'0' || c > L'9') return std::nullopt;
        tribe = tribe * 10 + static_cast<std::size_t>(c - L'0');
    }

    // Tribe::parse writes the same slots for the standard and CTW forms.
    constexpr std::array<std::uint16_t, 24> number_slots{
        0x00f, 0x00f, 0x003, 0x03e, 0x01f, 0x03f, 0x1ff, 0x01e,
        0x03f, 0x00f, 0x0ff, 0x1ff, 0x1fe, 0x00f, 0x012, 0x07f,
        0x03e, 0x0bf, 0x003, 0x001, 0x1ff, 0x007, 0x0ff, 0x003,
    };
    if (tribe >= number_slots.size()) return std::nullopt;
    return NationSlots{number_slots[tribe], static_cast<std::uint16_t>(tribe == 13 ? 1 : 0)};
}

std::vector<HookRequest> nation_hooks(std::uintptr_t image);
}
