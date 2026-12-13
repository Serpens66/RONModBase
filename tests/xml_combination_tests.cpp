#include "fixes/additive_mods/xml_combination.hpp"
#include "hooks/xml_path.hpp"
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

void verify_building_support_merging(const fs::path& game, const fs::path& a, const fs::path& b) {
    const auto relative = fs::path(L"Data") / L"buildingrules.xml";
    const auto building = [](std::string_view resource, std::string_view amount, std::string_view hits) {
        return "<BUILDINGS><BUILDING><NAME>Barracks</NAME><SUPPORT0>" + std::string(resource) +
            "</SUPPORT0><SUPPORTVALUE0>" + std::string(amount) + "</SUPPORTVALUE0><HITS>" +
            std::string(hits) + "</HITS></BUILDING></BUILDINGS>";
    };
    write(game / relative, building("timber", "50", "120"));
    write(a / relative, building("food", "50", "140"));
    write(b / relative, building("timber", "20", "120"));
    const auto combined = merge_xml_combination(game, std::array{a,b});
    const auto& xml = combined.files.at(relative);
    check(combined.conflicts.size() == 1 && xml.contains("<SUPPORT0>timber</SUPPORT0>") &&
        xml.contains("<SUPPORTVALUE0>20</SUPPORTVALUE0>") && xml.contains("<HITS>140</HITS>"),
        "Building ramp resource and amount mixed across mods");
    const auto& conflict = combined.conflicts.front();
    check(conflict.field.ends_with(L"SUPPORT0 + SUPPORTVALUE0") &&
        conflict.alternatives.size() == 3 && conflict.alternatives[1].label == L"food / 50" &&
        conflict.alternatives[2].label == L"timber / 20", "Paired ramp choices lost values or owners");
    const XmlCombinationChoices choose_first{{conflict.key, conflict.alternatives[1].key}};
    const auto selected = merge_xml_combination(game, std::array{a,b}, choose_first);
    check(selected.files.at(relative).contains("<SUPPORT0>food</SUPPORT0>") &&
        selected.files.at(relative).contains("<SUPPORTVALUE0>50</SUPPORTVALUE0>"),
        "Explicit paired ramp choice did not restore the complete pair");
}

constexpr std::wstring_view map_path = L"mapstyles\\example.xml";
wchar_t first_path[64] = L"C:\\a.b\\map.xml";
bool saw_owned_path{};

const wchar_t* __stdcall prefer_xml_path(const RONModBaseXmlPathEventV1* event) {
    check(event->size == sizeof(*event) && !event->accepted_owner &&
        std::wstring_view(event->resolved_path, event->resolved_length) == L"stock",
        "Incorrect initial XML resolution event");
    return std::wstring_view(event->logical_path, event->logical_length) == map_path ? first_path : nullptr;
}

const wchar_t* __stdcall fallback_xml_path(const RONModBaseXmlPathEventV1* event) {
    if (std::wstring_view(event->logical_path, event->logical_length) == map_path) {
        saw_owned_path = event->accepted_owner && std::string_view(event->accepted_owner) == "preferred" &&
            std::wstring_view(event->accepted_path) == first_path;
        // The selected path must already be copied. Later callbacks can invalidate their own or prior storage.
        first_path[0] = L'Z';
        return L"C:\\fallback.xml";
    }
    return std::wstring_view(event->logical_path, event->logical_length) == L"rules.xml"
        ? L"C:\\rules.xml" : nullptr;
}

void verify_xml_path_resolution() {
    rf::XmlPathDispatch dispatch;
    check(dispatch.subscribe("preferred", prefer_xml_path) && dispatch.subscribe("fallback", fallback_xml_path) &&
        !dispatch.subscribe("preferred", fallback_xml_path), "Unexpected XML subscriber registration");
    check(dispatch.resolve(map_path, L"stock") == L"C:\\a.b\\map.xml" && saw_owned_path,
        "XML subscriber priority or winner information was lost");
    check(dispatch.resolve(L"rules.xml", L"stock") == L"C:\\rules.xml" &&
        dispatch.resolve(L"other.xml", L"stock").empty(), "XML fallback or pass-through was lost");
}

void verify_xml_path_claims(const fs::path& root) {
    rf::XmlPathDispatch dispatch;
    const auto source = root / L"map-source.xml";
    write(source, "<ROOT><MAP/></ROOT>");
    write(root / L"map-source.xml.7", "locally substituted XML");
    const auto digest = rf::file_sha256(source);
    int reserves{};
    const auto reserve = [&] { ++reserves; return RONMODBASE_HOOK_GROUP_OK; };
    const RONModBaseXmlPathClaimV1 core{L".\\mapstyles\\default.xml", source.c_str(), digest.c_str()};
    check(dispatch.claim("first", std::span(&core, 1), nullptr, reserve) == RONMODBASE_HOOK_GROUP_OK,
        "Exact XML claim with a language sibling was refused");
    const std::array pair{
        RONModBaseXmlPathClaimV1{L"Data\\tilesets.xml", source.c_str(), nullptr},
        RONModBaseXmlPathClaimV1{L"./MAPSTYLES/default.XML", source.c_str(), nullptr},
    };
    RONModBaseXmlPathConflictV1 conflict{};
    check(dispatch.claim("second", pair, &conflict, reserve) == RONMODBASE_HOOK_GROUP_CONFLICT &&
        conflict.candidate_index == 1 && std::string_view(conflict.owner) == "first" && reserves == 1 &&
        dispatch.resolve(L"data/tilesets.xml", L"stock").empty(), "Failed claim partially reserved a file");
    check(dispatch.resolve(core.logical_path, L"stock") == source.wstring() &&
        dispatch.resolve(L"mapstyles/default.xml", L"stock").empty() && dispatch.exact_source(source.wstring()),
        "Exact claim swallowed a different native logical path");
    check(dispatch.fingerprint("first") == "xml-route:./mapstyles/default.xml=" + digest + "\n" &&
        dispatch.fingerprint("second").empty(), "XML fingerprints did not bind the exact logical name and content");
    const RONModBaseXmlPathClaimV1 mismatched{L"rules.xml", source.c_str(), "mismatch"};
    check(dispatch.claim("third", std::span(&mismatched, 1), nullptr, reserve) == RONMODBASE_HOOK_GROUP_REFUSED &&
        reserves == 1, "An unexpected digest reserved a native hook");
    const auto refuse = [] { return RONMODBASE_HOOK_GROUP_CONFLICT; };
    check(dispatch.claim("third", std::span(pair).first(1), nullptr, refuse) == RONMODBASE_HOOK_GROUP_CONFLICT &&
        dispatch.fingerprint("third").empty(), "Uninstallable native hook left an XML claim");
    rf::Handle writer(CreateFileW(source.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    check(!writer, "Claimed bytes could be opened for writing");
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
    verify_building_support_merging(fixture.root / L"build-game", fixture.root / L"build-a", fixture.root / L"build-b");
    verify_xml_path_resolution();
    verify_xml_path_claims(fixture.root);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
