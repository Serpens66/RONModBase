#include "mods/tooltip_rule_values.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace rf::tooltip_game {
namespace {

constexpr std::uintptr_t constants_reference_rva = 0x8061e4;
constexpr std::uintptr_t constants_object_rva = 0xa38b88;
constexpr std::size_t constants_size = 3432;

struct RuleField {
    std::wstring_view id;
    std::size_t offset;
    std::size_t array_size{};
};

// Constants::init has already interpreted the XML units and merged the game
// data. Read only the audited signed integer fields used by these tooltips.
constexpr std::array fields{
    RuleField{L"CITY_BUILDINGS", 0x14c},
    RuleField{L"METRO_BUILDINGS", 0x150},
    RuleField{L"CITY_GATHER", 0x264, 6},
    RuleField{L"INCA_WEALTH_PER_MINER", 0x59c},
    RuleField{L"AMERICANS_BARRACKS_GATHER", 0x888},
    RuleField{L"THESENATOR_BUILD_ARMOR", 0xc78},
    RuleField{L"THEMONARCH_CAV_ARMOR", 0xc7c},
    RuleField{L"THECEO_UNIT_RANGE", 0xca4},
    RuleField{L"THECEO_UNIT_LOS", 0xca8},
};

static_assert(sizeof(std::int32_t) == 4 && sizeof(std::uintptr_t) == 4);
static_assert(std::ranges::all_of(fields, [](const auto& field) {
    return field.offset % alignof(std::int32_t) == 0 &&
           field.offset + std::max(field.array_size, std::size_t{1}) * sizeof(std::int32_t) <= constants_size;
}));

std::optional<std::size_t> rule_offset(std::wstring_view id, std::optional<std::size_t> entry) noexcept {
    const auto equal = [](wchar_t first, wchar_t second) {
        if (first >= L'a' && first <= L'z') first -= L'a' - L'A';
        return first == second;
    };
    const auto field = std::ranges::find_if(fields, [&](const auto& candidate) {
        return std::ranges::equal(id, candidate.id, equal);
    });
    if (field == fields.end()) return {};
    if (entry) {
        if (*entry >= field->array_size) return {};
        return field->offset + *entry * sizeof(std::int32_t);
    }
    if (field->array_size) return {};
    return field->offset;
}

} // namespace

bool supports_tooltip_rule(std::wstring_view id, std::optional<std::size_t> entry) noexcept {
    return rule_offset(id, entry).has_value();
}

std::optional<std::int32_t> read_tooltip_rule(std::uintptr_t image, std::wstring_view id,
                                              std::optional<std::size_t> entry) noexcept {
    const auto offset = rule_offset(id, entry);
    if (!image || !offset) return {};

    const std::byte* constants{};
    std::memcpy(&constants, reinterpret_cast<const void*>(image + constants_reference_rva), sizeof(constants));
    if (reinterpret_cast<std::uintptr_t>(constants) != image + constants_object_rva) return {};
    std::int32_t value{};
    std::memcpy(&value, constants + *offset, sizeof(value));
    return value;
}

} // namespace rf::tooltip_game
