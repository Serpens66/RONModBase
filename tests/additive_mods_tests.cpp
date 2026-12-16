#include "fixes/additive_mods/rules.hpp"
#include "fixes/additive_mods/generic_xml_patch.hpp"
#include <windows.h>
#include <array>
#include <exception>
#include <fstream>
#include <iostream>
#include <iterator>
#include <thread>

namespace fs = std::filesystem;
using namespace rf::additive_mods;

namespace {
void verify(bool passed, const char* message) {
    if (!passed) throw std::runtime_error(message);
}

template<class Work>
void rejects(Work work, std::string_view message) {
    try {
        work();
    } catch (const ContentError& error) {
        verify(std::string_view(error.what()).find(message) != std::string_view::npos, error.what());
        return;
    }
    throw std::runtime_error("Expected a validation failure");
}

std::string read(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    verify(static_cast<bool>(input), "Could not read fixture");
    return {std::istreambuf_iterator<char>(input), {}};
}

void fixture(const fs::path& file, std::string_view xml) {
    std::ofstream output(file, std::ios::binary);
    output.write(xml.data(), static_cast<std::streamsize>(xml.size()));
    output.close();
    verify(static_cast<bool>(output), "Could not create fixture");
}

class Fixtures {
    fs::path root_;
public:
    Fixtures() {
        const auto candidate = fs::temp_directory_path() /
            (L"RoNFixes-additive-tests-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        verify(fs::create_directory(candidate), "Could not create fixture directory");
        root_ = candidate;
    }
    ~Fixtures() {
        std::error_code error;
        fs::remove_all(root_, error);
    }
    fs::path operator/(const wchar_t* name) const { return root_ / name; }
};
}

int main() try {
    const Fixtures files;
    const auto required = files / L"native-required.xml";
    fixture(required,"<ROOT format=\"2\"><INFO id=\"test.population\" name=\"Population\" description=\"Native requirement fixture\" version=\"1.0.0\" networkMode=\"1\"/>"
        "<NATIVE_FEATURES><FEATURE id=\"new_worlds_object_capacity\"/></NATIVE_FEATURES></ROOT>");
    const auto native = load_mod_metadata(required);
    verify(native.native_features == std::vector<std::string>{"new_worlds_object_capacity"},"Native prerequisite was lost");
    const std::array<std::string,1> accepted{"new_worlds_object_capacity"};
    require_native_features(native,accepted,true);
    rejects([&] { require_native_features(native,accepted,false); },"requires the effective native feature");
    rejects([&] { require_native_features(native,{},true); },"new_worlds_object_capacity");
    fixture(required,"<ROOT format=\"2\"><INFO id=\"test.population\" name=\"Population\" description=\"Native requirement fixture\" version=\"1.0.0\" networkMode=\"1\"/>"
        "<NATIVE_FEATURES><FEATURE id=\"duplicate\"/><FEATURE id=\"duplicate\"/></NATIVE_FEATURES></ROOT>");
    rejects([&] { load_mod_metadata(required); },"repeated native");
    fixture(required,"<ROOT format=\"2\"><INFO id=\"test.population\" name=\"Population\" description=\"Native requirement fixture\" version=\"1.0.0\" networkMode=\"0\"/>"
        "<NATIVE_FEATURES><FEATURE id=\"new_worlds_object_capacity\"/></NATIVE_FEATURES></ROOT>");
    rejects([&] { load_mod_metadata(required); },"networkMode=1");
    const auto generic_base = files / L"generic-base.xml";
    const auto generic_patch = files / L"generic-base.patch.xml";
    const std::string original =
        "<ROOT><ITEM name='a' value='vanilla'/><ITEM name='b'/><ITEM name='c'/>"
        "<LIST><ROW/><ROW/></LIST><REMOVE text='anything'/></ROOT>";
    fixture(generic_base, original);
    fixture(generic_patch,
        "<PATCH>"
        "<SET select=\"/ROOT/ITEM[@name='a']/@value\">patched</SET>"
        "<SET select=\"/ROOT/ITEM[@name='b']\" attribute=\"score\">10</SET>"
        "<SET select=\"/ROOT/ITEM[@name='b']\">leaf text</SET>"
        "<REPLACE select=\"/ROOT/ITEM[@name='c']\"><ITEM name=\"c\">changed</ITEM></REPLACE>"
        "<APPEND select=\"/ROOT\"><ITEM name=\"new\"/></APPEND>"
        "<REMOVE select=\"/ROOT/LIST/ROW[1]\"/>"
        "<SET select=\"/ROOT/LIST/ROW[2]\">other row</SET>"
        "<REMOVE select=\"/ROOT/REMOVE/@text\"/>"
        "</PATCH>");
    const auto generic_edits = load_generic_xml_patch(generic_base, generic_patch);
    verify(generic_edits.size() == 8 && generic_edits.front().base == L"vanilla" &&
        generic_edits.front().value == L"patched", "Explicit XML patch attributes");
    fixture(generic_patch, serialize_generic_xml_patch(generic_edits));
    const auto patched = apply_generic_xml_patch(generic_base, generic_patch);
    verify(patched.contains("value=\"patched\"") && patched.contains("score=\"10\">leaf text</ITEM>") &&
        patched.contains("<ITEM name=\"c\">changed</ITEM>") && patched.contains("<ITEM name=\"new\"/>") &&
        patched.contains("<REMOVE/>") && patched.contains("<LIST><ROW>other row</ROW></LIST>"),
        "Generic patch operations or original positional selectors");
    verify(read(generic_base) == original, "Generic patch overwrote original file");
    fixture(generic_patch, "<PATCH><APPEND select=\"/ROOT\"><ITEM name=\"collision\"/></APPEND>"
        "<SET select=\"/ROOT/ITEM[@name='a']/@name\">collision</SET></PATCH>");
    rejects([&] { apply_generic_xml_patch(generic_base, generic_patch); }, "duplicate a patched entry");

    fixture(generic_patch,
        "<PATCH><REMOVE select=\"/ROOT/LIST\"/><SET select=\"/ROOT/LIST/ROW[2]\">overlap</SET></PATCH>");
    rejects([&] { apply_generic_xml_patch(generic_base, generic_patch); }, "Overlapping");
    fixture(generic_patch, "<PATCH><REMOVE select=\"/ROOT/ITEM\"/></PATCH>");
    rejects([&] { apply_generic_xml_patch(generic_base, generic_patch); }, "exactly one");

    const auto legacy_info = files / L"legacy-info.xml";
    verify(!load_vanilla_mod_metadata(legacy_info), "Missing legacy manifest");
    fixture(legacy_info,
        "<ROOT><INFO name=\"Ältere Mod\" description=\"Handel &amp; Farmen\" version=\"1.0\"/><FILES/></ROOT>");
    const auto legacy_metadata = load_vanilla_mod_metadata(legacy_info);
    verify(legacy_metadata && legacy_metadata->id.empty() && legacy_metadata->name == L"Ältere Mod" &&
        legacy_metadata->version == L"1.0" && legacy_metadata->summary == L"Handel & Farmen" &&
        legacy_metadata->description.size() == 1 && legacy_metadata->description[0].text == L"Handel & Farmen",
        "Legacy description and metadata");
    fixture(legacy_info, "<ROOT><INFO name=\"Classic XML\" description=\" \"/></ROOT>");
    const auto legacy_without_description = load_vanilla_mod_metadata(legacy_info);
    verify(legacy_without_description && legacy_without_description->name == L"Classic XML" &&
        legacy_without_description->description.empty() && legacy_without_description->summary.empty(),
        "Legacy mod without description");

    const auto base = files / L"Vanilla Regeln.xml";
    fixture(base, "<?xml version=\"1.0\"?><ROOT>\n<!--keep--><CONSTANTS>"
                  "<COMMERCE_CAP entry0=\"70\" entry1=\"100\" entry2=\"150\"/>"
                  "<FARMS_PER_CITY_BASE value=\"5\"/><DUP value=\"1\"/><DUP value=\"2\"/>"
                  "</CONSTANTS><TECHBONUSES/><CATEGORIES id=\"a\"/><CATEGORIES id=\"b\"/></ROOT>");
    constexpr std::array patches_xml = {
        "<ROOT><CONSTANTS><COMMERCE_CAP entry0=\"80\"/></CONSTANTS></ROOT>",
        "<ROOT><CONSTANTS><FARMS_PER_CITY_BASE value=\"7\"/></CONSTANTS></ROOT>",
        "<ROOT><CONSTANTS><COMMERCE_CAP entry0=\"95\" entry1=\"115\"/></CONSTANTS></ROOT>",
        "<ROOT><CONSTANTS><FARMS_PER_CITY_BASE value=\"7\"/></CONSTANTS></ROOT>",
        "<ROOT><CONSTANTS><COMMERCE_CAP entry0=\"70\"/></CONSTANTS></ROOT>"};
    std::vector<RulePatch> patches;
    const auto patch_file = files / L"rules.patch.xml";
    for (std::size_t n = 0; n < patches_xml.size(); ++n) {
        fixture(patch_file, patches_xml[n]);
        patches.push_back(load_rule_patch(patch_file, L"Mod " + std::to_wstring(n + 1)));
    }
    const auto single = merge_rules(base, std::span<const RulePatch>(patches).first(1));
    verify(single.xml.find("entry0=\"80\" entry1=\"100\" entry2=\"150\"") != std::string::npos,
           "A partial array lost unchanged values");
    verify(single.xml.find("<!--keep-->") != std::string::npos && single.xml.find("<TECHBONUSES") != std::string::npos &&
           single.xml.find("id=\"a\"") < single.xml.find("id=\"b\""), "Unexpected changes to base structure");
    verify(single.xml.starts_with("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n"), "Incorrect encoding");

    const auto merged = merge_rules(base, patches);
    verify(merged.rows.size() == 3 && merged.rows[0].conflict && merged.rows[0].result == L"70" &&
           merged.rows[0].contributions.size() == 3 && merged.rows[0].contributions[2].patch_index == 4,
           "Explicit vanilla reset and contributor ordering");
    verify(!merged.rows[1].conflict && merged.rows[1].result == L"115", "Independent array entries collided");
    verify(!merged.rows[2].conflict && merged.rows[2].contributions.size() == 2, "Equal assignments collided");
    const RuleChoices choices{{{L"COMMERCE_CAP", L"entry0"}, L"80"}};
    verify(merge_rules(base, patches, choices).rows[0].result == L"80", "Explicit resolution was ignored");
    std::swap(patches.front(), patches.back());
    verify(merge_rules(base, patches).rows[0].result == L"80" &&
           merge_rules(base, patches, {{{L"COMMERCE_CAP", L"entry0"}, L"70"}}).rows[0].result == L"70",
           "Reordered result or explicit vanilla choice was ignored");
    verify(merged.xml == merge_rules(base, std::array{patches[4], patches[1], patches[2], patches[3], patches[0]}).xml,
           "Identical inputs did not produce identical XML");

    fixture(patch_file, "<ROOT><CONSTANTS><COMMERCE_CAP entry0=\"80\"/><COMMERCE_CAP entry1=\"120\"/></CONSTANTS></ROOT>");
    verify(load_rule_patch(patch_file, L"Split attributes").changes.size() == 2,
           "Distinct assignments to the same constant were rejected");
    fixture(patch_file, "<ROOT><CONSTANTS><DUP value=\"3\"/></CONSTANTS></ROOT>");
    rejects([&] { merge_rules(base, std::array{load_rule_patch(patch_file, L"Conflict")}); }, "ambiguous");
    fixture(patch_file, "<ROOT><CONSTANTS><COMMERCE_CAP bogus=\"1\"/></CONSTANTS></ROOT>");
    rejects([&] { merge_rules(base, std::array{load_rule_patch(patch_file, L"Unknown")}); }, "@bogus");
    fixture(patch_file, "<ROOT><CONSTANTS><FARMS_PER_CITY_BASE value=\"6\"/><FARMS_PER_CITY_BASE value=\"7\"/></CONSTANTS></ROOT>");
    rejects([&] { load_rule_patch(patch_file, L"Duplicate"); }, "duplicate");
    fixture(patch_file, "<ROOT><CONSTANTS><FARMS_PER_CITY_BASE value=\"6\"></CONSTANTS></ROOT>");
    rejects([&] { load_rule_patch(patch_file, L"Malformed"); }, "rules.patch.xml");
    fixture(patch_file, "<!DOCTYPE ROOT [<!ENTITY x 'text'>]><ROOT><CONSTANTS/></ROOT>");
    rejects([&] { load_rule_patch(patch_file, L"DTD"); }, "rules.patch.xml");

    const auto category_base = files / L"Category rules.xml";
    fixture(category_base, "<ROOT><CONSTANTS><COMMERCE_CAP entry0=\"70\"/></CONSTANTS>"
        "<CATEGORIES id=\"poplimits\" title=\"Population:\"><CATEGORY name=\"Normal\"><DATA>300</DATA></CATEGORY>"
        "<CATEGORY name=\"Large\"><DATA>500</DATA></CATEGORY></CATEGORIES>"
        "<CATEGORIES id=\"mapsizes\"><CATEGORY name=\"Normal\"><DATA>70</DATA></CATEGORY></CATEGORIES></ROOT>");
    fixture(patch_file, "<ROOT><CONSTANTS><COMMERCE_CAP entry0=\"90\"/></CONSTANTS>"
        "<CATEGORIES id=\"poplimits\"><CATEGORY name=\"Normal\"><DATA>9999</DATA></CATEGORY></CATEGORIES></ROOT>");
    const auto first_category_patch = load_rule_patch(patch_file, L"Population");
    fixture(patch_file, "<ROOT><CATEGORIES id=\"poplimits\"><CATEGORY name=\"Normal\"><DATA>800</DATA></CATEGORY>"
        "<CATEGORY name=\"Large\"><DATA>1000</DATA></CATEGORY></CATEGORIES></ROOT>");
    const auto second_category_patch = load_rule_patch(patch_file, L"Population choice");
    const auto category_patches = std::array{first_category_patch, second_category_patch};
    const auto merged_categories = merge_rules(category_base, category_patches);
    verify(merged_categories.rows.size() == 3 && merged_categories.rows[2].base == L"300" &&
           merged_categories.rows[2].result == L"800" && merged_categories.rows[2].conflict &&
           merged_categories.rows[2].contributions.size() == 2 &&
           merged_categories.xml.find("<DATA>70</DATA>") != std::string::npos &&
           merged_categories.xml.find("title=\"Population:\"") != std::string::npos &&
           merged_categories.xml.find("name=\"Normal\"") < merged_categories.xml.find("name=\"Large\""),
           "Category patches changed row identity or lost conflict choices");
    const RuleChoices category_choices{{{L"poplimits", L"Normal", true}, L"9999"}};
    const auto chosen_category = merge_rules(category_base, category_patches, category_choices);
    verify(chosen_category.xml.find("<DATA>9999</DATA>") != std::string::npos &&
           chosen_category.xml.find("<DATA>1000</DATA>") != std::string::npos &&
           chosen_category.xml.find("entry0=\"90\"") != std::string::npos,
           "Category and constant edits did not compose");
    fixture(patch_file, serialize_rule_patch(first_category_patch.changes));
    verify(merge_rules(category_base, std::array{load_rule_patch(patch_file, L"Round trip"), second_category_patch}).xml ==
           merged_categories.xml, "Serialized category changes did not survive reloading");
    fixture(patch_file, "<ROOT><CATEGORIES id=\"poplimits\"><CATEGORY name=\"Missing\"><DATA>800</DATA>"
        "</CATEGORY></CATEGORIES></ROOT>");
    rejects([&] { merge_rules(category_base, std::array{load_rule_patch(patch_file, L"Missing row")}); }, "is unknown");
    fixture(patch_file, "<ROOT><CATEGORIES id=\"poplimits\"><CATEGORY name=\"Normal\"><DATA>800</DATA>"
        "</CATEGORY><CATEGORY name=\"Normal\"><DATA>900</DATA></CATEGORY></CATEGORIES></ROOT>");
    rejects([&] { load_rule_patch(patch_file, L"Duplicate row"); }, "duplicate");

    const auto info = files / L"ronfixes-info.xml";
    fixture(info, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<ROOT format=\"2\"><INFO id=\"tester.rules\" networkMode=\"1\" name=\"Änderungen\" version=\"1.2.0\" description=\"Übersicht\"/>"
        "<DESCRIPTION><H>Regeln</H><P>A<BR/><B>Fett</B></P><UL><LI><I>Öl</I></LI></UL><P>" +
        std::string(4096, 'z') + "</P></DESCRIPTION></ROOT>");
    const auto metadata = load_mod_metadata(info);
    verify(metadata.name == L"Änderungen" && metadata.version == L"1.2.0" && metadata.summary == L"Übersicht",
           "Unicode metadata failed");
    bool heading = false, italic = false, bold = false, long_text = false;
    std::wstring plain;
    for (const auto& run : metadata.description) {
        heading |= run.heading && run.text.find(L"Regeln") != std::wstring::npos;
        italic |= run.italic && run.text.find(L"Öl") != std::wstring::npos;
        bold |= run.bold && run.text.find(L"Fett") != std::wstring::npos;
        long_text |= run.text.size() >= 4096;
        plain += run.text;
    }
    verify(heading && italic && bold && long_text && plain.find(L"A\nFett") != std::wstring::npos &&
           plain.find(L"\u2022 Öl") != std::wstring::npos, "Description formatting did not survive parsing");
    fixture(info, "<ROOT format=\"2\"><INFO id=\"tester.rules\" networkMode=\"1\" name=\"Demo\" description=\"Fallback\" version=\"1.0.0\"/>"
                  "<DESCRIPTION><INVALID/></DESCRIPTION></ROOT>");
    const auto fallback = load_mod_metadata(info);
    verify(fallback.description.size() == 1 && fallback.description[0].text == L"Fallback", "Missing summary fallback");

    const auto cache = files / L"cache/rules.xml";
    std::exception_ptr background_error;
    std::jthread writer([&] {
        try { write_immutable_content(cache, merged.xml); }
        catch (...) { background_error = std::current_exception(); }
    });
    write_immutable_content(cache, merged.xml);
    writer.join();
    if (background_error) std::rethrow_exception(background_error);
    rejects([&] { write_immutable_content(cache, single.xml); }, "immutable");
    verify(read(cache) == merged.xml, "Cache content changed");

    const auto mods = files / L"mods";
    rejects([&] { save_combination(mods, L"Broken", "bad xml"); }, "rules.xml");
    verify(!fs::exists(combination_path(mods, L"Broken")), "Incomplete combination was registered");
    rejects([&] { save_combination(mods, L"../bad", single.xml); }, "valid combination name");
    rejects([&] { combination_path(mods, std::wstring(60, L'€')); }, "179 UTF-8 bytes");
    const auto result = save_combination(mods, L"Farmen & Handel", single.xml);
    verify(read(result / L"Data/rules.xml") == single.xml, "Saved rules differ from the preview");
    const auto manifest = read(result / L"info.xml");
    verify(manifest.find("Farmen &amp; Handel") != std::string::npos &&
           manifest.find("size=\"" + std::to_string(single.xml.size()) + "\"") != std::string::npos,
           "Vanilla manifest is incomplete");
    rejects([&] { save_combination(mods, L"Farmen & Handel", merged.xml); }, "already exists");
    verify(read(result / L"Data/rules.xml") == single.xml, "Existing package was overwritten");
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
