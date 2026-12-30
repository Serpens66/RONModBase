#include "mods/virtual_rules.hpp"
#include "mods/solo_rules_session.hpp"
#include "mods/virtual_cache.hpp"
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace rf::mod_settings;

namespace {
void check(bool good, const char* message) {
    if (!good) throw std::runtime_error(message);
}

template<class Action>
void rejects(Action action, std::string_view reason = {}) {
    try { action(); }
    catch (const std::exception& e) {
        if (std::string_view(e.what()).contains(reason)) return;
        throw;
    }
    throw std::runtime_error("Expected virtual rules operation to fail");
}

void put(const fs::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    check(static_cast<bool>(out), "Cannot write pilot fixture");
}

std::string read(const fs::path& path) {
    const auto bytes = rf::read_file(path);
    return {bytes.begin(), bytes.end()};
}

struct Fixture {
    fs::path root = fs::current_path() / (L"pilot-" + std::to_wstring(GetCurrentProcessId()));
    Fixture() { check(fs::create_directory(root), "Cannot create isolated pilot fixture"); }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

constexpr char definition[] = R"xml(<SETTINGS format="1" id="pilot.population">
  <OPTION id="population" name="Population" type="integer" default="200" min="200" max="300" step="1"/>
  <BINDINGS>
    <XML option="population" file="Data/rules.xml" op="set" selector="/ROOT/CONSTANTS/POP_CAP/@entry7"/>
    <XML option="population" file="Data/rules.xml" op="set" selector="/ROOT/CATEGORIES/CATEGORY/DATA"/>
    <XML option="population" file="Data/rules.xml" op="set" selector="/ROOT/CATEGORIES/CATEGORY/@name"/>
  </BINDINGS>
</SETTINGS>)xml";

std::string rules(std::string_view tag) {
    return "<ROOT package=\"" + std::string(tag) + "\"><CONSTANTS><POP_CAP entry7=\"200 pop cap\"/>"
           "</CONSTANTS><CATEGORIES><CATEGORY name=\"200\"><DATA>200</DATA></CATEGORY></CATEGORIES></ROOT>";
}

void run() {
    SoloRulesSession session;
    int a_id{}, b_id{};
    session.begin_load(&a_id);
    check(!session.owns(&a_id), "Unarmed load reused a Solo selection");
    session.selected = &a_id;
    session.begin_load(&a_id);
    for (unsigned read = 0; read != 6; ++read)
        check(session.owns(&a_id) && !session.owns(&b_id), "Later game initialization lost the active rules");
    session.begin_load(&a_id);
    check(!session.owns(&a_id), "Repeated load reused the previous Solo decision");
    session.selected = &a_id;
    session.begin_load(&b_id);
    check(!session.active && !session.selected, "A different package inherited the selection");
    session.selected = &a_id;
    session.begin_load(&a_id);
    session.reset();
    check(!session.owns(&a_id) && !session.owns(nullptr), "Unload retained the virtual package");
    Fixture fixture;
    const auto game = fixture.root / "game";
    const auto cache = fixture.root / "cache";
    const auto presets = fixture.root / "presets";
    const auto a = game / "mods" / L"Mod \u00c4";
    const auto b = game / "mods" / "B";
    const auto source = a / "Data" / "rules.xml";
    for (const auto& package : {a, b}) {
        fs::create_directories(package / "Data");
        put(package / "info.xml", "<ROOT><INFO name=\"Pilot\" version=\"1\"/><FILES complete=\"1\"/></ROOT>");
        put(package / manifest_filename, definition);
        put(package / "Data" / "rules.xml", rules(package == a ? "A" : "B"));
    }
    const auto manifest = load_manifest(a / manifest_filename);
    const Values settings{{"population", "250"}}, alternate{{"population", "300"}};
    save_preset(manifest, presets, settings);
    const auto prepare = [&](const fs::path& package, const Values* preview = nullptr) {
        return prepare_virtual_rules(PilotMode::solo, game, package, presets, cache, preview);
    };
    const auto off = prepare_virtual_rules(PilotMode::off, {}, {}, {}, {});
    check(!off.matches(source) && !off.output, "Disabled pilot still selected a file");
    const auto observed = prepare_virtual_rules(PilotMode::observe, game, a, presets, cache);
    check(observed.matches(source) && !observed.output && !fs::exists(cache), "Observe created a replacement");
    const auto first = prepare(a), second = prepare(b), edited = prepare(a, &alternate);
    check(first.digest == observed.digest && first.digest != second.digest && first.digest != edited.digest &&
          first.output && second.output && edited.output, "Pilot lost source or settings identity");
    check(first.matches(source) && first.matches(L"mods/Mod \u00e4/DATA/rules.XML") &&
          !first.matches(second.source) && !second.matches(source) && !first.matches("Data/rules.xml") &&
          !first.matches("C:rules.xml") && !first.matches({}) && !first.matches(first.output->path),
          "Wrong package or competing XML matched");
    const auto bytes = read(first.output->path);
    check(bytes.contains("250 pop cap") && bytes.contains("name=\"250\"") && bytes.contains(">250</DATA>") &&
          read(second.output->path).contains("package=\"B\"") && read(edited.output->path).contains("300 pop cap") &&
          read(source) == rules("A") && prepare(a).digest == first.digest,
          "Preview changed source or saved values, or missed a bound field");
    const auto exported = deploy_configured_package(game, a, manifest, settings);
    check(read(exported / "Data/rules.xml") == bytes && !first.matches(exported / "Data/rules.xml"),
          "Virtual bytes differ from Configured or redirected the export");

    const auto time = fs::last_write_time(source);
    put(source, rules("C"));
    fs::last_write_time(source, time);
    rejects([&] { first.verify_source(); }, "source changed");
    const auto updated = prepare(a);
    check(updated.digest != first.digest && read(updated.output->path).contains("package=\"C\"") &&
          read(first.output->path) == bytes, "Same-size, same-time edit replaced a pinned generation");
    put(source, rules("A"));
    first.verify_source();

    put(a / manifest_filename, std::string(definition) + " ");
    rejects([&] { first.verify_source(); }, "source changed");
    put(a / manifest_filename, definition);
    first.verify_source();

    rejects([&] { prepare(game); }, "direct local mod");
    rejects([&] { prepare(a / "Data"); }, "direct local mod");
    rejects([&] { prepare("relative"); }, "direct local mod");
    for (const auto* asset : {"rules.patch.xml", "rules.xml.7", "rules.xml.16", "unitrules.xml"}) {
        const auto extra = a / "Data" / asset;
        put(extra, "<ROOT/>");
        rejects([&] { prepare(a); }, "alone");
        rejects([&] { first.verify_source(); }, "alone");
        fs::remove(extra);
    }
    fs::create_directory(a / "scenario");
    rejects([&] { prepare(a); }, "scenarios");
    fs::remove(a / "scenario");
    put(a / "ronfixes-info.xml", R"xml(<ROOT format="2"><INFO id="pilot.local" name="Local" description="Test" version="1.0.0" networkMode="0"/></ROOT>)xml");
    rejects([&] { first.verify_source(); }, "source changed");
    rejects([&] { prepare(a); }, "network-relevant");
    fs::remove(a / "ronfixes-info.xml");
    put(source, "<?xml-stylesheet type=\"text/xsl\" href=\"rules.xsl\"?>" + rules("A"));
    rejects([&] { prepare(a); }, "self-contained");
    put(source, "<ROOT>");
    rejects([&] { prepare(a); });
    fs::remove(source);
    rejects([&] { prepare(a); });
    put(source, rules("A"));
    check(prepare(a).digest == first.digest, "A failed attempt prevented recovery");

    // Only this test process sees these variables. Never touch the real user cache.
    const auto env = [](const wchar_t* key, const wchar_t* value) {
        check(SetEnvironmentVariableW(key, value) != 0, "Cannot configure pilot environment");
    };
    constexpr auto mode = L"RONMODBASE_VIRTUAL_XML";
    const auto profile = fixture.root / "RONModBase.ini";
    rf::Log log(fixture.root / "test.log");
    env(L"LOCALAPPDATA", fixture.root.c_str());
    env(L"RONMODBASE_VIRTUAL_PACKAGE", a.c_str());
    env(L"RONMODBASE_VIRTUAL_PRESET_DIR", presets.c_str());
    env(mode, L"invalid");
    rejects([] { pilot_mode(); });
    env(mode, L"observe");
    pilot_launch(game, profile, false, log);
    check(!pilot_editor(a) && !pilot_snapshot(game, profile).output, "Observe edited or replaced XML");
    env(mode, L"solo");
    pilot_launch(game, profile, false, log);
    check(pilot_editor(a) && !pilot_editor(b) && pilot_snapshot(game, profile).digest == first.digest,
          "Launcher and host disagree about the pilot selection");
    save_preset(manifest, presets, alternate);
    rejects([&] { pilot_snapshot(game, profile); }, "changed after launcher preview");
    check(pilot_snapshot(game, profile, &alternate).digest == edited.digest, "Explicit preview was rejected");
    pilot_launch(game, profile, false, log);
    check(pilot_snapshot(game, profile).digest == edited.digest, "Relaunch kept the previous settings");
    put(b / "Data" / "rules.xml", rules("A"));
    check(prepare(b).digest == edited.digest, "Identical packages should share immutable bytes");
    env(L"RONMODBASE_VIRTUAL_PACKAGE", b.c_str());
    rejects([&] { pilot_snapshot(game, profile); }, "changed after launcher preview");
    env(L"RONMODBASE_VIRTUAL_PACKAGE", L"missing");
    pilot_launch(game, profile, true, log);
    check(pilot_mode() == PilotMode::off && !pilot_editor(a) && !pilot_snapshot(game, profile).output,
          "Recovery tried to activate the broken package");
}
}

int wmain(int argc, wchar_t** argv) try {
    if (argc == 5 && std::wstring_view(argv[1]) == L"--export") {
        const auto manifest = load_manifest(fs::path(argv[3]) / manifest_filename);
        const auto path = deploy_configured_package(argv[2],argv[3],manifest,load_preset(manifest,argv[4]));
        std::cout << rf::utf8(path.wstring()) << '\n';
        return 0;
    }
    if (argc != 1) return 2;
    run();
    return 0;
} catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
