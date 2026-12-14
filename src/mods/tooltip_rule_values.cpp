#include "mods/tooltip_rule_values.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace rf::tooltip_game {
namespace {

constexpr std::uintptr_t constants_reference_rva = 0x8061e4;
constexpr std::uintptr_t constants_object_rva = 0xa38b88;
constexpr std::size_t constants_size = 3432;
constexpr std::uintptr_t unit_types_reference_rva = 0x8061fc;
constexpr std::uintptr_t unit_types_object_rva = 0x80a264;
constexpr std::uintptr_t unit_type_vtable_rva = 0x741fd4;
constexpr std::size_t general_type_index = 54;

enum class DisplayValue {
    native_integer,
    bonus_from_fixed_256,
    marine_entrench_seconds,
};

struct RuleField {
    std::wstring_view id;
    std::size_t offset;
    std::size_t array_size{};
    DisplayValue display{DisplayValue::native_integer};
};

// Constants::init has already interpreted the XML units and merged the game
// data. Read only the audited signed integer fields used by these tooltips.
constexpr std::array fields{
    RuleField{L"CITY_BUILDINGS", 0x14c},
    RuleField{L"METRO_BUILDINGS", 0x150},
    RuleField{L"CITY_GATHER", 0x264, 6},
    RuleField{L"INCA_WEALTH_PER_MINER", 0x59c},
    RuleField{L"FRENCH_SIEGE_MOVE", 0x6bc},
    RuleField{L"IROQUOIS_FOOD", 0x80c},
    RuleField{L"AMERICANS_MARINE_ENTRENCH_SECONDS", 0x874, 0, DisplayValue::marine_entrench_seconds},
    RuleField{L"AMERICANS_FREE_SCIENCE", 0x87c},
    RuleField{L"AMERICANS_BARRACKS_GATHER", 0x888},
    RuleField{L"ALEXANDER_ATTACK", 0xb44},
    RuleField{L"ALEXANDER_HEAVY_INF_ATTACK", 0xb48},
    RuleField{L"HERO_FORCED_MARCH_SPEED_BONUS_PERCENT", 0xb4c, 0, DisplayValue::bonus_from_fixed_256},
    RuleField{L"NAPOLEON_SIEGE_ATTACK", 0xba4},
    RuleField{L"NAPOLEON_SIEGE_RANGE", 0xba8},
    RuleField{L"NAPOLEON_PACK", 0xbac},
    RuleField{L"NAPOLEON_SIEGE_SPEED", 0xbb0},
    RuleField{L"THESENATOR_BUILD_ARMOR", 0xc78},
    RuleField{L"THEMONARCH_CAV_ARMOR", 0xc7c},
    RuleField{L"THEMONARCH_CAV_ATTACK", 0xc80},
    RuleField{L"THECEO_UNIT_RANGE", 0xca4},
    RuleField{L"THECEO_UNIT_LOS", 0xca8},
};

struct UnitCraftRule {
    std::wstring_view id;
    std::size_t type_index;
};

constexpr std::array unit_craft_rules{
    UnitCraftRule{L"ALEXANDER_MAX_CRAFT_PERCENT", 358},
    UnitCraftRule{L"NAPOLEON_MAX_CRAFT_PERCENT", 359},
};

static_assert(sizeof(std::int32_t) == 4 && sizeof(std::uintptr_t) == 4);
static_assert(std::ranges::all_of(fields, [](const auto& field) {
    return field.offset % alignof(std::int32_t) == 0 &&
           field.offset + std::max(field.array_size, std::size_t{1}) * sizeof(std::int32_t) <= constants_size;
}));

bool equal_id(std::wstring_view id, std::wstring_view expected) noexcept {
    return std::ranges::equal(id, expected, [](wchar_t first, wchar_t second) {
        if (first >= L'a' && first <= L'z') first -= L'a' - L'A';
        return first == second;
    });
}

const RuleField* find_rule(std::wstring_view id, std::optional<std::size_t> entry) noexcept {
    const auto field = std::ranges::find_if(fields, [&](const auto& candidate) {
        return equal_id(id, candidate.id);
    });
    if (field == fields.end()) return nullptr;
    if (entry ? *entry >= field->array_size : field->array_size != 0) return nullptr;
    return &*field;
}

const UnitCraftRule* find_unit_craft_rule(std::wstring_view id, std::optional<std::size_t> entry) noexcept {
    if (entry) return nullptr;
    const auto rule = std::ranges::find_if(unit_craft_rules, [&](const auto& candidate) {
        return equal_id(id, candidate.id);
    });
    return rule == unit_craft_rules.end() ? nullptr : &*rule;
}

template<typename Value>
Value read_field(const std::byte* object, std::size_t offset) noexcept {
    Value value{};
    std::memcpy(&value, object + offset, sizeof(value));
    return value;
}

std::optional<std::int32_t> read_unit_craft_percent(std::uintptr_t image, std::size_t type_index) noexcept {
    const auto* base = reinterpret_cast<const std::byte*>(image);
    const auto* types = read_field<const std::byte*>(base, unit_types_reference_rva);
    if (types != base + unit_types_object_rva) return {};
    const auto count = read_field<std::int32_t>(types, 4);
    if (count <= static_cast<std::int32_t>(type_index)) return {};
    const auto* entries = read_field<const std::byte*>(types, 0x10);
    if (!entries) return {};

    // The scenario craft API uses the same UnitTypeData::mana field.
    const auto mana = [&](std::size_t index) -> std::optional<std::int32_t> {
        const auto* unit = read_field<const std::byte*>(entries, index * sizeof(std::uintptr_t));
        if (!unit || read_field<std::uintptr_t>(unit, 0) != image + unit_type_vtable_rva ||
            read_field<std::size_t>(unit, 4) != index) return {};
        const auto value = read_field<std::int32_t>(unit, 0x2ec);
        return value >= 0 ? std::optional{value} : std::nullopt;
    };
    const auto general = mana(general_type_index);
    const auto hero = mana(type_index);
    if (!general || *general == 0 || !hero) return {};
    return static_cast<std::int32_t>(std::min(std::int64_t{*hero} * 100 / *general, std::int64_t{INT32_MAX}));
}

std::int32_t display_value(std::int32_t value, DisplayValue format) noexcept {
    switch (format) {
    case DisplayValue::bonus_from_fixed_256:
        // Alexander and Napoleon share a 256-based multiplier relative to ordinary Forced March.
        return static_cast<std::int32_t>((std::int64_t{value} - 256) * 100 / 256);
    case DisplayValue::marine_entrench_seconds: {
        // The idle counter starts with two quick counts, then increments every 16 frames.
        // Present whole game seconds (15 frames), rounded to the nearest second.
        const auto idle_frames = std::max(std::int64_t{value} - 2, std::int64_t{0}) * 16;
        return static_cast<std::int32_t>(std::min((idle_frames + 7) / 15, std::int64_t{INT32_MAX}));
    }
    case DisplayValue::native_integer:
        return value;
    }
    return value;
}

} // namespace

bool supports_tooltip_rule(std::wstring_view id, std::optional<std::size_t> entry) noexcept {
    return find_rule(id, entry) || find_unit_craft_rule(id, entry);
}

std::optional<std::int32_t> read_tooltip_rule(std::uintptr_t image, std::wstring_view id,
                                              std::optional<std::size_t> entry) noexcept {
    if (!image) return {};
    const auto* field = find_rule(id, entry);
    if (!field) {
        const auto* rule = find_unit_craft_rule(id, entry);
        return rule ? read_unit_craft_percent(image, rule->type_index) : std::nullopt;
    }

    const std::byte* constants{};
    std::memcpy(&constants, reinterpret_cast<const void*>(image + constants_reference_rva), sizeof(constants));
    if (reinterpret_cast<std::uintptr_t>(constants) != image + constants_object_rva) return {};
    std::int32_t value{};
    const auto offset = field->offset + entry.value_or(0) * sizeof(value);
    std::memcpy(&value, constants + offset, sizeof(value));
    return display_value(value, field->display);
}

} // namespace rf::tooltip_game
