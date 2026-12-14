#include "tooltip_bindings.hpp"
#include "tooltip_nation.hpp"
#include "tooltip_rule_values.hpp"

#include "fixes/additive_mods/xml_nodes.hpp"
#include <RoNFixes/tooltip_values.h>

#include <algorithm>
#include <limits>
#include <utility>

namespace rf::tooltip_bindings {
namespace {

using additive_mods::xml_nodes::attributes;
using additive_mods::xml_nodes::children;
using additive_mods::xml_nodes::elements;
using additive_mods::xml_nodes::has_text;
using additive_mods::xml_nodes::node_name;
using additive_mods::xml_nodes::node_text;
using additive_mods::xml_nodes::require;

constexpr wchar_t uppercase_ascii(wchar_t character) noexcept {
    return character >= L'a' && character <= L'z' ? wchar_t(character - (L'a' - L'A')) : character;
}

bool equal_key(std::wstring_view left, std::wstring_view right) noexcept {
    return std::ranges::equal(left, right, [](wchar_t a, wchar_t b) {
        return uppercase_ascii(a) == uppercase_ascii(b);
    });
}

bool key_under(std::wstring_view key, std::wstring_view category) noexcept {
    return key.size() > category.size() && equal_key(key.substr(0, category.size()), category) &&
        key.back() != L'/' && key.find(L"//") == key.npos;
}

std::int32_t parse_integer(std::wstring_view value) {
    const bool negative = value.starts_with(L'-');
    if (negative || value.starts_with(L'+')) value.remove_prefix(1);

    constexpr auto maximum = std::uint32_t((std::numeric_limits<std::int32_t>::max)());
    const auto limit = maximum + negative;
    std::uint32_t magnitude = 0;
    require(!value.empty(), "Tooltip NUMBER requires a signed 32-bit decimal value");
    for (const auto digit : value) {
        require(digit >= L'0' && digit <= L'9', "Tooltip NUMBER requires a signed 32-bit decimal value");
        const auto next = std::uint32_t(digit - L'0');
        require(magnitude <= (limit - next) / 10, "Tooltip NUMBER is outside the signed 32-bit range");
        magnitude = magnitude * 10 + next;
    }
    return negative ? static_cast<std::int32_t>(-std::int64_t(magnitude)) : static_cast<std::int32_t>(magnitude);
}

std::wstring read_text(IXMLDOMElement& element) {
    std::wstring result;
    for (auto& child : children(element)) {
        DOMNodeType type{};
        require(SUCCEEDED(child->get_nodeType(&type)), "Could not read tooltip value XML node");
        if (type == NODE_COMMENT) continue;
        require(type == NODE_TEXT || type == NODE_CDATA_SECTION, "Tooltip values must contain plain text, not markup");
        result += node_text(*child);
    }
    return result;
}

Text read_string(IXMLDOMElement& element, std::wstring condition) {
    Text result;
    if (condition.empty()) {
        result.plain = read_text(element);
        require(result.plain.size() <= RONMODBASE_TOOLTIP_VALUE_MAX_TEXT, "Tooltip STRING exceeds 128 UTF-16 code units");
        return result;
    }

    std::ranges::transform(condition, condition.begin(), uppercase_ascii);
    require(tooltip_game::supports_tooltip_rule(condition, std::nullopt),
            "Unknown scalar rule in tooltip STRING condition: " + rf::utf8(condition));
    result.if_rule = std::move(condition);
    for (auto& variant : elements(element, true)) {
        const auto props = attributes(*variant);
        require(node_name(*variant) == L"TEXT" && props.size() == 1 && props.front().first == L"lang",
                "Conditional tooltip STRING requires TEXT entries with a lang attribute");
        const auto language = rf::utf8(props.front().second);
        require(language == "en" || language == "de" || language == "es" || language == "fr" || language == "it",
                "Unsupported language in tooltip STRING");
        auto text = read_text(*variant);
        require(text.size() <= RONMODBASE_TOOLTIP_VALUE_MAX_TEXT, "Tooltip STRING exceeds 128 UTF-16 code units");
        require(result.translations.try_emplace(language, std::move(text)).second, "Duplicate tooltip STRING language");
    }
    require(result.translations.contains("en"), "Conditional tooltip STRING requires an English fallback");
    return result;
}

void read_slot(IXMLDOMElement& element, std::wstring_view help_key, Slots& slots) {
    const auto name = node_name(element);
    const bool number = name == L"NUMBER";
    require(number || name == L"STRING", "Expected NUMBER or STRING in tooltip values");
    std::wstring index_text;
    std::optional<std::wstring> literal;
    std::optional<std::wstring> rule;
    std::optional<std::wstring> array_entry;
    std::wstring condition;
    for (auto& [key, value] : attributes(element)) {
        if (key == L"index") index_text = std::move(value);
        else if (number && key == L"value") literal = std::move(value);
        else if (number && key == L"rule") rule = std::move(value);
        else if (number && key == L"entry") array_entry = std::move(value);
        else if (!number && key == L"if-rule") {
            require(!value.empty(), "Tooltip STRING if-rule requires a scalar rule");
            condition = std::move(value);
        }
        else require(false, "Unexpected attribute in tooltip values");
    }
    require(index_text.size() == 1 && index_text.front() >= L'0' && index_text.front() <= L'9',
            "Tooltip values require an index from 0 to 9");
    const auto index = static_cast<std::size_t>(index_text.front() - L'0');
    require(accepts_slot(help_key, number, index), "Tooltip value slot is reserved: " + rf::utf8(help_key));
    if (!number) {
        require(!slots.strings[index], "Duplicate tooltip STRING index");
        slots.strings[index] = read_string(element, std::move(condition));
        return;
    }

    const auto text = read_text(element);
    require(!slots.numbers[index], "Duplicate tooltip NUMBER index");
    require(!has_text(text) && literal.has_value() != rule.has_value(), "Tooltip NUMBER requires exactly one of value or rule");
    require(!array_entry || rule, "Tooltip NUMBER entry requires a rule");
    if (literal) {
        slots.numbers[index] = Number{parse_integer(*literal), {}, std::nullopt};
        return;
    }
    std::optional<std::size_t> entry;
    if (array_entry) {
        require(!array_entry->empty() && std::ranges::all_of(*array_entry, [](wchar_t character) {
            return character >= L'0' && character <= L'9';
        }), "Tooltip NUMBER entry requires a zero-based array index");
        entry = static_cast<std::size_t>(parse_integer(*array_entry));
    }
    std::ranges::transform(*rule, rule->begin(), uppercase_ascii);
    require(tooltip_game::supports_tooltip_rule(*rule, entry), "Unknown tooltip rule or invalid entry: " + rf::utf8(*rule));
    slots.numbers[index] = Number{std::nullopt, std::move(*rule), entry};
}

}

bool accepts_key(std::wstring_view key) noexcept {
    if (key.size() > UINT16_MAX || std::ranges::any_of(key, [](wchar_t character) { return character < L' '; }))
        return false;
    return key_under(key, L"BUILDINGS/") || key_under(key, L"UNITS/") || standalone_key(key) ||
        tooltip_game::nation_slots(key).has_value();
}

bool standalone_key(std::wstring_view key) noexcept {
    return key_under(key, L"MODS/");
}

bool accepts_secondary_scene_key(std::wstring_view key) noexcept {
    return key_under(key, L"BUILDINGS/") ||
        equal_key(key, L"UNITS/THECEO") || equal_key(key, L"UNITS/THESENATOR") ||
        equal_key(key, L"UNITS/THEMONARCH");
}

bool accepts_slot(std::wstring_view key, bool number, std::size_t index) noexcept {
    if (index >= tooltip_slot_count || !accepts_key(key)) return false;
    if (standalone_key(key)) return true;
    if (const auto native = tooltip_game::nation_slots(key)) {
        return ((number ? native->numbers : native->strings) & (1u << index)) == 0;
    }
    if (key_under(key, L"UNITS/")) {
        // The primary unit branch writes the two common general values.
        return !number || index >= 2;
    }
    if (equal_key(key, L"BUILDINGS/VILLAGE") || equal_key(key, L"BUILDINGS/CITY") ||
        equal_key(key, L"BUILDINGS/METROPOLIS")) {
        // The city's native writer owns food, timber and the German city bonus.
        return !number || index >= 3;
    }
    if (equal_key(key, L"BUILDINGS/CITYBUILD") || equal_key(key, L"BUILDINGS/METROPOLISBUILD")) {
        return true;
    }
    return index >= 7;
}

bool File::KeyLess::operator()(std::wstring_view left, std::wstring_view right) const noexcept {
    return std::ranges::lexicographical_compare(left, right, [](wchar_t a, wchar_t b) {
        return uppercase_ascii(a) < uppercase_ascii(b);
    });
}

const Slots* File::find(std::wstring_view key) const noexcept {
    const auto row = slots_.find(key);
    return row == slots_.end() ? nullptr : &row->second;
}

File read(const std::filesystem::path& path) {
    using namespace additive_mods::xml_nodes;
    const Apartment apartment;
    const auto document = read_xml(path);
    const auto root = root_of(*document);
    require(node_name(*root) == L"TOOLTIP_VALUES" && attributes(*root).empty(), "Expected an unqualified TOOLTIP_VALUES root");
    File result;
    for (auto& tooltip : elements(*root, true)) {
        auto props = attributes(*tooltip);
        require(node_name(*tooltip) == L"TOOLTIP" && props.size() == 1 && props.front().first == L"key",
                "Expected TOOLTIP with a key");
        auto key = std::move(props.front().second);
        require(accepts_key(key), "Unsupported tooltip binding key: " + rf::utf8(key));
        const auto entries = elements(*tooltip, true);
        require(!entries.empty(), "Tooltip binding has no values");
        auto [row, added] = result.slots_.try_emplace(std::move(key));
        require(added, "Duplicate tooltip binding key: " + rf::utf8(row->first));
        for (auto& element : entries) read_slot(*element, row->first, row->second);
    }
    return result;
}

void fill_unclaimed(TooltipValues::Values& values, const Slots& slots, std::uintptr_t image,
                    std::string_view language) noexcept {
    for (std::size_t i = 0; i < values.numbers.size(); ++i) {
        if (!values.number_present[i] && slots.numbers[i]) {
            const auto& binding = *slots.numbers[i];
            values.number_present[i] = true;
            values.numbers[i] = binding.literal ? *binding.literal :
                tooltip_game::read_tooltip_rule(image, binding.rule, binding.entry).value_or(0);
        }
        if (!values.string_present[i] && slots.strings[i]) {
            values.string_present[i] = true;
            const auto& binding = *slots.strings[i];
            if (binding.if_rule.empty()) {
                std::ranges::copy(binding.plain, values.strings[i].begin());
            } else if (tooltip_game::read_tooltip_rule(image, binding.if_rule, std::nullopt).value_or(0) != 0) {
                auto translation = binding.translations.find(language);
                if (translation == binding.translations.end()) translation = binding.translations.find("en");
                if (translation != binding.translations.end()) {
                    std::ranges::copy(translation->second, values.strings[i].begin());
                }
            }
        }
    }
}

}
