#include "mods/virtual_rules.hpp"
#include "mods/virtual_lobby.hpp"
#include <array>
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

// Exercise a fresh address space with only the launcher's inherited settings.
// No live game or Steam process is involved.
DWORD successor(const fs::path& game, const fs::path& profile) {
    const auto exe = rf::module_path();
    auto command = rf::quote_argument(exe) + L" --snapshot " + rf::quote_argument(game.wstring()) +
                   L" " + rf::quote_argument(profile.wstring());
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    check(CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
                         nullptr,nullptr,&startup,&process) != FALSE, "Cannot start snapshot child");
    const rf::Handle child(process.hProcess), thread(process.hThread);
    check(WaitForSingleObject(process.hProcess,30000) == WAIT_OBJECT_0, "Snapshot child did not exit");
    DWORD exit{};
    check(GetExitCodeProcess(process.hProcess,&exit) != FALSE, "Cannot read snapshot child result");
    return exit;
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
    const auto game = fixture.root / "steamapps/common/game";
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
    check(!off.matches(source) && off.files.empty(), "Disabled pilot still selected a file");
    const auto observed = prepare_virtual_rules(PilotMode::observe, game, a, presets, cache);
    check(observed.matches(source) && !observed.files.front().output && !fs::exists(cache), "Observe created a replacement");
    const auto first = prepare(a), second = prepare(b), edited = prepare(a, &alternate);
    check(first.digest == observed.digest && first.digest != second.digest && first.digest != edited.digest &&
          first.files.front().output && second.files.front().output && edited.files.front().output, "Pilot lost source or settings identity");
    check(first.matches(source) && first.matches(L"mods/Mod \u00e4/DATA/rules.XML") &&
          !first.matches(second.files.front().source) && !second.matches(source) && !first.matches("Data/rules.xml") &&
          !first.matches("C:rules.xml") && !first.matches({}) && !first.matches(first.files.front().output->path),
          "Wrong package or competing XML matched");
    const auto bytes = read(first.files.front().output->path);
    check(bytes.contains("250 pop cap") && bytes.contains("name=\"250\"") && bytes.contains(">250</DATA>") &&
          read(second.files.front().output->path).contains("package=\"B\"") && read(edited.files.front().output->path).contains("300 pop cap") &&
          read(source) == rules("A") && prepare(a).digest == first.digest,
          "Preview changed source or saved values, or missed a bound field");
    using rf::mods::ActivePackage;
    const auto plan = [](const VirtualRules& ruleset, const fs::path& root, std::string_view lang = "en") {
        const std::array active{ActivePackage{root,0}};
        return plan_virtual_lobby(std::span(&ruleset,1),active,lang);
    };
    const auto baseline = plan(first,a);
    check(baseline.blocked() && baseline.digest.size() == 64 &&
          baseline.digest == plan(first,a/"","de").digest && baseline.digest != plan(edited,a).digest &&
          !plan(first,b).blocked() && !plan(observed,a).blocked(),
          "Lobby plan lost effective value, fallback or selection");
    rejects([&] { baseline.bind("incomplete"); });
    rejects([&] { VirtualLobbyPlan{"invalid"}.bind(std::string(64,'a')); });
    auto incomplete = first;
    incomplete.files.front().output.reset();
    rejects([&] { plan(incomplete,a); }, "Missing pinned");
    auto with_local = std::string(definition);
    with_local.insert(with_local.find("<BINDINGS>"),
        R"(<OPTION id="display" name="Display" type="boolean" default="false" networkMode="0"/>)");
    put(b / manifest_filename,with_local);
    const Values local_on{{"population","250"},{"display","true"}};
    const Values local_off{{"population","250"},{"display","false"}};
    check(plan(prepare(b,&local_on),b).digest == plan(prepare(b,&local_off),b).digest,
          "Unbound local preference changed virtual multiplayer identity");
    put(b / manifest_filename,definition);
    const auto exported = deploy_configured_package(game, a, manifest, settings);
    check(read(exported / "Data/rules.xml") == bytes && !first.matches(exported / "Data/rules.xml"),
          "Virtual bytes differ from Configured or redirected the export");

    const auto time = fs::last_write_time(source);
    put(source, rules("C"));
    fs::last_write_time(source, time);
    rejects([&] { first.verify_source(); }, "source changed");
    rejects([&] { plan(first,a); }, "source changed");
    const auto updated = prepare(a);
    check(plan(updated,a).digest != baseline.digest, "Changed output reused its old plan");
    check(updated.digest != first.digest && read(updated.files.front().output->path).contains("package=\"C\"") &&
          read(first.files.front().output->path) == bytes, "Same-size, same-time edit replaced a pinned generation");
    put(source, rules("A"));
    first.verify_source();

    put(a / manifest_filename, std::string(definition) + " ");
    rejects([&] { first.verify_source(); }, "source changed");
    put(a / manifest_filename, definition);
    first.verify_source();

    rejects([&] { prepare(game); }, "direct local mod");
    rejects([&] { prepare(a / "Data"); }, "direct local mod");
    rejects([&] { prepare("relative"); }, "direct local mod");
    for (const auto* asset : {"rules.patch.xml", "unitrules.xml"}) {
        const auto extra = a / "Data" / asset;
        put(extra, "<ROOT/>");
        check(prepare(a).digest == first.digest, "An unrelated asset displaced a full XML winner");
        first.verify_source();
        fs::remove(extra);
    }
    for (const auto* suffix : {".7",".10",".12",".16"}) {
        auto extra = source;
        extra += suffix;
        put(extra, "<ROOT/>");
        rejects([&] { prepare(a); });
        rejects([&] { first.verify_source(); }, "source changed");
        put(extra, rules("language"));
        const auto localized = prepare(a);
        check(localized.files.size() == 2 && localized.find(extra) && localized.find(source) &&
              read(localized.find(extra)->output->path).contains("language") &&
              read(localized.find(source)->output->path) == bytes, "Wrong locale path");
        const auto language = std::string_view(suffix) == ".7" ? "de" :
            std::string_view(suffix) == ".10" ? "es" : std::string_view(suffix) == ".12" ? "fr" : "it";
        check(plan(localized,a,language).digest != plan(localized,a).digest,
              "Language winner missing from XML plan");
        fs::remove(extra);
        rejects([&] { localized.verify_source(); }, "source changed");
    }
    fs::create_directory(a / "scenario");
    check(prepare(a).digest == first.digest, "Unbound scenario changed XML");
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
    check(!pilot_editor(a) && !pilot_snapshot(game, profile).front().files.front().output, "Observe edited or replaced XML");
    env(mode, L"solo");
    pilot_launch(game, profile, false, log);
    check(pilot_editor(a) && !pilot_editor(b) && pilot_snapshot(game, profile).front().digest == first.digest,
          "Launcher and host disagree about the pilot selection");
    save_preset(manifest, presets, alternate);
    rejects([&] { pilot_snapshot(game, profile); }, "changed after launcher preview");
    check(pilot_snapshot(game, profile, &alternate, a).front().digest == edited.digest, "Explicit preview was rejected");
    pilot_launch(game, profile, false, log);
    check(pilot_snapshot(game, profile).front().digest == edited.digest, "Relaunch kept the previous settings");
    put(b / "Data" / "rules.xml", rules("A"));
    check(prepare(b).digest == edited.digest, "Identical packages should share immutable bytes");
    check(plan(prepare(b),b).digest == plan(edited,a).digest,
          "Installation path leaked into virtual multiplayer identity");
    env(L"RONMODBASE_VIRTUAL_PACKAGE", b.c_str());
    rejects([&] { pilot_snapshot(game, profile); }, "changed after launcher preview");
    constexpr auto packages = L"RONMODBASE_VIRTUAL_PACKAGE";
    env(packages,(a.native()+L";"+b.native()).c_str());
    rejects([&] { pilot_launch(game, profile, false, log); }, "Duplicate");
    const auto item = fixture.root / "steamapps/workshop/content/287450/9999999999";
    fs::create_directories(item / "Data");
    put(item / "info.xml", read(a / "info.xml"));
    auto other = std::string(definition);
    other.replace(other.find("pilot.population"),16,"workshop.population");
    put(item / manifest_filename, other);
    put(item / "Data/rules.xml", rules("Steam"));
    for (const auto* invalid : {"0","0001","xyz","18446744073709551616"})
        check(!virtual_package_root(game,item.parent_path()/invalid), "Invalid Workshop ID");
    env(packages,(a.native()+L";"+item.native()).c_str());
    pilot_launch(game, profile, false, log);
    env(packages,(item.native()+L";"+a.native()).c_str());
    const auto mixed = pilot_snapshot(game, profile);
    check(mixed.size() == 2 && pilot_editor(item) && pilot_editor(a), "Mixed selection failed");
    for (const auto& ruleset : mixed) {
        const auto steam = ruleset.package == item;
        check(ruleset.matches(source) != steam && ruleset.matches(item/"Data/rules.xml") == steam &&
              read(ruleset.files.front().output->path).contains(steam ? "200 pop cap" : "300 pop cap"),
              "Source priority or preset leaked between packages");
    }
    std::array order{ActivePackage{a,0},ActivePackage{item,9999999999ull}};
    const auto originalPlan = plan_virtual_lobby(mixed,order,"en");
    std::swap(order[0],order[1]);
    check(originalPlan.blocked() && originalPlan.digest != plan_virtual_lobby(mixed,order,"en").digest,
          "Native precedence lost from virtual XML plan");
    const std::array moved{ActivePackage{fixture.root/"other"/item.filename(),9999999999ull}};
    rejects([&] { plan_virtual_lobby(mixed,moved,"en"); }, "moved");
    const std::array duplicate{order[0],order[0]};
    rejects([&] { plan_virtual_lobby(mixed,duplicate,"en"); }, "Ambiguous");
    check(successor(game,profile) == 0, "Successor could not reopen both pinned packages");
    const auto steamValues = Values{{"population","275"}};
    const auto preview = pilot_snapshot(game,profile,&steamValues,item);
    for (const auto& ruleset : preview)
        check(read(ruleset.files.front().output->path).contains(
            ruleset.package == item ? "275 pop cap" : "300 pop cap"), "Preview leaked across packages");
    save_preset(load_manifest(item/manifest_filename),presets,steamValues);
    check(successor(game,profile) == 3, "Successor accepted edits after preview");
    pilot_launch(game,profile,false,log);
    check(successor(game,profile) == 0, "Successor ignored refreshed launch selection");
    fs::rename(item,item.parent_path()/"removed");
    rejects([&] { plan_virtual_lobby(mixed,order,"en"); });
    check(!plan_virtual_lobby(mixed,{},"en").blocked(), "Removed inactive package blocked ordinary lobby");
    for (const auto& ruleset : mixed)
        if (ruleset.package == item) rejects([&] { ruleset.verify_source(); });
        else ruleset.verify_source();
    rejects([&] { pilot_snapshot(game, profile); });
    env(packages, L"missing");
    pilot_launch(game, profile, true, log);
    check(pilot_mode() == PilotMode::off && !pilot_editor(a) && pilot_snapshot(game, profile).empty(),
          "Recovery tried to activate the broken package");
}
}

int wmain(int argc, wchar_t** argv) try {
    if (argc == 4 && std::wstring_view(argv[1]) == L"--snapshot") {
        try {
            const auto snapshot = pilot_snapshot(argv[2],argv[3]);
            return snapshot.size() == 2 ? 0 : 2;
        } catch (const std::exception& e) {
            if (std::string_view(e.what()).contains("changed after launcher preview")) return 3;
            throw;
        }
    }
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
