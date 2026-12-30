#include "fixes/additive_mods/generic_xml_patch.hpp"
#include "fixes/additive_mods/xml_combination.hpp"
#include "core/xml_temp.hpp"
#include "hooks/xml_path.hpp"
#include "mods/tooltip_bindings.hpp"
#include "mods/tooltip_xml.hpp"
#include <windows.h>
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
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
    fs::path root = fs::temp_directory_path() / (L"rbx-" + std::to_wstring(GetCurrentProcessId()) +
        L"-" + std::to_wstring(GetTickCount64()));
    Fixture() { check(fs::create_directory(root), "Cannot create XML combination fixture"); }
    ~Fixture() { std::error_code error; fs::remove_all(root, error); }
};

void verify_launcher_xml_cleanup(const fs::path& root) {
    const auto exe = rf::module_path();
    auto command = rf::quote_argument(exe) + L" --xml-temp-child";
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    check(CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW,
                         nullptr, nullptr, &startup, &process) != FALSE, "Cannot start XML cleanup test child");
    const rf::Handle child(process.hProcess), thread(process.hThread);
    struct FinishChild {
        HANDLE process;
        ~FinishChild() {
            if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) {
                TerminateProcess(process, 1);
                WaitForSingleObject(process, 5000);
            }
        }
    } finish{child.get()};

    const auto prefix = rf::xml_temp::prefix(child.get());
    check(!prefix.empty(), "Test child has no usable process identity");
    const auto owned = root / (prefix + L"0");
    const auto unexpected = root / (prefix + L"1");
    const auto foreign = root / (prefix + L"other");
    const auto old_pid = root / (L"RoNModBase-XML-" + std::to_wstring(process.dwProcessId) + L"-0000000000000000-0");
    write(owned / L"0.xml", "generated XML");
    write(owned / L".ronfixes-{01234567-89ab-cdef-0123-456789abcdef}.tmp", "interrupted stage");
    write(unexpected / L"0.xml", "retain the whole folder");
    write(unexpected / L"subfolder" / L"1.xml", "do not descend");
    write(foreign / L"0.xml", "unmatched suffix");
    write(old_pid / L"0.xml", "same PID, earlier creation time");
    check(!rf::xml_temp::cleanup_completed(child.get(), root) && fs::exists(owned / L"0.xml"),
          "Launcher must not clean XML for a live game");
    check(ResumeThread(thread.get()) != DWORD(-1) && WaitForSingleObject(child.get(), 5000) == WAIT_OBJECT_0,
          "XML cleanup test child did not exit");
    check(rf::xml_temp::cleanup_completed(child.get(), root) == 1 && !fs::exists(owned),
          "Only the exited game's generated XML and incomplete stage should be removed");
    check(fs::exists(old_pid / L"0.xml") && fs::exists(foreign / L"0.xml") &&
          fs::exists(unexpected / L"0.xml") && fs::exists(unexpected / L"subfolder" / L"1.xml"),
          "Cleanup must retain unrelated files and refuse subdirectories");
}

void verify_tooltip_migration(const fs::path& data, const fs::path& package) {
    namespace tooltips = rf::tooltip_xml;
    using tooltips::Kind;
    const auto mod_data = package / L"Data";
    check(fs::is_regular_file(package / L"info.xml"), "Additive package needs a dropdown manifest");
    const auto entries = [](const std::string& xml, std::string_view id) {
        const auto start = xml.find("<ENTRY name=\"" + std::string(id) + "\"");
        const auto end = xml.find("</ENTRY>", start);
        check(start != xml.npos && end != xml.npos, "Missing migrated help entry");
        return std::string_view(xml).substr(start, end - start);
    };
    for (const std::wstring_view suffix : {L"", L".7", L".10", L".12", L".16"}) {
        const auto prepare = [&](Kind kind) {
            const auto stock = tooltips::filename(kind, false, suffix);
            const auto sidecar = mod_data / tooltips::filename(kind, true, suffix);
            check(!fs::exists(mod_data / stock), "Full language file masks the additive migration");
            return tooltips::prepare(data / stock, fs::exists(sidecar) ? sidecar : fs::path{}, kind);
        };
        const auto help = prepare(Kind::help);
        for (const auto key : {"PYRAMIDS", "HANGINGGARDENS"}) {
            check(entries(help, key).contains("$NUMBER4"), "Migrated wonder lost its dynamic discount");
        }
        check(entries(help, "FORBIDDENCITY").contains("$NUMBER2"), "Missing dynamic Forbidden City income");
        check(entries(help, "PORCELAIN").contains("$NUMBER3"), "Missing dynamic Porcelain Tower market wealth");
        check(entries(help, "REDFORT").contains("$NUMBER3"), "Missing dynamic Red Fort hit points");
        check(entries(help, "TRIBE22").contains("$NUMBER7"), "Missing dynamic Dutch interest cap");
        check(entries(help, "TRIBE11").contains("$NUMBER8"), "Missing dynamic British fishing boats");
        check(entries(help, "TRIBE18").contains("$NUMBER1"), "Missing dynamic Iroquois health");
        check(entries(help, "TRIBE20").contains("$NUMBER8"), "Missing dynamic American upgrade discount");
        const auto localized_values = mod_data / (std::wstring(L"tooltip_values.xml") + std::wstring(suffix));
        const auto bindings = rf::tooltip_bindings::read(fs::is_regular_file(localized_values) ?
            localized_values : mod_data / L"tooltip_values.xml");
        const auto expect_rule = [&](std::wstring_view key, std::string_view entry_name, std::wstring_view rule,
                                     std::optional<std::size_t> index = std::nullopt) {
            const auto* slots = bindings.find(key);
            check(slots, "Migrated entry has no XML value binding");
            const auto found = std::ranges::find_if(slots->numbers, [&](const auto& number) {
                return number && number->rule == rule && number->entry == index;
            });
            check(found != slots->numbers.end(), "Migrated entry is missing its rule");
            const auto token = "$NUMBER" + std::to_string(found - slots->numbers.begin());
            check(entries(help, entry_name).contains(token), "Migrated language did not use its bound rule");
        };
        expect_rule(L"UNITS/THECEO", "THECEO", L"THECEO_UNIT_RANGE");
        expect_rule(L"UNITS/THECEO", "THECEO", L"THECEO_UNIT_LOS");
        const bool has_city_bindings = bindings.find(L"BUILDINGS/VILLAGE") != nullptr;
        if (has_city_bindings) {
            for (const std::wstring_view city : {L"VILLAGE", L"CITY", L"METROPOLIS"}) {
                const auto key = std::wstring(L"BUILDINGS/") + std::wstring(city);
                for (auto index : std::array<std::size_t, 4>{2, 3, 4, 5}) {
                    expect_rule(key, rf::utf8(city), L"CITY_GATHER", index);
                }
            }
            expect_rule(L"BUILDINGS/CITYBUILD", "CITYBUILD", L"CITY_BUILDINGS");
            expect_rule(L"BUILDINGS/METROPOLISBUILD", "METROPOLISBUILD", L"METRO_BUILDINGS");
            expect_rule(L"TRIBES/TRIBE18", "TRIBE18", L"IROQUOIS_FOOD");
            const auto america = bindings.find(L"TRIBES/TRIBE20");
            check(america && america->strings[9] &&
                  america->strings[9]->if_rule == L"AMERICANS_FREE_SCIENCE" &&
                  america->strings[9]->translations.size() == 5 && entries(help, "TRIBE20").contains("$STRING9"),
                  "Serp must render free science only when the rule is active");
        } else {
            expect_rule(L"UNITS/THESENATOR", "THESENATOR", L"THESENATOR_BUILD_ARMOR");
            expect_rule(L"UNITS/THEMONARCH", "THEMONARCH", L"THEMONARCH_CAV_ARMOR");
            expect_rule(L"UNITS/THEMONARCH", "THEMONARCH", L"THEMONARCH_CAV_ATTACK");
            expect_rule(L"TRIBES/TRIBE2", "TRIBE2", L"INCA_WEALTH_PER_MINER");
            expect_rule(L"UNITS/ALEXANDER", "ALEXANDER", L"ALEXANDER_ATTACK");
            expect_rule(L"UNITS/ALEXANDER", "ALEXANDER", L"ALEXANDER_HEAVY_INF_ATTACK");
            expect_rule(L"UNITS/ALEXANDER", "ALEXANDER", L"HERO_FORCED_MARCH_SPEED_BONUS_PERCENT");
            expect_rule(L"UNITS/ALEXANDER", "ALEXANDER", L"ALEXANDER_MAX_CRAFT_PERCENT");
            expect_rule(L"UNITS/NAPOLEON", "NAPOLEON", L"NAPOLEON_SIEGE_ATTACK");
            expect_rule(L"UNITS/NAPOLEON", "NAPOLEON", L"NAPOLEON_SIEGE_RANGE");
            expect_rule(L"UNITS/NAPOLEON", "NAPOLEON", L"HERO_FORCED_MARCH_SPEED_BONUS_PERCENT");
            expect_rule(L"UNITS/NAPOLEON", "NAPOLEON", L"NAPOLEON_MAX_CRAFT_PERCENT");
            expect_rule(L"UNITS/NAPOLEON", "NAPOLEON", L"NAPOLEON_SIEGE_SPEED");
            expect_rule(L"UNITS/NAPOLEON", "NAPOLEON", L"NAPOLEON_PACK");
            expect_rule(L"UNITS/MARINERIFLEMEN", "MARINERIFLEMEN", L"AMERICANS_MARINE_ENTRENCH_SECONDS");
        }
        expect_rule(L"TRIBES/TRIBE20", "TRIBE20", L"AMERICANS_BARRACKS_GATHER");
        expect_rule(L"TRIBES/TRIBE20CTW", "TRIBE20CTW", L"AMERICANS_BARRACKS_GATHER");

        const auto rules = prepare(Kind::rules_lookup);
        const auto category = rules.find("<CAT hash=\"3630095\"");
        const auto oil = rules.find("<STRING hash=\"500231088\" hash_i=\"505352868\"", category);
        const auto end = rules.find("</STRING>", oil);
        check(oil != rules.npos && end != rules.npos &&
            std::string_view(rules).substr(oil, end - oil).contains("$NUMBER0") &&
            std::string_view(rules).substr(oil, end - oil).contains("$NUMBER1"), "Missing stable Capitalism template");
        if (!has_city_bindings) {
            const auto garrison = rules.find("<STRING hash=\"173011261\" hash_i=\"177803927\"");
            const auto garrison_end = rules.find("</STRING>", garrison);
            check(garrison != rules.npos && garrison_end != rules.npos, "Missing CBP garrison template");
            const auto entry = std::string_view(rules).substr(garrison, garrison_end - garrison);
            check(entry.contains("$NUMBER0") && entry.contains("$NUMBER1") && !entry.contains("+2"),
                "CBP garrison template must use both native slots");
        }
    }
    for (const auto& file : fs::directory_iterator(mod_data)) {
        const auto name = file.path().filename().wstring();
        const auto marker = name.find(L".patch.xml");
        if (marker == name.npos || tooltips::classify(name)) continue;
        auto stock = name;
        stock.erase(marker, 6);
        check(!fs::exists(mod_data / stock), "Full XML file masks a generic migration patch");
        check(!apply_generic_xml_patch(data / stock, file.path()).empty(), "Empty generic migration result");
    }
    std::cout << rf::utf8(package.filename().wstring()) << ": five effective language variants prepared\n";
}

std::string rules(std::string_view cap, std::string_view farms) {
    return "<ROOT><CONSTANTS><!-- keep --><COMMERCE_CAP entry0=\"" + std::string(cap) +
        "\" entry1=\"100\"/><FARMS_PER_CITY_BASE value=\"" + std::string(farms) + "\"/></CONSTANTS></ROOT>";
}

void verify_game_data(const fs::path& game, const fs::path& source) {
    const auto combined = merge_xml_combination(game, std::array{source});
    check(combined.conflicts.empty() && combined.files.contains(L"Data/rules.xml") &&
        combined.files.contains(L"Data/unitrules.xml") && combined.files.contains(L"Data/techrules.xml"),
        "Ordinary game XML did not produce the expected gameplay files");
}

const XmlConflict& conflict_for(const XmlCombination& combination, const fs::path& file, bool whole_file) {
    const auto row = std::ranges::find_if(combination.conflicts, [&](const auto& conflict) {
        return conflict.file == file && conflict.whole_file == whole_file;
    });
    check(row != combination.conflicts.end(), "Expected an XML conflict for this path");
    return *row;
}

void verify_replacements(const fs::path& game, const fs::path& a, const fs::path& b, const fs::path& c) {
    const auto relative = fs::path(L"Data") / L"rules.xml";
    write(game / relative, rules("70", "5"));
    write(a / relative, rules("80", "5"));
    write(b / relative, "<ROOT><CONSTANTS><FARMS_PER_CITY_BASE value=\"7\"/></CONSTANTS></ROOT>");
    write(c / relative, rules("80", "5"));

    check(has_xml_combination_inputs(game, a) && !has_xml_combination_inputs(game, game / L"no-package"),
        "Incorrect XML eligibility");
    const auto preview = merge_xml_combination(game, std::array{a,c,b});
    const auto& row = conflict_for(preview, relative, true);
    check(preview.conflicts.size() == 1 && row.alternatives.size() == 3 &&
        row.alternatives[1].sources == std::vector<std::size_t>{0,1},
        "Identical replacements did not share a file alternative");
    check(preview.files.at(relative) == read(b / relative), "A missing entry was restored in a full replacement");

    const auto selected = merge_xml_combination(game, std::array{b,a,c}, {{row.key, row.alternatives[1].key}});
    check(selected.files.at(relative) == read(a / relative), "Explicit file choice was lost on reorder");

    write(c / relative, rules("70", "5"));
    check(merge_xml_combination(game, std::array{c}).files.at(relative) == read(c / relative),
        "An exact stock copy lost its role as a full replacement");

    const auto new_file = fs::path(L"Data") / L"new_fixes.xml";
    write(a / new_file, "<ROOT><VALUE>1</VALUE></ROOT>");
    write(b / new_file, "<ROOT><VALUE>2</VALUE></ROOT>");
    const auto added = merge_xml_combination(game, std::array{a,b});
    const auto& added_row = conflict_for(added, new_file, true);
    check(!added_row.has_original && added.files.at(new_file) == read(b / new_file),
        "New-file conflict did not preserve file alternatives");
    const auto without = merge_xml_combination(game, std::array{a,b},
        {{added_row.key, added_row.alternatives.front().key}});
    check(!without.files.contains(new_file), "Could not choose the absence of an added file");
}

void verify_rule_patches(const fs::path& game, const fs::path& a, const fs::path& b, const fs::path& c) {
    const auto relative = fs::path(L"Data") / L"rules.xml";
    const auto fragment = fs::path(L"Data") / L"rules.patch.xml";
    write(game / relative, rules("70", "5"));
    write(a / fragment, "<ROOT><CONSTANTS><COMMERCE_CAP entry0=\"80\"/></CONSTANTS></ROOT>");
    write(b / fragment, "<ROOT><CONSTANTS><COMMERCE_CAP entry0=\"90\"/>"
        "<FARMS_PER_CITY_BASE value=\"7\"/></CONSTANTS></ROOT>");
    write(c / fragment, "<ROOT><CONSTANTS><COMMERCE_CAP entry0=\"80\"/></CONSTANTS></ROOT>");
    const auto preview = merge_xml_combination(game, std::array{a,c,b});
    const auto& row = conflict_for(preview, relative, false);
    check(preview.conflicts.size() == 1 && row.field == L"COMMERCE_CAP/@entry0" &&
        row.alternatives[1].sources == std::vector<std::size_t>{0,1} &&
        row.alternatives[row.proposed].label == L"90", "Rule conflict lost values or owners");
    const auto chosen = merge_xml_combination(game, std::array{a,c,b}, {{row.key, row.alternatives[1].key}});
    check(!chosen.files.contains(relative) && chosen.files.at(fragment).contains("entry0=\"80\"") &&
        chosen.files.at(fragment).contains("value=\"7\""), "Rules stopped merging at field level");
}

void verify_text_patches(const fs::path& game, const fs::path& a, const fs::path& b, const fs::path& c) {
    const auto relative = fs::path(L"Data") / L"help.xml.7";
    const auto fragment = fs::path(L"Data") / L"help.patch.xml.7";
    const auto text = [](std::string_view entries) {
        return "<ROOT><BUILDINGS>" + std::string(entries) + "</BUILDINGS></ROOT>";
    };
    write(game / relative, text("<ENTRY name=\"COLOSSUS\"><STRING>Vanilla</STRING></ENTRY>"
        "<ENTRY name=\"PYRAMIDS\"><STRING>Original</STRING></ENTRY>"));
    write(a / fragment, text("<ENTRY name=\"COLOSSUS\"><STRING>Update A</STRING></ENTRY>"));
    write(b / fragment, text("<ENTRY name=\"COLOSSUS\"><STRING>Update B</STRING></ENTRY>"
        "<ENTRY name=\"NEW\"><STRING>$NUMBER7</STRING></ENTRY>"));
    const auto preview = merge_xml_combination(game, std::array{a,b});
    const auto& row = conflict_for(preview, relative, false);
    check(preview.conflicts.size() == 1 && row.alternatives[0].label.contains(L"Vanilla") &&
        row.alternatives[row.proposed].label.contains(L"Update B"), "Text conflict lost its base or proposals");
    const auto selected = merge_xml_combination(game, std::array{a,b}, {{row.key, row.alternatives[1].key}});
    check(!selected.files.contains(relative) && selected.files.at(fragment).contains("Update A") &&
        selected.files.at(fragment).contains("$NUMBER7") && !selected.files.at(fragment).contains("PYRAMIDS"),
        "A localized patch did not preserve independent entries in patch format");

    const auto saved = save_xml_combination(game / L"mods", L"Localized", selected);
    check(read(saved / fragment) == selected.files.at(fragment) &&
        read(saved / L"info.xml").contains("Data\\help.patch.xml.7"), "Localized patch was not installed or listed");

    write(c / relative, text("<ENTRY name=\"OTHER\"><STRING>Only full file</STRING></ENTRY>"));
    const auto mixed = merge_xml_combination(game, std::array{a,b,c});
    const auto& file = conflict_for(mixed, relative, true);
    check(mixed.files.at(relative) == read(c / relative) && !mixed.files.contains(fragment),
        "Last full replacement lost precedence over the patch set");
    const auto patch_option = std::ranges::find(file.alternatives, true, &XmlAlternative::patch_set);
    check(patch_option != file.alternatives.end() && patch_option->sources == std::vector<std::size_t>{0,1},
        "Patch set did not list its providers");
    const auto from_patch = merge_xml_combination(game, std::array{a,b,c},
        {{file.key, patch_option->key}, {row.key, row.alternatives[1].key}});
    check(!from_patch.files.contains(relative) && from_patch.files.at(fragment).contains("Update A"),
        "Explicit patch set selection did not preserve the text choices");

    write(c / fragment, text("<ENTRY name=\"OTHER\"><STRING>Unused patch</STRING></ENTRY>"));
    check(!merge_xml_combination(game, std::array{c}).files.contains(fragment),
        "Same-package patch overrode a full replacement");

    write(a / fragment, text("<ENTRY name=\"colossus\"><STRING>Silently unreachable</STRING></ENTRY>"));
    bool rejected = false;
    try {
        static_cast<void>(merge_xml_combination(game, std::array{a}));
    } catch (const ContentError& error) {
        rejected = std::string_view(error.what()).contains("must use uppercase");
    }
    check(rejected, "Combiner accepted a help key that Vanilla cannot resolve");

}

void verify_generic_patches(const fs::path& game, const fs::path& a, const fs::path& b) {
    const auto relative = fs::path(L"Data") / L"unitrules.xml";
    const auto fragment = fs::path(L"Data") / L"unitrules.patch.xml";
    write(game / relative, "<ROOT><UNIT name=\"Same name\" cost=\"1\" hp=\"10\"/></ROOT>");
    write(a / fragment, "<PATCH><SET select=\"/ROOT/UNIT/@cost\">2</SET></PATCH>");
    write(b / fragment, "<PATCH><SET select=\"/ROOT/UNIT[@name='Same name']/@cost\">3</SET>"
        "<SET select=\"/ROOT/UNIT/@hp\">20</SET></PATCH>");
    const auto preview = merge_xml_combination(game, std::array{a,b});
    const auto& row = conflict_for(preview, relative, false);
    check(preview.conflicts.size() == 1 && row.alternatives[0].label == L"1" &&
        row.alternatives[row.proposed].label == L"3", "Generic selectors for one field did not conflict");
    const auto explicit_choice = merge_xml_combination(game, std::array{a,b}, {{row.key, row.alternatives[1].key}});
    const auto saved = save_xml_combination(game / L"mods", L"Generic", explicit_choice);
    const auto generated = apply_generic_xml_patch(game / relative, saved / fragment);
    check(generated.contains("cost=\"2\"") && generated.contains("hp=\"20\""),
        "Generic patch output lost the chosen or disjoint edit");

    write(a / fragment, "<PATCH><SET select=\"/ROOT/UNIT/@name\">Collision</SET></PATCH>");
    write(b / fragment, "<PATCH><APPEND select=\"/ROOT\"><UNIT name=\"Collision\"/></APPEND></PATCH>");
    bool collision_reported = false;
    try {
        static_cast<void>(merge_xml_combination(game, std::array{a,b}));
    } catch (const ContentError& error) {
        collision_reported = std::string_view(error.what()).contains("duplicate a patched entry");
    }
    check(collision_reported, "Combiner produced a patch with duplicate entry identities");
    write(a / fragment, "<PATCH><SET select=\"/ROOT/UNIT/@cost\">2</SET></PATCH>");
    write(b / fragment, "<PATCH><SET select=\"/ROOT/UNIT/@hp\">20</SET></PATCH>");

    const auto nested = fs::path(L"scenario") / L"tutorial7" / L"languages.xml.7";
    const auto nested_patch = fs::path(L"scenario") / L"tutorial7" / L"languages.patch.xml.7";
    write(game / nested, "<ROOT><ITEM name=\"base\" flag=\"1\"/><OTHER flag=\"2\"/></ROOT>");
    write(a / nested_patch, "<PATCH><REMOVE select=\"/ROOT/ITEM\"/></PATCH>");
    write(b / nested_patch, "<PATCH><SET select=\"/ROOT/ITEM/@flag\">5</SET>"
        "<SET select=\"/ROOT/OTHER/@flag\">7</SET></PATCH>");
    write(a / L"info.xml", "<ROOT><INFO name=\"Metadata only\"/></ROOT>");
    const auto nested_preview = merge_xml_combination(game, std::array{a,b});
    const auto& nested_row = conflict_for(nested_preview, nested, false);
    check(nested_row.alternatives.size() == 3 && !nested_preview.files.contains(L"info.xml"),
        "Hierarchical overlap was not a conflict or metadata entered the combination");
    const auto remove = merge_xml_combination(game, std::array{a,b},
        {{nested_row.key, nested_row.alternatives[1].key}});
    const auto nested_saved = save_xml_combination(game / L"mods", L"Nested", remove);
    const auto nested_result = apply_generic_xml_patch(game / nested, nested_saved / nested_patch);
    check(!nested_result.contains("<ITEM") && nested_result.contains("flag=\"7\"") &&
        read(nested_saved / L"info.xml").contains("scenario\\tutorial7\\languages.patch.xml.7"),
        "A localized nested patch lost its path or a disjoint contribution");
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
    rf::XmlProviderFrames frames;
    int target{};
    frames.claim(42, &target);
    frames.claim(39, &target);
    check(!frames.consume(40, &target) && frames.consume(39, &target) &&
          !frames.consume(39, &target) && frames.consume(42, &target),
          "Nested provider lost priority or leaked into another XML load");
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

    const auto texture = root / L"world-test.tga";
    const auto missing = root / L"missing-world-test.tga";
    const auto texture_key = L"./terrain art/tilesets/dirty/world-test.tga";
    std::array assets{pair[0], RONModBaseXmlPathClaimV1{texture_key, missing.c_str(), nullptr}};
    check(dispatch.claim("world", assets, nullptr, reserve, true) == RONMODBASE_HOOK_GROUP_REFUSED &&
        dispatch.resolve(pair[0].logical_path, L"stock").empty() && reserves == 1,
        "A missing texture must leave even valid XML siblings untouched");
    write(texture, "fixture texture bytes");
    assets[1].source_path = texture.c_str();
    check(dispatch.claim("world", assets, nullptr, reserve) == RONMODBASE_HOOK_GROUP_REFUSED && reserves == 1,
        "The existing XML-only API accepted a texture claim");
    check(dispatch.claim("world", assets, nullptr, reserve, true) == RONMODBASE_HOOK_GROUP_OK && reserves == 2,
        "The complete atomic map asset group was refused");
    const auto asset = dispatch.resolve_texture(L".\\Terrain Art\\Tilesets\\Dirty\\", L"WORLD-TEST.TGA");
    check(asset && std::wstring_view(asset) == texture.wstring() &&
          !dispatch.resolve_texture(L"terrain art/tilesets/snowy/", L"world-test.tga") &&
          !dispatch.resolve_texture(L"terrain art/tilesets/dirty/", L"../world-test.tga"),
          "Terrain claims must match the native directory and filename together");
    check(dispatch.fingerprint("world").find("tileset-texture:terrain art/tilesets/dirty/world-test.tga=" +
          rf::file_sha256(texture)) != std::string::npos, "Texture bytes must be bound to the multiplayer claim");
    const RONModBaseXmlPathClaimV1 duplicate{L"terrain art/tilesets/dirty/world-test.tga", texture.c_str(), nullptr};
    check(dispatch.claim("later", std::span(&duplicate, 1), &conflict, reserve, true) == RONMODBASE_HOOK_GROUP_CONFLICT &&
          std::string_view(conflict.owner) == "world" && reserves == 2, "Equivalent texture paths were claimed twice");

    const auto copy = root / L"separate-package" / L"matching.tga";
    const auto distinct = root / L"separate-package" / L"different.tga";
    const auto unused_xml = root / L"separate-package" / L"not-needed.xml";
    write(copy, "fixture texture bytes");
    write(distinct, "different fixture texture bytes");
    const RONModBaseXmlPathClaimV1 shared_default{core.logical_path, unused_xml.c_str(), digest.c_str()};
    const RONModBaseXmlPathClaimV1 additional{L"mapstyles/next-map.xml", source.c_str(), digest.c_str()};
    std::array shared{additional, shared_default, RONModBaseXmlPathClaimV1{texture_key, distinct.c_str(), nullptr}};
    constexpr auto reuse = rf::XmlPathDispatch::ExistingRoute::same_content;
    check(dispatch.claim("world-addon", shared, &conflict, reserve, true, reuse) == RONMODBASE_HOOK_GROUP_CONFLICT &&
        conflict.candidate_index == 2 && std::string_view(conflict.owner) == "world" && reserves == 2 &&
        dispatch.resolve(additional.logical_path, L"stock").empty(),
        "Different texture contents must reject all new paths and report the existing owner");
    shared[2].source_path = copy.c_str();
    check(dispatch.claim("world-addon", shared, &conflict, reserve, true, reuse) == RONMODBASE_HOOK_GROUP_OK &&
        reserves == 3 && dispatch.resolve(additional.logical_path, L"stock") == source.wstring() &&
        dispatch.resolve(core.logical_path, L"stock") == source.wstring() &&
        std::wstring_view(dispatch.resolve_texture(L"terrain art/tilesets/dirty/", L"world-test.tga")) == texture.wstring(),
        "Equivalent content must reuse the pinned XML and texture while accepting the additional path");
    check(dispatch.fingerprint("world-addon") == "xml-route:mapstyles/next-map.xml=" + digest + "\n" &&
        dispatch.fingerprint("first") == "xml-route:./mapstyles/default.xml=" + digest + "\n" &&
        dispatch.fingerprint("world").find("tileset-texture:terrain art/tilesets/dirty/world-test.tga=") != std::string::npos,
        "Only the original owner contributes the reused paths to the fingerprint");
}

}

int wmain(int argc, wchar_t** argv) try {
    if (argc == 2 && std::wstring_view(argv[1]) == L"--xml-temp-child") return 0;
    if (argc == 4 && std::wstring_view(argv[1]) == L"--tooltip-migration") {
        verify_tooltip_migration(argv[2], argv[3]);
        return 0;
    }
    if (argc == 4 && std::wstring_view(argv[1]) == L"--rules-fragment") {
        const auto patch = load_rule_patch(argv[3], L"source fragment");
        const auto result = merge_rules(argv[2], std::span{&patch, 1});
        check(result.rows.size() == patch.changes.size(), "Fragment lost a rule field");
        for (const auto& change : patch.changes) {
            const auto row = std::ranges::find(result.rows, change.field, &RuleRow::field);
            check(row != result.rows.end() && row->result == change.value && !row->conflict,
                  "Fragment did not resolve to its requested rule value");
        }
        std::cout << "PASS: " << result.rows.size() << " rule fields resolved against the supplied base\n";
        return 0;
    }
    if (argc == 3) {
        verify_game_data(argv[1], argv[2]);
        return 0;
    }
    const Fixture fixture;
    verify_launcher_xml_cleanup(fixture.root);
    for (const auto* category : {L"full", L"rules", L"text", L"generic"}) {
        const auto group = fixture.root / category;
        const auto game = group / L"game";
        const auto a = group / L"a";
        const auto b = group / L"b";
        const auto c = group / L"c";
        if (std::wstring_view(category) == L"full") verify_replacements(game, a, b, c);
        if (std::wstring_view(category) == L"rules") verify_rule_patches(game, a, b, c);
        if (std::wstring_view(category) == L"text") verify_text_patches(game, a, b, c);
        if (std::wstring_view(category) == L"generic") verify_generic_patches(game, a, b);
    }

    verify_xml_path_resolution();
    verify_xml_path_claims(fixture.root);

    const auto overlay_base = fixture.root / L"overlay-base.xml";
    const auto overlay_patch = fixture.root / L"overlay-patch.xml";
    write(overlay_base, "<ROOT><VALUE>1</VALUE><KEEP>A</KEEP></ROOT>");
    write(overlay_patch, "<PATCH><SET select=\"/ROOT/VALUE\">2</SET></PATCH>");
    fs::path overlay_directory;
    {
        rf::XmlOverlayFiles overlays;
        bool reused{};
        const auto first = overlays.prepare_generic(overlay_base, overlay_patch, reused);
        overlay_directory = first.parent_path();
        check(!reused && read(first).contains("<VALUE>2</VALUE>"), "Initial XML revision was not prepared");
        check(overlays.prepare_generic(overlay_base, overlay_patch, reused) == first && reused,
              "Identical XML inputs did not reuse the prepared file");
        const auto base_time = fs::last_write_time(overlay_base);
        write(overlay_base, "<ROOT><VALUE>1</VALUE><KEEP>B</KEEP></ROOT>");
        fs::last_write_time(overlay_base, base_time);
        const auto changed_base = overlays.prepare_generic(overlay_base, overlay_patch, reused);
        check(!reused && changed_base != first && read(changed_base).contains("<KEEP>B</KEEP>"),
              "Equal-sized base edit with preserved timestamp reused an old result");
        const auto patch_time = fs::last_write_time(overlay_patch);
        write(overlay_patch, "<PATCH><SET select=\"/ROOT/VALUE\">3</SET></PATCH>");
        fs::last_write_time(overlay_patch, patch_time);
        const auto changed_patch = overlays.prepare_generic(overlay_base, overlay_patch, reused);
        check(!reused && changed_patch != changed_base && read(changed_patch).contains("<VALUE>3</VALUE>") &&
              read(first).contains("<VALUE>2</VALUE>"), "Patch edit mutated or reused an older result");
    }
    check(!fs::exists(overlay_directory), "Temporary overlay directory survived cleanup");

    const auto assets = fixture.root / L"assets";
    const auto stock = assets / L"game";
    const auto first = assets / L"first";
    const auto second = assets / L"second";
    const auto art = fs::path(L"art/transport.bh3");
    const auto descriptor = "<ASSETS><FILE path=\"art/transport.bh3\"/></ASSETS>";
    const std::string first_bytes{"mode\0l", 6};
    write(first / combination_asset_manifest, descriptor);
    write(second / combination_asset_manifest, descriptor);
    write(first / art, first_bytes);
    write(second / art, "replacement");
    write(first / L"art/undeclared.tga", "keep this only in the source package");
    check(has_xml_combination_inputs(stock, first), "Declared assets are not selectable");
    const auto merged = merge_xml_combination(stock, std::array{first, second});
    check(merged.files.size() == 1 && merged.files.at(art) == "replacement" && merged.conflicts.size() == 1,
          "Asset choices did not follow load order or included undeclared files");
    const auto& row = merged.conflicts.front();
    const auto selected = merge_xml_combination(stock, std::array{first, second},
        {{row.key, row.alternatives.at(1).key}});
    const auto saved = save_xml_combination(assets / L"mods", L"transport", selected);
    check(read(saved / art) == first_bytes && read(saved / L"info.xml").contains("art\\transport.bh3"),
          "Saved asset or native package manifest differs");
    const auto guarded = assets / L"guarded";
    write(guarded / combination_asset_manifest,descriptor);
    write(guarded / art,first_bytes);
    write(guarded / L"ronfixes-info.xml","<ROOT format=\"2\"><INFO id=\"test.guard\" name=\"Guard\" description=\"Native requirement fixture\" version=\"1.0.0\" networkMode=\"1\"/>"
        "<NATIVE_FEATURES><FEATURE id=\"new_worlds_object_capacity\"/></NATIVE_FEATURES></ROOT>");
    const auto with_guard = merge_xml_combination(stock,std::array{guarded,second});
    check(with_guard.native_features == std::vector<std::string>{"new_worlds_object_capacity"},"Combination lost a source requirement");
    const auto guarded_output = save_xml_combination(assets / L"mods",L"guarded",with_guard);
    check(load_mod_metadata(guarded_output / L"ronfixes-info.xml").native_features == with_guard.native_features &&
        merge_xml_combination(stock,std::array{guarded_output}).native_features == with_guard.native_features,
        "Materialized/recombined complete packages must retain native prerequisites");
    const auto combined_again = merge_xml_combination(stock, std::array{saved});
    check(combined_again.files == selected.files, "Saved asset declaration could not be combined again");
    check(!valid_combination_asset_path(L"art/../outside.tga") &&
          !valid_combination_asset_path(L"Data/rules.tga") &&
          !valid_combination_asset_path(L"art/tool.exe"), "Non-asset path accepted");
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
