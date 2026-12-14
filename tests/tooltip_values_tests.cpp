#include "mods/tooltip_bindings.hpp"
#include "mods/tooltip_rule_values.hpp"
#include "mods/tooltip_values.hpp"
#include "mods/tooltip_xml.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iterator>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {

constexpr std::wstring_view key = L"BUILDINGS/PYRAMIDS";

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct TestProvider {
    std::int32_t number{};
    std::wstring_view text;
    std::uint32_t calls{};
    std::wstring last_key;
    std::string last_language;
    bool available = true;
};

std::uint32_t __stdcall provide(void* context, const RONModBaseTooltipValueEventV1* event,
                                 RONModBaseTooltipValueOutputV1* result) {
    auto& test = *static_cast<TestProvider*>(context);
    check(event->size == sizeof(*event) && event->index >= 7 && event->index <= 9,
          "Callback event contract mismatch");
    test.last_key.assign(event->help_key, event->help_key_length);
    test.last_language = event->language;
    ++test.calls;
    if (event->kind == RONMODBASE_TOOLTIP_VALUE_NUMBER) {
        result->number = test.number;
    } else {
        const auto count = std::min(test.text.size(), std::size(result->text));
        std::copy_n(test.text.begin(), count, result->text);
    }
    return test.available;
}

RONModBaseTooltipValueRegistrationV1 registration(std::wstring_view help_key, std::uint32_t kind,
    std::uint32_t index, TestProvider& provider, std::uint32_t force = 0) {
    return {sizeof(RONModBaseTooltipValueRegistrationV1), help_key.data(),
            static_cast<std::uint32_t>(help_key.size()), kind, index, force, provide, &provider};
}

void conflict_contract() {
    rf::TooltipValues values;
    RONModBaseTooltipValueResultV1 result{};
    TestProvider first{.number = 33};
    TestProvider first_updated{.number = 34};
    TestProvider second{.number = 40};
    TestProvider third{.number = -5};
    TestProvider other_number{.number = 18};
    TestProvider text{.text = L"Städte"};

    check(!values.resolve(key, "de"), "Empty registry unexpectedly resolved a key");
    auto request = registration(key, RONMODBASE_TOOLTIP_VALUE_NUMBER, 7, first);
    check(values.register_value("mod-a", &request, &result) == RONMODBASE_TOOLTIP_VALUE_REGISTERED &&
          result.owner[0] == '\0', "First provider was not registered");
    check(values.register_value("mod-a", &request, &result) == RONMODBASE_TOOLTIP_VALUE_UNCHANGED,
          "Identical registration was changed");
    request.context = &first_updated;
    check(values.register_value("mod-a", &request, &result) == RONMODBASE_TOOLTIP_VALUE_UPDATED &&
          values.resolve(key, "de")->numbers[7] == 34, "Owner update did not take effect");

    request = registration(key, RONMODBASE_TOOLTIP_VALUE_NUMBER, 8, other_number);
    check(values.register_value("mod-a", &request, nullptr) == RONMODBASE_TOOLTIP_VALUE_REGISTERED,
          "Second number slot was not independent");
    request = registration(key, RONMODBASE_TOOLTIP_VALUE_STRING, 7, text);
    check(values.register_value("mod-b", &request, nullptr) == RONMODBASE_TOOLTIP_VALUE_REGISTERED,
          "String and number at the same index collided");

    request = registration(L"buildings/pyramids", RONMODBASE_TOOLTIP_VALUE_NUMBER, 7, second);
    check(values.register_value("mod-b", &request, &result) == RONMODBASE_TOOLTIP_VALUE_CONFLICT &&
          std::string_view(result.owner) == "mod-a" && values.resolve(key, "de")->numbers[7] == 34,
          "Unforced conflict did not preserve the provider and report its owner");
    request.force = 1;
    check(values.register_value("mod-b", &request, &result) == RONMODBASE_TOOLTIP_VALUE_REPLACED &&
          std::string_view(result.owner) == "mod-a", "First forced takeover failed");
    check(values.resolve(key, "de")->numbers[7] == 40, "First replaced provider never became effective");

    request.context = &third;
    check(values.register_value("mod-c", &request, &result) == RONMODBASE_TOOLTIP_VALUE_REPLACED &&
          std::string_view(result.owner) == "mod-b", "Second forced takeover failed");
    request.callback = nullptr;
    check(values.register_value("mod-b", &request, &result) == RONMODBASE_TOOLTIP_VALUE_INVALID_ARGUMENT &&
          result.owner[0] == '\0', "Invalid forced registration should not change ownership");
    check(!values.resolve(L"BUILDINGS/HANGINGGARDENS", "de"), "Provider leaked into a different tooltip");

    const auto resolved = values.resolve(key, "de");
    check(resolved && resolved->number_present[7] && resolved->numbers[7] == -5 &&
          resolved->number_present[8] && resolved->numbers[8] == 18 && !resolved->number_present[9],
          "Forced takeover modified independent slots");
    check(resolved->string_present[7] && std::wstring_view(resolved->strings[7].data()) == L"Städte",
          "Independent string provider did not survive takeover");
    check(third.calls == 1 && third.last_key == key && third.last_language == "de",
          "Winner did not receive the native help key and game language");
}

void defaults_and_validation() {
    rf::TooltipValues values;
    TestProvider unavailable{.number = 95, .available = false};
    const std::wstring overlong(RONMODBASE_TOOLTIP_VALUE_MAX_TEXT + 1, L'a');
    TestProvider malformed{.text = overlong};
    TestProvider text{.text = L"αβ"};
    auto request = registration(key, RONMODBASE_TOOLTIP_VALUE_NUMBER, 7, unavailable);
    check(values.register_value("mod-a", &request, nullptr) == RONMODBASE_TOOLTIP_VALUE_REGISTERED,
          "Could not register unavailable provider");
    request = registration(key, RONMODBASE_TOOLTIP_VALUE_STRING, 8, malformed);
    check(values.register_value("mod-a", &request, nullptr) == RONMODBASE_TOOLTIP_VALUE_REGISTERED,
          "Could not register malformed provider fixture");
    request = registration(key, RONMODBASE_TOOLTIP_VALUE_STRING, 9, text);
    check(values.register_value("mod-a", &request, nullptr) == RONMODBASE_TOOLTIP_VALUE_REGISTERED,
          "Could not register valid text fixture");
    request.index = 6;
    check(values.register_value("mod-b", &request, nullptr) == RONMODBASE_TOOLTIP_VALUE_INVALID_ARGUMENT,
          "Accepted a Vanilla-owned index");
    request = registration(L"WONDERS/PYRAMIDS", RONMODBASE_TOOLTIP_VALUE_STRING, 9, text);
    check(values.register_value("mod-b", &request, nullptr) == RONMODBASE_TOOLTIP_VALUE_INVALID_ARGUMENT,
          "Accepted an unsupported help path");
    request = registration(L"units/theceo", RONMODBASE_TOOLTIP_VALUE_NUMBER, 7, unavailable);
    check(values.register_value("mod-b", &request, nullptr) == RONMODBASE_TOOLTIP_VALUE_REGISTERED &&
          values.resolve(L"UNITS/THECEO", "en").has_value(), "Expected an audited Patriot help key to resolve");
    request = registration(L"UNITS/PIKEMEN", RONMODBASE_TOOLTIP_VALUE_STRING, 0, text);
    check(values.register_value("mod-b", &request, nullptr) == RONMODBASE_TOOLTIP_VALUE_REGISTERED,
          "Primary unit help should accept a string in a free slot");
    request = registration(L"BUILDINGS/CITY", RONMODBASE_TOOLTIP_VALUE_NUMBER, 3, unavailable);
    check(values.register_value("mod-b", &request, nullptr) == RONMODBASE_TOOLTIP_VALUE_REGISTERED &&
          values.resolve(L"BUILDINGS/CITY", "en")->number_present[3],
          "Primary city help should accept the additional oil value");
    request = registration(L"TRIBES/TRIBE20CTW", RONMODBASE_TOOLTIP_VALUE_NUMBER, 9, unavailable);
    check(values.register_value("mod-b", &request, nullptr) == RONMODBASE_TOOLTIP_VALUE_REGISTERED,
          "Campaign nation help should accept its free number slot");
    request.index = 8;
    request.force = 1;
    check(values.register_value("mod-b", &request, nullptr) == RONMODBASE_TOOLTIP_VALUE_INVALID_ARGUMENT,
          "Force should not overwrite a native nation value");
    check(values.resolve(L"TRIBES/TRIBE20CTW", "en")->number_present[9] &&
          !values.resolve(L"TRIBES/TRIBE20", "en"), "Campaign and ordinary nation keys must be independent");
    for (std::uint32_t slot = 0; slot < rf::tooltip_slot_count; ++slot) {
        request = registration(L"MODS/EXAMPLE/HELP", RONMODBASE_TOOLTIP_VALUE_NUMBER, slot, unavailable);
        check(values.register_value("example", &request, nullptr) == RONMODBASE_TOOLTIP_VALUE_REGISTERED,
              "Mod-owned tooltips should have all ten number slots");
        request = registration(L"MODS/EXAMPLE/HELP", RONMODBASE_TOOLTIP_VALUE_STRING, slot, text);
        check(values.register_value("example", &request, nullptr) == RONMODBASE_TOOLTIP_VALUE_REGISTERED,
              "Mod-owned tooltips should have all ten string slots");
    }
    request = registration(key, RONMODBASE_TOOLTIP_VALUE_STRING, 9, text, 2);
    check(values.register_value("mod-b", &request, nullptr) == RONMODBASE_TOOLTIP_VALUE_INVALID_ARGUMENT,
          "Accepted an invalid force flag");
    const auto resolved = values.resolve(key, nullptr);
    check(resolved && resolved->number_present[7] && resolved->numbers[7] == 0,
          "Provider writes escaped its unavailable result");
    check(resolved->string_present[8] && resolved->strings[8][0] == L'\0',
          "Unterminated provider text escaped the bounded buffer");
    check(resolved->string_present[9] && std::wstring_view(resolved->strings[9].data()) == L"αβ" &&
          text.last_language == "en", "Valid Unicode output or language fallback failed");
}

void live_rule_values() {
    using rf::tooltip_game::read_tooltip_rule;
    constexpr std::size_t reference_offset = 0x8061e4;
    constexpr std::size_t constants_offset = 0xa38b88;
    constexpr std::size_t metro_offset = 0x150;
    constexpr std::size_t city_gather_offset = 0x264;
    std::vector<std::byte> mapped_image(constants_offset + 3432);
    const auto* constants = mapped_image.data() + constants_offset;
    const auto image = reinterpret_cast<std::uintptr_t>(mapped_image.data());
    const auto write_value = [&](std::size_t offset, std::int32_t value) {
        std::memcpy(mapped_image.data() + constants_offset + offset, &value, sizeof(value));
    };

    check(!read_tooltip_rule(image, L"METRO_BUILDINGS", {}), "An uninitialized constants reference was accepted");
    std::memcpy(mapped_image.data() + reference_offset, &constants, sizeof(constants));
    write_value(metro_offset, 9);
    check(read_tooltip_rule(image, L"metro_buildings", {}) == std::int32_t{9}, "Stock live scalar rule value was lost");
    write_value(metro_offset, 11);
    check(read_tooltip_rule(image, L"METRO_BUILDINGS", {}) == std::int32_t{11}, "A later scalar rule value was not read");

    write_value(city_gather_offset, 5);
    write_value(city_gather_offset + 5 * sizeof(std::int32_t), -7);
    check(read_tooltip_rule(image, L"CITY_GATHER", std::size_t{0}) == std::int32_t{5} &&
          read_tooltip_rule(image, L"CITY_GATHER", std::size_t{5}) == std::int32_t{-7},
          "The first or last signed array entry was read incorrectly");
    check(!read_tooltip_rule(image, L"CITY_GATHER", {}) &&
          !read_tooltip_rule(image, L"CITY_GATHER", std::size_t{6}) &&
          !read_tooltip_rule(image, L"METRO_BUILDINGS", std::size_t{0}), "Invalid array or scalar index was accepted");

    write_value(0xb4c, 384);
    check(read_tooltip_rule(image, L"HERO_FORCED_MARCH_SPEED_BONUS_PERCENT", {}) == 50,
          "Hero Forced March multiplier was not displayed as a bonus percentage");
    write_value(0xb4c, 192);
    check(read_tooltip_rule(image, L"HERO_FORCED_MARCH_SPEED_BONUS_PERCENT", {}) == -25,
          "Hero Forced March multiplier below one lost the negative percentage");
    write_value(0x874, 7);
    check(read_tooltip_rule(image, L"AMERICANS_MARINE_ENTRENCH_SECONDS", {}) == 5,
          "Marine entrenchment counter was not displayed in game seconds");
    write_value(0x874, 16);
    check(read_tooltip_rule(image, L"AMERICANS_MARINE_ENTRENCH_SECONDS", {}) == 15,
          "Marine entrenchment conversion did not account for the 16-frame interval");

    constexpr std::size_t unit_types_reference = 0x8061fc;
    constexpr std::size_t unit_types_object = 0x80a264;
    using TestUnit = std::array<std::byte, 0x2f0>;
    std::array<const std::byte*, 360> unit_types{};
    TestUnit general{}, alexander{}, napoleon{};
    const auto set_unit = [&](TestUnit& unit, std::size_t index, std::int32_t mana) {
        const auto vtable = image + 0x741fd4;
        std::memcpy(unit.data(), &vtable, sizeof(vtable));
        std::memcpy(unit.data() + 4, &index, sizeof(index));
        std::memcpy(unit.data() + 0x2ec, &mana, sizeof(mana));
        unit_types[index] = unit.data();
    };
    const auto* unit_types_data = unit_types.data();
    const auto* unit_table = mapped_image.data() + unit_types_object;
    const auto unit_count = static_cast<std::int32_t>(unit_types.size());
    std::memcpy(mapped_image.data() + unit_types_reference, &unit_table, sizeof(unit_table));
    std::memcpy(mapped_image.data() + unit_types_object + 4, &unit_count, sizeof(unit_count));
    std::memcpy(mapped_image.data() + unit_types_object + 0x10, &unit_types_data, sizeof(unit_types_data));
    set_unit(general, 54, 1000);
    set_unit(alexander, 358, 4000);
    set_unit(napoleon, 359, 3500);
    check(read_tooltip_rule(image, L"ALEXANDER_MAX_CRAFT_PERCENT", {}) == 400 &&
          read_tooltip_rule(image, L"NAPOLEON_MAX_CRAFT_PERCENT", {}) == 350,
          "The heroes did not read their own unit type and compare its craft to the General");
    set_unit(general, 54, 500);
    check(read_tooltip_rule(image, L"ALEXANDER_MAX_CRAFT_PERCENT", {}) == 800,
          "A General's changed craft did not update the hero comparison");
    set_unit(general, 54, 0);
    check(!read_tooltip_rule(image, L"ALEXANDER_MAX_CRAFT_PERCENT", {}),
          "A General with zero craft is not a valid reference");
    set_unit(general, 54, 1000);
    unit_types[358] = napoleon.data();
    check(!read_tooltip_rule(image, L"ALEXANDER_MAX_CRAFT_PERCENT", {}),
          "A different unit type was accepted for Alexander");

    rf::tooltip_bindings::Slots slots;
    slots.numbers[7] = rf::tooltip_bindings::Number{.literal = 99};
    slots.numbers[8] = rf::tooltip_bindings::Number{.rule = L"METRO_BUILDINGS"};
    slots.strings[7] = rf::tooltip_bindings::Text{.plain = L"Cities"};
    rf::TooltipValues values;
    TestProvider provider{.number = -3};
    const auto request = registration(key, RONMODBASE_TOOLTIP_VALUE_NUMBER, 7, provider);
    check(values.register_value("mod-a", &request, nullptr) == RONMODBASE_TOOLTIP_VALUE_REGISTERED,
          "Could not register SDK provider for XML composition fixture");
    auto resolved = values.resolve(key, "en");
    check(resolved.has_value(), "Expected SDK registration to resolve in XML composition fixture");
    rf::tooltip_bindings::fill_unclaimed(*resolved, slots, image);
    check(resolved->number_present[7] && resolved->numbers[7] == -3 &&
          resolved->number_present[8] && resolved->numbers[8] == 11 &&
          resolved->string_present[7] && std::wstring_view(resolved->strings[7].data()) == L"Cities" &&
          !resolved->number_present[9] && !resolved->string_present[8], "Composed SDK and XML slots were not independent");

    slots.strings[9] = rf::tooltip_bindings::Text{
        .if_rule = L"AMERICANS_FREE_SCIENCE",
        .translations = {{"de", L"Wissenschaft"}, {"en", L"Science"}},
    };
    rf::TooltipValues::Values conditional;
    write_value(0x87c, 0);
    rf::tooltip_bindings::fill_unclaimed(conditional, slots, image, "de");
    check(conditional.string_present[9] && conditional.strings[9][0] == L'\0',
          "A disabled condition must resolve to empty text");
    write_value(0x87c, 1);
    conditional = {};
    rf::tooltip_bindings::fill_unclaimed(conditional, slots, image, "de");
    check(std::wstring_view(conditional.strings[9].data()) == L"Wissenschaft",
          "An active condition must resolve using the current language");
    conditional = {};
    rf::tooltip_bindings::fill_unclaimed(conditional, slots, image, "it");
    check(std::wstring_view(conditional.strings[9].data()) == L"Science",
          "A missing condition translation must fall back to English");
}

void xml_bindings() {
    namespace bindings = rf::tooltip_bindings;
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    struct Temporary {
        std::filesystem::path file;
        ~Temporary() {
            std::error_code error;
            std::filesystem::remove(file, error);
        }
    };
    const Temporary fixture{std::filesystem::temp_directory_path() / (L"ron-tooltip-values-" + std::to_wstring(nonce) + L".xml")};
    const auto parse = [&](std::string_view xml) {
        std::ofstream output(fixture.file, std::ios::binary | std::ios::trunc);
        output << xml;
        output.close();
        check(output.good(), "Could not write XML tooltip binding fixture");
        return bindings::read(fixture.file);
    };
    const auto accepted = parse(
        "<TOOLTIP_VALUES><TOOLTIP key='buildings/Metropolis'><NUMBER index='7' rule='metro_buildings'/>"
        "<NUMBER index='8' rule='CITY_GATHER' entry='3'/><NUMBER index='9' value='-2147483648'/>"
        "<NUMBER index='3' rule='CITY_GATHER' entry='5'/>"
        "<STRING index='7'>St&#228;dte &amp; M&#228;rkte</STRING>"
        "<STRING index='9' if-rule='AMERICANS_FREE_SCIENCE'><TEXT lang='en'>Science</TEXT>"
        "<TEXT lang='de'>Wissenschaft</TEXT></STRING></TOOLTIP>"
        "<TOOLTIP key='UNITS/THECEO'><NUMBER index='8' value='+2147483647'/>"
        "<STRING index='9'/></TOOLTIP></TOOLTIP_VALUES>");
    const auto city = accepted.find(L"BUILDINGS/METROPOLIS");
    const auto ceo = accepted.find(L"units/theceo");
    check(city && city->numbers[3] && city->numbers[3]->entry == std::size_t{5} &&
          city->numbers[7] && city->numbers[7]->rule == L"METRO_BUILDINGS" && !city->numbers[7]->entry &&
          !city->numbers[7]->literal &&
          city->numbers[8] && city->numbers[8]->rule == L"CITY_GATHER" && city->numbers[8]->entry == std::size_t{3} &&
          city->numbers[9] && city->numbers[9]->literal == (std::numeric_limits<std::int32_t>::min)(),
          "XML tooltip rule mapping or minimum value was lost");
    check(city->strings[7] && city->strings[7]->plain == L"St\u00e4dte & M\u00e4rkte" && !city->strings[8] &&
          ceo && ceo->numbers[8] && ceo->numbers[8]->literal == (std::numeric_limits<std::int32_t>::max)() &&
          ceo->strings[9] && ceo->strings[9]->plain.empty() && !accepted.find(L"BUILDINGS/CASTLE"),
          "XML tooltip exact-key match or literal output was lost");
    check(city->strings[9] && city->strings[9]->if_rule == L"AMERICANS_FREE_SCIENCE" &&
          city->strings[9]->translations.at("de") == L"Wissenschaft", "Localized tooltip condition was lost");
    check(parse("<TOOLTIP_VALUES/>").empty(), "Empty tooltip binding file was not empty");

    const auto rejects = [&](std::string_view xml) {
        try {
            static_cast<void>(parse(xml));
        } catch (const std::runtime_error&) { return; }
        throw std::runtime_error("Accepted invalid XML tooltip bindings");
    };
    const auto rejects_slot = [&](std::string_view xml) {
        rejects("<TOOLTIP_VALUES><TOOLTIP key='BUILDINGS/CITY'>" + std::string(xml) + "</TOOLTIP></TOOLTIP_VALUES>");
    };
    rejects_slot("<NUMBER index='2' value='50'/>");
    rejects_slot("<STRING index='9' if-rule='AMERICANS_FREE_SCIENCE'><TEXT lang='de'>Only German</TEXT></STRING>");
    rejects_slot("<NUMBER index='7' value='2147483648'/>");
    rejects_slot("<NUMBER index='7' value='-2147483649'/>");
    rejects_slot("<NUMBER index='7' value='3.14'/>");
    rejects_slot("<NUMBER index='7' rule='CITY_GATHER' entry='6'/>");
    rejects_slot("<NUMBER index='7' rule='CITY_GATHER'/>");
    rejects_slot("<NUMBER index='7' rule='METRO_BUILDINGS' entry='0'/>");
    rejects_slot("<NUMBER index='7' rule='UNKNOWN_NUMBER'/>");
    rejects_slot("<NUMBER index='7' rule='CITY_BUILDINGS' value='3'/>");
    rejects_slot("<NUMBER index='7' value='1'/><NUMBER index='7' value='2'/>");
    rejects_slot("<STRING index='7'><B>markup</B></STRING>");
    rejects_slot("<STRING index='7'>" + std::string(RONMODBASE_TOOLTIP_VALUE_MAX_TEXT + 1, 'a') + "</STRING>");
    rejects("<TOOLTIP_VALUES><TOOLTIP key='BUILDINGS/CITY'><NUMBER index='7' value='1'/></TOOLTIP>"
            "<TOOLTIP key='buildings/city'><NUMBER index='8' value='2'/></TOOLTIP></TOOLTIP_VALUES>");
    rejects("<!DOCTYPE TOOLTIP_VALUES [<!ENTITY example 'reserved'>]><TOOLTIP_VALUES/>");
}

std::string_view help_entry(std::string_view help, std::string_view name) {
    const auto start = help.find("<ENTRY name=\"" + std::string(name) + "\"");
    const auto end = help.find("</ENTRY>", start);
    check(start != help.npos && end != help.npos, "Could not locate stock help template");
    return help.substr(start, end - start);
}

void isolated_template_miss(const std::filesystem::path& data) {
    using namespace rf::tooltip_xml;
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    struct Fixture {
        std::filesystem::path dir;
        ~Fixture() {
            std::error_code error;
            std::filesystem::remove(dir / L"help.xml", error);
            std::filesystem::remove(dir / L"help.patch.xml", error);
            std::filesystem::remove(dir, error);
        }
    };
    const auto dir = std::filesystem::temp_directory_path() / (L"ron-tooltip-" + std::to_wstring(nonce));
    check(std::filesystem::create_directory(dir), "Could not create tooltip test directory");
    const Fixture fixture{dir};
    std::ifstream input(data / L"help.xml", std::ios::binary);
    check(input.good(), "Could not read the unmodified English help fixture");
    std::string help(std::istreambuf_iterator<char>(input), {});
    const auto entry = help_entry(help, "FORBIDDENCITY");
    const auto start = static_cast<std::size_t>(entry.data() - help.data());
    help.replace(start, entry.size(), "<ENTRY name=\"FORBIDDENCITY\"><STRING>Custom city tooltip.</STRING>");
    const auto file = dir / L"help.xml";
    std::ofstream modified(file, std::ios::binary);
    modified << help;
    modified.close();
    check(modified.good(), "Could not write the modified tooltip fixture");
    const auto prepared = prepare(file, {}, Kind::help);
    check(help_entry(prepared, "FORBIDDENCITY").contains("Custom city tooltip."),
          "The unknown city template was modified");
    check(help_entry(prepared, "REDFORT").contains("$NUMBER3%"),
          "The unknown city template prevented a separate stock correction");

    const auto patch_path = dir / L"help.patch.xml";
    std::ofstream patch(patch_path, std::ios::binary);
    patch << "<ROOT><BUILDINGS><ENTRY name=\"REDFORT\"><STRING>Mod-patched Fort.</STRING></ENTRY></BUILDINGS></ROOT>";
    patch.close();
    check(patch.good(), "Could not write the tooltip mod patch fixture");
    const auto patched = prepare(file, patch_path, Kind::help);
    check(help_entry(patched, "REDFORT").contains("Mod-patched Fort.") &&
          help_entry(patched, "FORBIDDENCITY").contains("Custom city tooltip.") &&
          help_entry(patched, "PORCELAIN").contains("$NUMBER3"),
          "The explicit patch and independent stock corrections were not combined");
}

void stock_templates(const std::filesystem::path& data) {
    using namespace rf::tooltip_xml;
    const auto started = std::chrono::steady_clock::now();
    for (const std::wstring_view suffix : {L"", L".7", L".10", L".12", L".16"}) {
        const auto help = prepare(data / filename(Kind::help, false, suffix), {}, Kind::help);
        for (const auto name : {"PYRAMIDS", "HANGINGGARDENS"}) {
            const auto description = help_entry(help, name);
            const auto slot = description.find("$NUMBER4");
            check(slot != description.npos && description.find("$NUMBER4", slot + 8) == description.npos,
                  "Wrong count of discount placeholders");
        }
        check(help_entry(help, "FORBIDDENCITY").contains("$NUMBER2") &&
              !help_entry(help, "FORBIDDENCITY").contains("+50"), "Wrong Forbidden City income value");
        check(help_entry(help, "PORCELAIN").contains("$NUMBER2") &&
              help_entry(help, "PORCELAIN").contains("$NUMBER3"), "Porcelain Tower lost a separate income category");
        for (const auto name : {"REDFORT", "REDFORTCTW"}) {
            const auto description = help_entry(help, name);
            check(description.contains("$NUMBER1") && description.contains("$NUMBER3%"),
                  "Wrong Red Fort healing or HP slots");
        }
        check(help_entry(help, "TRIBE22").contains("$NUMBER7") && help_entry(help, "TRIBE22").contains("$NUMBER5"),
              "Wrong Dutch interest or ship upgrade values");
        check(help_entry(help, "TRIBE11").contains("$NUMBER8"), "Wrong British free Fishing Boat value");
        check(help_entry(help, "TRIBE18").contains("$NUMBER1%") && !help_entry(help, "TRIBE18").contains("+10%"),
              "Wrong Iroquois health value");
        for (const auto name : {"TRIBE20", "TRIBE20CTW"})
            check(help_entry(help, name).contains("$NUMBER8"), "Wrong American upgrade discount");
        check(help_entry(help, "TERRACOTTAARMY").contains("$STRING3") &&
              !help_entry(help, "TERRACOTTAARMY").contains("$NUMBER3"), "Terracotta delay must be the formatted time");
        const auto lookup = prepare(data / filename(Kind::rules_lookup, false, suffix), {}, Kind::rules_lookup);
        const auto category = lookup.find("<CAT hash=\"3630095\"");
        const auto row = lookup.find("<STRING hash=\"500231088\" hash_i=\"505352868\"", category);
        const auto end = lookup.find("</STRING>", row);
        check(category != lookup.npos && row != lookup.npos && end != lookup.npos, "Missing Capitalism lookup");
        const auto description = std::string_view(lookup).substr(row, end - row);
        const auto income = description.find("$NUMBER0");
        const auto gift = description.find("$NUMBER1");
        check(income < gift && gift != description.npos &&
              description.find("$NUMBER0", income + 8) == description.npos &&
              description.find("$NUMBER1", gift + 8) == description.npos, "Wrong oil placeholders");
        const auto socialism = lookup.find("<STRING hash=\"783216897\" hash_i=\"788610393\"", category);
        const auto socialism_end = lookup.find("</STRING>", socialism);
        check(socialism != lookup.npos && socialism_end != lookup.npos &&
              std::string_view(lookup).substr(socialism, socialism_end - socialism).contains("$NUMBER0%"),
              "Wrong Socialism discount");
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
    std::cout << "Ten stock language XML documents prepared in " << elapsed.count() << " ms\n";
    isolated_template_miss(data);
}

}

int wmain(int argc, wchar_t** argv) {
    try {
        conflict_contract();
        defaults_and_validation();
        live_rule_values();
        xml_bindings();
        if (argc == 2) stock_templates(argv[1]);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
