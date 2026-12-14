#pragma once

#include <RoNFixes/tooltip_values.h>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace rf {

inline constexpr std::size_t tooltip_slot_count = 10;

class TooltipValues {
    struct Provider {
        std::string owner;
        RONModBaseProvideTooltipValueV1Fn callback{};
        void* context{};
    };

    struct Providers {
        std::array<Provider, tooltip_slot_count> numbers;
        std::array<Provider, tooltip_slot_count> strings;
    };

    struct KeyLess {
        using is_transparent = void;
        bool operator()(std::wstring_view first, std::wstring_view second) const noexcept;
    };

    std::map<std::wstring, Providers, KeyLess> providers_;

public:
    struct Values {
        std::array<bool, tooltip_slot_count> number_present{};
        std::array<bool, tooltip_slot_count> string_present{};
        std::array<std::int32_t, tooltip_slot_count> numbers{};
        std::array<std::array<wchar_t, RONMODBASE_TOOLTIP_VALUE_MAX_TEXT + 1>, tooltip_slot_count> strings{};
    };

    // The host serializes registration before making the table available to the game.
    std::uint32_t register_value(std::string_view owner, const RONModBaseTooltipValueRegistrationV1* registration,
                                 RONModBaseTooltipValueResultV1* result);
    bool empty() const noexcept { return providers_.empty(); }
    bool contains(std::wstring_view key) const noexcept { return providers_.contains(key); }
    std::optional<Values> resolve(std::wstring_view key, const char* language) const noexcept;
};

}
