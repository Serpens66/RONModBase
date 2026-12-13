#include "mods/tooltip_values.hpp"
#include "mods/tooltip_xml.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>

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
          values.resolve(key, "de")->numbers[0] == 34, "Owner update did not take effect");

    request = registration(key, RONMODBASE_TOOLTIP_VALUE_NUMBER, 8, other_number);
    check(values.register_value("mod-a", &request, nullptr) == RONMODBASE_TOOLTIP_VALUE_REGISTERED,
          "Second number slot was not independent");
    request = registration(key, RONMODBASE_TOOLTIP_VALUE_STRING, 7, text);
    check(values.register_value("mod-b", &request, nullptr) == RONMODBASE_TOOLTIP_VALUE_REGISTERED,
          "String and number at the same index collided");

    request = registration(L"buildings/pyramids", RONMODBASE_TOOLTIP_VALUE_NUMBER, 7, second);
    check(values.register_value("mod-b", &request, &result) == RONMODBASE_TOOLTIP_VALUE_CONFLICT &&
          std::string_view(result.owner) == "mod-a" && values.resolve(key, "de")->numbers[0] == 34,
          "Unforced conflict did not preserve the provider and report its owner");
    request.force = 1;
    check(values.register_value("mod-b", &request, &result) == RONMODBASE_TOOLTIP_VALUE_REPLACED &&
          std::string_view(result.owner) == "mod-a", "First forced takeover failed");
    check(values.resolve(key, "de")->numbers[0] == 40, "First replaced provider never became effective");

    request.context = &third;
    check(values.register_value("mod-c", &request, &result) == RONMODBASE_TOOLTIP_VALUE_REPLACED &&
          std::string_view(result.owner) == "mod-b", "Second forced takeover failed");
    request.callback = nullptr;
    check(values.register_value("mod-b", &request, &result) == RONMODBASE_TOOLTIP_VALUE_INVALID_ARGUMENT &&
          result.owner[0] == '\0', "Invalid forced registration should not change ownership");
    check(!values.resolve(L"BUILDINGS/HANGINGGARDENS", "de"), "Provider leaked into a different tooltip");

    const auto resolved = values.resolve(key, "de");
    check(resolved && resolved->number_present[0] && resolved->numbers[0] == -5 &&
          resolved->number_present[1] && resolved->numbers[1] == 18 && !resolved->number_present[2],
          "Forced takeover modified independent slots");
    check(resolved->string_present[0] && std::wstring_view(resolved->strings[0].data()) == L"Städte",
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
    request = registration(key, RONMODBASE_TOOLTIP_VALUE_STRING, 9, text, 2);
    check(values.register_value("mod-b", &request, nullptr) == RONMODBASE_TOOLTIP_VALUE_INVALID_ARGUMENT,
          "Accepted an invalid force flag");
    const auto resolved = values.resolve(key, nullptr);
    check(resolved && resolved->number_present[0] && resolved->numbers[0] == 0,
          "Provider writes escaped its unavailable result");
    check(resolved->string_present[1] && resolved->strings[1][0] == L'\0',
          "Unterminated provider text escaped the bounded buffer");
    check(resolved->string_present[2] && std::wstring_view(resolved->strings[2].data()) == L"αβ" &&
          text.last_language == "en", "Valid Unicode output or language fallback failed");
}

void stock_templates(const std::filesystem::path& data) {
    using namespace rf::tooltip_xml;
    const auto started = std::chrono::steady_clock::now();
    for (const std::wstring_view suffix : {L"", L".7", L".10", L".12", L".16"}) {
        const auto help = prepare(data / filename(Kind::help, false, suffix), {}, Kind::help);
        const auto find_entry = [&](std::string_view name) {
            const auto start = help.find("<ENTRY name=\"" + std::string(name) + "\"");
            const auto end = help.find("</ENTRY>", start);
            check(start != help.npos && end != help.npos, "Could not locate stock wonder template");
            return std::string_view(help).substr(start, end - start);
        };
        for (const auto name : {"PYRAMIDS", "HANGINGGARDENS"}) {
            const auto description = find_entry(name);
            const auto slot = description.find("$NUMBER4");
            check(slot != description.npos && description.find("$NUMBER4", slot + 8) == description.npos,
                  "Wrong count of discount placeholders");
        }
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
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
    std::cout << "Ten stock language XML documents prepared in " << elapsed.count() << " ms\n";
}

}

int wmain(int argc, wchar_t** argv) {
    try {
        conflict_contract();
        defaults_and_validation();
        if (argc == 2) stock_templates(argv[1]);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
