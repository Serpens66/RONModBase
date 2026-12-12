#include "fixes/additive_mods/xml_combination.hpp"
#include <windows.h>
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace rf::additive_mods;

namespace {

void check(bool success, const char* message) {
    if (!success) throw std::runtime_error(message);
}

void write(const fs::path& file, std::string_view contents) {
    fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    out.close();
    check(out.good(), "Cannot write XML combination test fixture");
}

std::string read(const fs::path& file) {
    std::ifstream source(file, std::ios::binary);
    check(source.good(), "Cannot read XML combination test output");
    return {std::istreambuf_iterator<char>(source), {}};
}

class Fixture {
public:
    fs::path root = fs::temp_directory_path() / (L"ronmodbase-xml-combination-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    Fixture() { check(fs::create_directory(root), "Cannot create XML combination fixture"); }
    ~Fixture() { std::error_code error; fs::remove_all(root, error); }
};

std::string rules(std::string_view cap, std::string_view farms) {
    return "<ROOT><CONSTANTS><!-- keep --><COMMERCE_CAP entry0=\"" + std::string(cap) +
        "\" entry1=\"100\"/><FARMS_PER_CITY_BASE value=\"" + std::string(farms) + "\"/></CONSTANTS></ROOT>";
}

std::string unit(std::string_view type, std::string_view cost) {
    return "<UNIT><NAME>Same name</NAME><GRAPH>same</GRAPH><WHERE>same</WHERE><TYPENAME>" + std::string(type) +
        "</TYPENAME><COST>" + std::string(cost) + "</COST></UNIT>";
}

void verify_game_data(const fs::path& game, const fs::path& source) {
    const auto combined = merge_xml_combination(game, std::array{source});
    check(combined.conflicts.empty() && combined.files.contains(L"Data/rules.xml") &&
        combined.files.contains(L"Data/unitrules.xml") && combined.files.contains(L"Data/techrules.xml"),
        "Ordinary game XML did not produce the expected gameplay files");
}

void verify_section_merging(const fs::path& game, const fs::path& mod_a, const fs::path& mod_b) {
    const auto relative = fs::path(L"Data") / L"rules.xml";
    const auto base = rules("70", "5");
    const auto with_categories = [](std::string xml, std::string_view values) {
        xml.insert(xml.find("</ROOT>"), "<CATEGORIES id=\"playerslots\">" + std::string(values) + "</CATEGORIES>");
        return xml;
    };
    const auto original = "<CATEGORY name=\"Open\"/><CATEGORY name=\"Closed\"/>";
    write(game / relative, with_categories(base, original));
    write(mod_a / relative, with_categories(rules("70","7"), "<CATEGORY name=\"Open\"/>"));
    write(mod_b / relative, with_categories(rules("90","5"), original));
    const auto changes = merge_xml_combination(game, std::array{mod_a,mod_b});
    const auto& combined = changes.files.at(relative);
    check(changes.conflicts.empty() && combined.contains("entry0=\"90\"") && combined.contains("value=\"7\"") &&
        !combined.contains("Closed"), "An independent structural section swallowed a scalar change");
    write(mod_b / relative, with_categories(rules("90","5"), "<CATEGORY name=\"Closed\"/>"));
    const auto overlap = merge_xml_combination(game, std::array{mod_a,mod_b});
    check(overlap.conflicts.size() == 1 && overlap.conflicts.front().whole_section &&
        overlap.files.at(relative).contains("Closed") && overlap.files.at(relative).contains("value=\"7\""),
        "Different section replacements were not resolved locally");
}

}

int wmain(int argc, wchar_t** argv) try {
    if (argc == 3) {
        verify_game_data(argv[1], argv[2]);
        return 0;
    }
    const Fixture fixture;
    const auto game = fixture.root / L"game";
    const auto a = fixture.root / L"a";
    const auto b = fixture.root / L"b";
    const auto c = fixture.root / L"c";
    const auto d = fixture.root / L"d";
    const auto e = fixture.root / L"e";
    const auto rules_file = fs::path(L"Data") / L"rules.xml";
    const auto unit_file = fs::path(L"Data") / L"unitrules.xml";
    write(game / rules_file, rules("70", "5"));
    write(a / rules_file, rules("80", "5"));
    write(b / rules_file, rules("70", "7"));
    write(c / rules_file, rules("80", "5"));
    write(d / L"Data/rules.patch.xml", "<ROOT><CONSTANTS><COMMERCE_CAP entry0=\"90\"/></CONSTANTS></ROOT>");
    write(e / rules_file, "<?xml version=\"1.0\"?><ROOT> \n <CONSTANTS><COMMERCE_CAP entry1=\"100\" entry0=\"70\" />"
        "<FARMS_PER_CITY_BASE value=\"5\"/></CONSTANTS></ROOT>");
    check(has_xml_combination_inputs(game, a) && has_xml_combination_inputs(game, d) &&
          !has_xml_combination_inputs(game, game / L"no-package"), "Incorrect XML eligibility");
    const auto independent = merge_xml_combination(game, std::array{a,b});
    check(independent.conflicts.empty(), "Unchanged complete fields created a conflict");
    check(independent.files.at(rules_file).contains("entry0=\"80\"") &&
          independent.files.at(rules_file).contains("value=\"7\""), "One-mod changes were lost");
    check(merge_xml_combination(game, std::array{e}).files.empty(), "Formatting alone became an override");

    const auto ordered = std::array{a,b,c,d,e};
    const auto overlap = merge_xml_combination(game, ordered);
    check(overlap.conflicts.size() == 1, "Expected only the commerce conflict");
    const auto& row = overlap.conflicts.front();
    check(row.field == L"COMMERCE_CAP/@entry0" && row.alternatives.size() == 3 &&
        row.alternatives[1].sources == std::vector<std::size_t>{0,2} &&
        row.alternatives[row.proposed].label == L"90", "Incorrect choices or provenance for five mods");
    const XmlCombinationChoices choose_80{{row.key, row.alternatives[1].key}};
    const auto reversed = merge_xml_combination(game, std::array{d,c,b,e,a}, choose_80);
    check(reversed.files.at(rules_file).contains("entry0=\"80\"") &&
          reversed.files.at(rules_file).contains("value=\"7\""), "Saved choice or disjoint value lost on reorder");

    write(game / unit_file, "<ROOT>" + unit("one","1f") + unit("two","2f") + "</ROOT>");
    write(a / unit_file, "<ROOT>" + unit("one","5f") + unit("two","2f") + "</ROOT>");
    write(b / unit_file, "<ROOT>" + unit("one","1f") + unit("two","6f") + "</ROOT>");
    write(c / unit_file, "<ROOT>" + unit("two","3f") + unit("one","1f") + "</ROOT>");
    const auto units = merge_xml_combination(game, std::array{a,b});
    check(units.conflicts.empty() && units.files.at(unit_file).contains("<COST>5f</COST>") &&
        units.files.at(unit_file).contains("<COST>6f</COST>"), "Disambiguated unit edits did not merge");
    const auto structural = merge_xml_combination(game, std::array{a,c});
    check(structural.conflicts.size() == 1 && structural.conflicts.front().whole_file &&
        structural.files.at(unit_file) == read(c / unit_file), "Structural change lacked an exact file choice");

    const auto new_file = fs::path(L"Data") / L"new_fixes.xml";
    write(a / new_file, "<ROOT><VALUE>1</VALUE></ROOT>");
    write(b / new_file, "<ROOT><VALUE>2</VALUE></ROOT>");
    const auto added = merge_xml_combination(game, std::array{a,b});
    check(added.conflicts.size() == 1 && !added.conflicts.front().has_original &&
        added.files.at(new_file) == read(b / new_file), "New-file conflict did not preserve file alternatives");
    const auto& added_row = added.conflicts.front();
    const auto without_added = merge_xml_combination(game, std::array{a,b}, {{added_row.key, added_row.alternatives[0].key}});
    check(!without_added.files.contains(new_file), "Could not choose the absence of an added file");

    const auto output = save_xml_combination(fixture.root / L"mods", L"Multi", without_added);
    check(read(output / L"info.xml").contains("Data\\unitrules.xml") &&
          read(output / L"info.xml").contains("Data\\rules.xml") &&
          read(output / rules_file) == without_added.files.at(rules_file), "Generated multi-file package was incomplete");
    verify_section_merging(fixture.root / L"section-game", fixture.root / L"section-a", fixture.root / L"section-b");
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
