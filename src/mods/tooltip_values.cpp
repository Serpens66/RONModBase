#include "tooltip_values.hpp"

#include <algorithm>
#include <utility>

namespace rf {
namespace {

constexpr std::wstring_view building_prefix = L"BUILDINGS/";
constexpr std::uint32_t first_index = 7;

wchar_t uppercase_ascii(wchar_t character) noexcept {
    return character >= L'a' && character <= L'z' ? static_cast<wchar_t>(character - (L'a' - L'A')) : character;
}

bool valid_key(std::wstring_view key) noexcept {
    return key.size() > building_prefix.size() && key.back() != L'/' &&
        std::equal(building_prefix.begin(), building_prefix.end(), key.begin(),
                   [](wchar_t expected, wchar_t actual) { return expected == uppercase_ascii(actual); }) &&
        std::none_of(key.begin(), key.end(), [](wchar_t character) { return character < L' '; });
}

}

bool TooltipValues::KeyLess::operator()(std::wstring_view first, std::wstring_view second) const noexcept {
    return std::lexicographical_compare(first.begin(), first.end(), second.begin(), second.end(),
        [](wchar_t a, wchar_t b) { return uppercase_ascii(a) < uppercase_ascii(b); });
}

std::uint32_t TooltipValues::register_value(std::string_view owner,
    const RONModBaseTooltipValueRegistrationV1* registration, RONModBaseTooltipValueResultV1* result) {
    if (result) *result = {};
    if (owner.empty() || owner.size() >= sizeof(RONModBaseTooltipValueResultV1::owner) || !registration ||
        registration->size != sizeof(*registration) || !registration->help_key ||
        registration->help_key_length > UINT16_MAX ||
        registration->kind > RONMODBASE_TOOLTIP_VALUE_STRING ||
        registration->index < first_index || registration->index > 9 ||
        registration->force > 1 || !registration->callback)
        return RONMODBASE_TOOLTIP_VALUE_INVALID_ARGUMENT;

    const std::wstring_view key(registration->help_key, registration->help_key_length);
    if (!valid_key(key)) return RONMODBASE_TOOLTIP_VALUE_INVALID_ARGUMENT;

    auto key_entry = providers_.find(key);
    if (key_entry == providers_.end()) {
        Provider incoming{std::string(owner), registration->callback, registration->context};
        key_entry = providers_.try_emplace(std::wstring(key)).first;
        auto& slots = registration->kind == RONMODBASE_TOOLTIP_VALUE_NUMBER ? key_entry->second.numbers
                                                                            : key_entry->second.strings;
        slots[registration->index - first_index] = std::move(incoming);
        return RONMODBASE_TOOLTIP_VALUE_REGISTERED;
    }
    auto& providers = key_entry->second;
    auto& current = (registration->kind == RONMODBASE_TOOLTIP_VALUE_NUMBER ? providers.numbers : providers.strings)
        [registration->index - first_index];

    if (!current.callback) {
        current = Provider{std::string(owner), registration->callback, registration->context};
        return RONMODBASE_TOOLTIP_VALUE_REGISTERED;
    }

    if (current.owner == owner) {
        if (current.callback == registration->callback && current.context == registration->context)
            return RONMODBASE_TOOLTIP_VALUE_UNCHANGED;
        current.callback = registration->callback;
        current.context = registration->context;
        return RONMODBASE_TOOLTIP_VALUE_UPDATED;
    }

    if (result) std::copy(current.owner.begin(), current.owner.end(), result->owner);
    if (!registration->force) return RONMODBASE_TOOLTIP_VALUE_CONFLICT;
    current = Provider{std::string(owner), registration->callback, registration->context};
    return RONMODBASE_TOOLTIP_VALUE_REPLACED;
}

std::optional<TooltipValues::Values> TooltipValues::resolve(std::wstring_view key, const char* language) const noexcept {
    const auto entry = providers_.find(key);
    if (entry == providers_.end()) return std::nullopt;

    Values values;
    const auto resolve_slot = [&](const Provider& provider, std::uint32_t kind, std::uint32_t index) {
        RONModBaseTooltipValueOutputV1 output{};
        const RONModBaseTooltipValueEventV1 event{sizeof(RONModBaseTooltipValueEventV1), key.data(),
            static_cast<std::uint32_t>(key.size()), language ? language : "en", kind, first_index + index};
        try {
            if (provider.callback(provider.context, &event, &output)) return output;
        } catch (...) {
            // An optional display callback must not interrupt native parsing.
        }
        return RONModBaseTooltipValueOutputV1{};
    };
    for (std::uint32_t index = 0; index < values.numbers.size(); ++index) {
        const auto& number = entry->second.numbers[index];
        if (number.callback) {
            values.number_present[index] = true;
            values.numbers[index] = resolve_slot(number, RONMODBASE_TOOLTIP_VALUE_NUMBER, index).number;
        }

        const auto& string = entry->second.strings[index];
        if (string.callback) {
            values.string_present[index] = true;
            const auto output = resolve_slot(string, RONMODBASE_TOOLTIP_VALUE_STRING, index);
            const auto end = std::find(std::begin(output.text), std::end(output.text), L'\0');
            if (end != std::end(output.text))
                std::copy(std::begin(output.text), end, values.strings[index].begin());
        }
    }
    return values;
}

}
