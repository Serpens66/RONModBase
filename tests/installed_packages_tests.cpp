#include "mods/installed_packages.hpp"
#include "game/ee2024/build.hpp"
#include "mods/lobby_fingerprint.hpp"
#include "mods/session_snapshot.hpp"
#include "fixes/multiplayer_fingerprint/native_lobby.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <windows.h>

namespace {
namespace fs = std::filesystem;
using namespace rf::mods;

void check(bool result, std::string_view message) {
    if (!result) throw std::runtime_error(std::string(message));
}

template<class Action>
void rejects(Action action, std::string_view expected) {
    try { action(); }
    catch (const std::exception& error) {
        check(std::string_view(error.what()).contains(expected), error.what());
        return;
    }
    throw std::runtime_error("Expected rejection: " + std::string(expected));
}

void write(const fs::path& file, std::string_view contents) {
    fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out << contents;
    out.close();
    check(bool(out), "Could not write fixture");
}

void manifest(const fs::path& package, std::string_view id, char mode, std::string_view dependency = {}) {
    write(package / L"ronfixes-info.xml", "<ROOT format=\"2\"><INFO id=\"" + std::string(id) +
        "\" name=\"Test\" description=\"Testing\" version=\"1.0.0\" networkMode=\"" + mode +
        "\"/>" + std::string(dependency) + "</ROOT>");
}

struct Workspace {
    const fs::path base = fs::temp_directory_path();
    const fs::path directory = base / (L"ronfixes-installed-packages-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    Workspace() { check(fs::create_directory(directory), "Could not create fixture directory"); }
    ~Workspace() {
        std::error_code error;
        const auto absolute = fs::weakly_canonical(directory, error);
        if (error || absolute.filename() != directory.filename()) return;
        const auto expected = fs::weakly_canonical(base, error);
        if (!error && absolute.parent_path() == expected) fs::remove_all(absolute, error);
    }
};

template<class T>
void native_field(void* object, std::size_t offset, const T& value) {
    std::memcpy(static_cast<std::uint8_t*>(object) + offset, &value, sizeof(value));
}

void verify_gameplay_installation(const fs::path& directory) {
    const auto alpha = directory / L"alpha.dll";
    const auto beta = directory / L"beta.dll";
    write(alpha, "fixture alpha");
    write(beta, "fixture beta");
    std::array plugins{NativeGameplayPlugin{"native-b", "2.0.0", beta, "load-order:0"},
                       NativeGameplayPlugin{"native-a", "1.2.3", alpha, "load-order:1"}};
    std::vector<NativeGameplayDigest> details;
    const auto first = gameplay_installation_fingerprint("required-fixture", plugins, &details);
    auto standalone = plugins;
    standalone[0].id = "object_mask_damage";
    standalone[1].id = "local_ui";
    standalone[1].configuration = "network_child\nnetwork_child\nsetting:debug=1\n";
    const auto baseline = gameplay_installation_fingerprint("required-fixture", standalone);
    check(effective_native_features(standalone) == std::vector<std::string>{"network_child"},
          "Inactive direct fixes and local owners of required features cannot satisfy prerequisites");
    standalone[0].active_required_id = true;
    check(effective_native_features(standalone) == std::vector<std::string>{"network_child", "object_mask_damage"} &&
          gameplay_installation_fingerprint("required-fixture", standalone) == baseline,
          "Admit active required plugin IDs without changing the existing fingerprint");
    // Golden digest from the existing lobby v2 wire material.
    check(first == "d7b9dcdfd0f6553d847d205b84a0699978db3cc1551ca45c0949ca3ab925b15a" &&
          details.size() == 2 && details.front().id == "native-a" &&
          details.front().contract_sha256 == "1b0360652885db7047ccdf7ea3f77d2d49193c10b53d1726929404a5d30599f1",
          "Replay inventory changed the existing lobby digest or diagnostic contract");
    std::ranges::reverse(plugins);
    const auto relocated = directory / L"other-library" / L"beta.dll";
    write(relocated, "fixture beta");
    plugins[1].path = relocated;
    check(gameplay_installation_fingerprint("required-fixture", plugins) == first,
          "Discovery order or an absolute install path entered the gameplay fingerprint");
    auto revised = plugins;
    for (auto& plugin : revised) plugin.configuration += "engine:simulation_sdk=2\n";
    const auto revision_two = gameplay_installation_fingerprint("required-fixture", revised);
    check(revision_two != first &&
          gameplay_installation_fingerprint("required-fixture", revised) == revision_two,
          "The same DLLs and features must distinguish missing SDK revision from stable revision two");
    const auto revision_two_effective = effective_gameplay_fingerprint({revision_two, "supplement", {}}, "registrations", "active");
    check(revision_two_effective != effective_gameplay_fingerprint({first, "supplement", {}}, "registrations", "active"),
          "The SDK implementation revision must reach the shared multiplayer/replay effective fingerprint");
    for (auto& plugin : revised) {
        constexpr std::string_view marker = "engine:simulation_sdk=2\n";
        plugin.configuration.replace(plugin.configuration.find(marker), marker.size(), "engine:simulation_sdk=3\n");
    }
    check(gameplay_installation_fingerprint("required-fixture", revised) != revision_two,
          "Another SDK implementation revision must not match with identical consumer DLLs and features");
    std::swap(plugins[0].configuration, plugins[1].configuration);
    check(gameplay_installation_fingerprint("required-fixture", plugins) != first,
          "Changing the effective plugin order did not change the gameplay fingerprint");
    std::swap(plugins[0].configuration, plugins[1].configuration);
    write(relocated, "changed build");
    check(gameplay_installation_fingerprint("required-fixture", plugins) != first,
          "A replaced gameplay DLL kept the same installation fingerprint");
    check(effective_gameplay_fingerprint({first, "supplement", {}}, "registrations", "active") == "8d1d65cd34250e59d11d32ae3c492ea5f574bdc1dcb1528223295cd5ef1c82f8",
          "Replay inventory changed the existing effective lobby digest");
}

void verify_replay_packages(const fs::path& game) {
    using namespace rf::multiplayer_fingerprint;
    constexpr unsigned registry_rva = 0xad6760;
    struct String {
        const wchar_t* text;
        const void* narrow{};
        std::uint32_t length;
        std::uint32_t capacity{};
    };
    struct Link {
        const Link* next;
        const Link* prev;
        const void* package;
    };
    const auto as_address = [](const void* ptr) { return reinterpret_cast<std::uint32_t>(ptr); };
    const auto native_string = [](std::wstring_view value) {
        return String{value.data(), nullptr, static_cast<std::uint32_t>(value.size()), 0};
    };
    const auto files = native_string(L"info.xml");
    const auto workshop = (game / L"workshop" / L"current" / L"345").native();
    const auto other = (game / L"workshop" / L"other" / L"456").native();
    const auto local_game = game / L"mods" / L"World Pack";
    const auto local_scenario = game / L"mods" / L"Scenario Pack";
    std::array<std::array<std::uint8_t, 0x154>, 4> packages{};
    const auto prepare = [&](int index, std::wstring_view directory, std::uint32_t storage, std::uint64_t id, bool dropdown) {
        auto& package = packages[index];
        native_field(package.data(), 8, id);
        native_field(package.data(), 0x124, native_string(directory));
        native_field(package.data(), 0x140, storage);
        native_field(package.data(), 0x150, std::uint8_t{1});
        if (dropdown) {
            native_field(package.data(), 0x10, &files);
            native_field(package.data(), 0x18, std::uint32_t{1});
            native_field(package.data(), 0x1c, std::uint32_t{1});
        }
    };
    prepare(0, L"World Pack", 7, 345, true);
    prepare(1, workshop, 0, 345, false);
    prepare(2, L"Scenario Pack", 7, 0, false);
    prepare(3, other, 0, 456, true);
    std::array<Link, 5> links{};
    for (std::size_t index = 0; index < links.size(); ++index) {
        links[index].next = &links[(index + 1) % links.size()];
        links[index].prev = &links[(index + links.size() - 1) % links.size()];
        if (index) links[index].package = packages[index - 1].data();
    }
    std::vector<std::uint8_t> image(registry_rva + 8);
    native_field(image.data(), 0x6c566c, &_wcsnicoll);
    native_field(image.data(), registry_rva, &links.front());
    native_field(image.data(), registry_rva + 4, std::uint32_t{4});
    const auto base = as_address(image.data());
    const std::array declarations{DeclaredPackage{"world", local_game}, DeclaredPackage{"workshop", workshop}};
    const auto lobby = project_packages(base, game, declarations, 456, 345, false);
    check(lobby.active == std::vector<ActivePackage>{{workshop, 345}, {local_scenario, 0}, {other, 456}} &&
          lobby.active_registrations.front() == as_address(packages[1].data()) &&
          lobby.registration.find("world\tdropdown-available") != std::string::npos,
          "The shared native registry reader changed live lobby projection or precedence");

    rf::replay_header::Selection selection;
    selection.game = {rf::replay_header::PackageSelection::local_id, L"world pack"};
    selection.scenario = {345, L"C:\\Old Library\\Recorded Folder"};
    const auto chosen = resolve_replay_packages(base, game, selection, false);
    check(chosen.game == ActivePackage{local_game, 0} && chosen.scenario == ActivePackage{workshop, 345},
          "Replay selection used a recorded Workshop directory or confused a local mod's Workshop number");
    check(packages[0][0x151] == 0 && packages[3][0x151] == 0,
          "Replay selection activated an installed package during lookup");
    auto historical = selection;
    historical.game.directory = L"mods\\NoLongerInstalled";
    historical.scenario.directory = L"C:\\Missing Historical Library";
    const auto legacy_content = project_load_packages(base,game,historical,true,false);
    check(legacy_content == project_packages(base,game,{},0,0,false),
        "v15 must retain current active content and ignore missing historical saved mod names");
    rejects([&] { project_load_packages(base,game,historical,false,false); },"missing");
    write(local_game / L"Data/rules.xml","ordinary content");
    write(fs::path(workshop) / L"Data/rules.xml","ordinary overlay");
    write(local_scenario / L"Data/rules.xml","ordinary scenario");
    const auto unrelated = game / L"mods/installed-inactive-prerequisite";
    write(unrelated / L"ronfixes-info.xml","<ROOT format=\"2\"><INFO id=\"test.unselected\" name=\"Unselected\" description=\"Native requirement fixture\" version=\"1.0.0\" networkMode=\"1\"/>"
        "<NATIVE_FEATURES><FEATURE id=\"new_worlds_object_capacity\"/></NATIVE_FEATURES></ROOT>");
    check(has_installed_native_requirements(std::array{game / L"mods"},{}),"Installed inactive requirements should request the guard");
    check(!active_packages_fingerprint(legacy_content.active).empty(),
        "A different installed prerequisite must not veto ordinary current content during legacy load");
    manifest(fs::path(workshop),"test.current.required",'1',
        "<NATIVE_FEATURES><FEATURE id=\"new_worlds_object_capacity\"/></NATIVE_FEATURES>");
    ActiveXmlLoader missing_required{}; missing_required.native_features_available = true; missing_required.additive_rules = false;
    rejects([&] { active_packages_fingerprint(legacy_content.active,nullptr,&missing_required); },"requires the effective native feature");
    fs::remove(fs::path(workshop) / L"ronfixes-info.xml");
    native_field(packages[2].data(), 0x124, native_string(L"WORLD PACK"));
    rejects([&] { resolve_replay_packages(base, game, selection, false); }, "multiple native registrations");
    native_field(packages[2].data(), 0x124, native_string(L"Scenario Pack"));

    selection.scenario = {rf::replay_header::PackageSelection::local_id, L"mods\\Scenario Pack"};
    check(resolve_replay_packages(base, game, selection, false).scenario == ActivePackage{local_scenario, 0},
          "Replay local scenario did not bind its registered root");
    selection.scenario.directory = L"mods\\Unregistered";
    rejects([&] { resolve_replay_packages(base, game, selection, false); }, "missing");
    selection.scenario = {345, {}};
    selection.game = {345, {}};
    rejects([&] { resolve_replay_packages(base, game, selection, false); }, "wrong type");
    selection.game = {456, {}};
    packages[3][0x150] = 0;
    rejects([&] { resolve_replay_packages(base, game, selection, false); }, "disabled");
    packages[3][0x150] = 1;
    native_field(packages[3].data(), 8, std::uint64_t{345});
    selection.game = {};
    rejects([&] { resolve_replay_packages(base, game, selection, false); }, "multiple native registrations");

    write(chosen.game->root / L"Data" / L"unitrules.xml", "rules fixture");
    const auto first = active_packages_fingerprint(std::array{*chosen.game});
    write(chosen.game->root / L"Data" / L"unitrules.xml", "changed rules");
    check(first != active_packages_fingerprint(std::array{*chosen.game}),
          "A native replay selector did not lead to the installed package's actual bytes");
    manifest(chosen.game->root, "fixture.selected", '0');
    write(chosen.scenario->root / L"fixture.scx", "scenario fixture");
    const ActiveXmlLoader loader{game, "en", false};
    const auto local_content = replay_packages_fingerprint(chosen, loader);
    write(chosen.game->root / L"Data" / L"unitrules.xml", "changed explicitly selected local-only package");
    check(local_content != replay_packages_fingerprint(chosen, loader) &&
          replay_packages_fingerprint({chosen.scenario, chosen.game}, loader) != replay_packages_fingerprint(chosen, loader),
          "An explicitly selected local package or its role was omitted from replay compatibility");

    write(workshop / fs::path(L"Data") / L"unitrules.xml", "workshop rules");
    write(local_scenario / L"Data" / L"unitrules.xml", "scenario rules");
    const GameplayInventory inventory{"installed", "settings", {declarations.begin(), declarations.end()}};
    const auto inactive = current_gameplay_fingerprint(base, inventory, loader, false);
    std::swap(links[2].package, links[3].package);
    check(current_gameplay_fingerprint(base, inventory, loader, false) != inactive,
          "The current match fingerprint discarded native package precedence");
    std::swap(links[2].package, links[3].package);
    check(current_gameplay_fingerprint(base, inventory, loader, false) == inactive,
          "Restoring native package precedence did not restore the fingerprint");
    manifest(chosen.game->root, "fixture.selected", '1');
    packages[0][0x151] = 1;
    const auto selected = current_gameplay_fingerprint(base, inventory, loader, false);
    check(selected != inactive, "The current match fingerprint omitted the active dropdown");
    write(chosen.game->root / L"Data" / L"unitrules.xml", "changed active gameplay");
    check(current_gameplay_fingerprint(base, inventory, loader, false) != selected,
          "A changed file in the same live package did not change the replay fingerprint");

    constexpr auto mod_path_length = 0xab4aac + 8;
    std::array<std::uint8_t, 0x824> current_game{};
    native_field(image.data(), 0x8061ec, current_game.data());
    native_field(image.data(), mod_path_length, std::uint16_t{10});
    native_field(packages[3].data(), 8, std::uint64_t{456});
    const std::vector<ActivePackage> overlays{{workshop, 345}, {local_scenario, 0}};
    auto expected = overlays;
    expected.push_back({other, 456});
    rf::replay_header::Selection target;
    target.game.id = 456;
    const auto switched = project_replay_packages(base, game, declarations, target, false);
    check(switched.selected.game == ActivePackage{other, 456} && switched.effective.active == expected &&
          switched.effective.registration.find("world\tdropdown-available") != std::string::npos,
          "The forecast did not remove the previous dropdown and activate the saved one in registry order");
    check(packages[0][0x151] == 1 && packages[3][0x151] == 0,
          "A replay forecast wrote into the actual package registry");
    const auto forecast = [&] { return project_replay_packages(base, game, declarations, target, false).effective.active; };
    expected.insert(expected.begin(), {local_game, 0});
    current_game[0x823] = 0x10;
    check(forecast() == expected, "The forecast removed an active dropdown while native unload was blocked");
    current_game[0x823] = 0;
    native_field(image.data(), mod_path_length, std::uint16_t{});
    check(forecast() == expected, "The forecast removed an active dropdown with an empty native XML mod path");
    native_field(image.data(), mod_path_length, std::uint16_t{10});
    native_field(packages[0].data(), 8, std::uint64_t{456});
    check(forecast() == expected, "The forecast normalized away the old local entry's raw Workshop ID");
    target.game = {rf::replay_header::PackageSelection::local_id, L"World Pack"};
    expected.pop_back();
    check(forecast() == expected, "The forecast lost the already active local replay game mod");
    target.game = {};
    target.scenario.id = 456;
    const auto scenario_only = project_replay_packages(base, game, declarations, target, false);
    check(scenario_only.selected.scenario == ActivePackage{other, 456} && scenario_only.effective.active == overlays,
          "Resolving a scenario path activated a dropdown or retained the previous game mod");
    packages[3][0x150] = 0;
    rejects([&] { (void)forecast(); }, "disabled");
}
}

int main() try {
    const Workspace workspace;
    verify_gameplay_installation(workspace.directory / L"native");
    verify_replay_packages(workspace.directory / L"replay");
    const auto mods = workspace.directory / L"one" / L"mods";
    const auto workshop = workspace.directory / L"one" / L"workshop" / L"content" / L"287450";
    const auto second_mods = workspace.directory / L"two" / L"mods";
    const auto second_workshop = workspace.directory / L"two" / L"workshop" / L"content" / L"287450";
    const auto empty = inspect_installed_packages(std::array{mods}, std::array{workshop});
    check(empty.packages.empty() && empty.network_sha256.size() == 64,
          "A discovered empty install has a legitimate fingerprint");

    manifest(mods / L"a-zeta", "demo.zeta", '1');
    write(mods / L"a-zeta" / L"Data" / L"rules.xml", "rules fixture");
    manifest(workshop / L"80123" / L"Package", "demo.alpha", '1',
             "<DEPENDENCIES><MOD id=\"demo.helper\"/></DEPENDENCIES>");
    manifest(workshop / L"90123", "demo.helper", '0');
    manifest(mods / L"local-presentation", "demo.skin", '0');
    write(mods / L"vanilla-package" / L"info.xml", "Vanilla only");
    manifest(workshop / L"old-download" / L"Package", "demo.uninstalled", '1');

    const auto actual = inspect_installed_packages(std::array{mods, mods / L"."}, std::array{workshop});
    const auto game = mods.parent_path();
    const auto profile = game / L"New Worlds.ini";
    const auto inspect = [&](GameplayInventoryDetails* details = nullptr) {
        return inspect_gameplay_inventory(game, profile, std::array{workshop}, {}, details);
    };
    GameplayInventoryDetails startup_details;
    const auto base = inspect(&startup_details);
    check(base.installed == gameplay_installation_fingerprint(actual.network_sha256, {}) &&
          base.supplement.empty() && base.packages.size() == 2 &&
          base.packages[0].id == "demo.alpha" && base.packages[0].root == workshop / L"80123" / L"Package" &&
          base.packages[1].id == "demo.zeta" && startup_details.declared.packages.size() == 3,
          "The shared startup inventory did not retain the required roots and dependency closure");
    const auto stock = inspect_gameplay_inventory(game, profile, std::array{workshop}, {}, nullptr, rf::ee2024_hash);
    const auto laa = inspect_gameplay_inventory(game, profile, std::array{workshop}, {}, nullptr, rf::ee2024_laa_hash);
    check(stock.installed == base.installed && laa.installed != stock.installed &&
        effective_gameplay_fingerprint(stock, "registration", "active") != effective_gameplay_fingerprint(laa, "registration", "active"),
        "LAA is required inventory while the Stock protocol remains unchanged");
    rejects([&] { (void)inspect_gameplay_inventory(game, profile, {}, {}, nullptr, std::string(64, '0')); },
        "Unsupported executable");
    namespace exchange = rf::mods::lobby_fingerprint;
    exchange::View view{"laa-test", "host", "host", "installation", stock.installed, {{"host", {}}, {"guest", {}}}};
    exchange::Exchange admission;
    const auto challenge = [] { return std::string(32, '1'); };
    auto proposal = admission.poll(view, challenge);
    view.members[0].property = proposal.desired_property;
    view.members[1].property = "2:" + std::string(32, '1') + ":" + laa.installed;
    const auto mismatch = admission.poll(view, challenge);
    check(mismatch.status == exchange::Status::mismatch &&
        exchange::StartWindow{}.check(mismatch.status, 0, 1000) == exchange::StartDecision::reject,
        "Actual Stock/LAA installation fingerprints refuse the existing lobby start gate");
    view.members[1].property = proposal.desired_property;
    check(admission.poll(view, challenge).status == exchange::Status::matched,
        "Identical effective engine modes match the same lobby challenge");
    const auto companion = game / L"New Worlds.ronmods";
    SessionSnapshot snapshot;
    snapshot.context = "solo-test";
    snapshot.gameplay_settings.emplace("player_limit", "6");
    write(companion, serialize_snapshot(snapshot));
    const auto with_settings = inspect();
    check(with_settings.installed == base.installed && with_settings.supplement == gameplay_fingerprint(snapshot) &&
          inspect_gameplay_inventory(game, game / L"Other.ini", std::array{workshop}, {}).supplement.empty(),
          "The supplemental snapshot was omitted or leaked to another profile");
    write(companion, "invalid supplemental inventory\n");
    rejects([&] { (void)inspect(); }, "snapshot format");

    check(actual.packages.size() == 3 && actual.packages[0].metadata.id == "demo.alpha" &&
          actual.packages[1].metadata.id == "demo.helper" && actual.packages[2].metadata.id == "demo.zeta",
          "Declared package IDs must be stable and ordered independent of disk");

    manifest(second_mods / L"z-zeta", "demo.zeta", '1');
    write(second_mods / L"z-zeta" / L"Data" / L"rules.xml", "rules fixture");
    manifest(second_mods / L"a-alpha", "demo.alpha", '1',
             "<DEPENDENCIES><MOD id=\"demo.helper\"/></DEPENDENCIES>");
    manifest(second_workshop / L"7", "demo.helper", '0');
    write(second_workshop / L"7" / L"art.tga", "another local-only payload");
    const auto equivalent = inspect_installed_packages(std::array{second_mods}, std::array{second_workshop});
    check(actual.network_sha256 == equivalent.network_sha256 && compare_package_sets(actual, equivalent).empty(),
          "Installation location and mode-0 package differences do not affect the network digest");

    write(second_mods / L"z-zeta" / L"Data" / L"rules.xml", "changed rules");
    const auto changed = inspect_installed_packages(std::array{second_mods}, std::array{second_workshop});
    check(actual.network_sha256 != changed.network_sha256,
          "Changed bytes must change the network digest even under the same version");
    rejects([&] { inspect_installed_packages(std::array{mods, second_mods}, std::array{workshop}); },
            "Duplicate package ID");
    rejects([&] { inspect_installed_packages(std::array{second_mods}, std::span<const fs::path>{}); },
            "requires missing package demo.helper");

    write(mods / L"invalid" / L"ronfixes-info.xml", "<ROOT/>");
    rejects([&] { inspect_installed_packages(std::array{mods}, std::array{workshop}); }, "Invalid manifest");

    const auto legacy_local = mods / L"Vanilla";
    const auto legacy_workshop = workshop / L"345" / L"original";
    const auto relocated_workshop = second_workshop / L"345" / L"translated-title";
    for (const auto& root : {legacy_local, legacy_workshop, relocated_workshop})
        write(root / L"Data" / L"rules.xml", "legacy rules");
    write(mods / L"local-presentation" / L"texture.tga", "any local variant");
    const auto selected = std::array{ActivePackage{legacy_local}, ActivePackage{legacy_workshop, 345}};
    const auto fingerprint = active_packages_fingerprint(selected);
    check(fingerprint == active_packages_fingerprint(std::array{
              selected[0], ActivePackage{mods / L"local-presentation"}, ActivePackage{relocated_workshop, 345}}),
          "Workshop identity is independent of its install root and local packages do not participate");
    check(fingerprint != active_packages_fingerprint(std::array{selected[1], selected[0]}) &&
          fingerprint != active_packages_fingerprint(std::array{selected[0]}),
          "Missing legacy mods and changed active precedence must differ");
    write(legacy_workshop / L"Data" / L"rules.xml", "changed rules");
    check(fingerprint != active_packages_fingerprint(selected), "Changed legacy payload must differ");
    rejects([&] { active_packages_fingerprint(std::array{selected[1], selected[1]}); }, "duplicate active package");
    rejects([&] { active_packages_fingerprint(std::array{ActivePackage{mods / L"unknown"}}); }, "Cannot inspect");

    const auto language_game = mods / L"language-game";
    const auto language_mod = mods / L"LanguageAware";
    write(language_mod / L"info.xml", "standard game mod");
    write(language_mod / L"Data" / L"help.patch.xml.7", "local help contribution");
    write(language_mod / L"Data" / L"resourcerules_strings.patch.xml.7", "local rare-resource description");
    write(language_mod / L"Data" / L"typenames.patch.xml.7", "local display name");
    write(language_mod / L"Data" / L"tooltip_values.xml.7", "local display bindings");
    const auto language_packages = std::array{ActivePackage{language_mod}};
    ActiveXmlLoader english{language_game, "en", true}, german{language_game, "de", true};
    ActiveXmlLoader unavailable{language_game, "en", false};
    const auto fingerprint_for = [&](const ActiveXmlLoader& loader) {
        return active_packages_fingerprint(language_packages, nullptr, &loader);
    };
    check(fingerprint_for(english) == fingerprint_for(german) &&
          fingerprint_for(english) == fingerprint_for(unavailable),
          "Display-only text patches must not make the game language a multiplayer requirement");
    write(language_mod / L"Data" / L"soundtypes.patch.xml", "local sound variants");
    const auto sound_digest = fingerprint_for(english);
    write(language_game / L"Data" / L"soundtypes.xml", "different local base audio table");
    check(fingerprint_for(english) == sound_digest && fingerprint_for(unavailable) == sound_digest,
          "A sound type patch must not require agreement on installed audio or the XML loader");
    write(language_mod / L"Data" / L"unitrules.patch.xml", "a gameplay contribution");
    write(language_game / L"Data" / L"unitrules.xml", "stock input");
    check(fingerprint_for(english) == fingerprint_for(german) &&
          fingerprint_for(english) != active_packages_fingerprint(language_packages),
          "An unsuffixed gameplay patch requires the loader without otherwise requiring the same language");
    const auto stock_digest = fingerprint_for(english);
    write(language_game / L"Data" / L"unitrules.xml", "customized base XML");
    check(fingerprint_for(english) != stock_digest, "Patched gameplay stock input must participate");

    write(language_game / L"Data" / L"unitrules.xml.7", "locale-dependent stock file");
    check(fingerprint_for(english) != fingerprint_for(german),
          "Gameplay patches applied to different stock variants require agreement on language");
    rejects([&] { fingerprint_for(unavailable); }, "needs RONModBase XML patch support");

    const auto native_workshop = workshop / L"432";
    write(native_workshop / L"ronmodbase-workshop.ini",
          "[package]\nformat=1\nid=demo.native\nversion=1.0.0\ngame_build=14787288\nsdk_abi=1\n"
          "[plugins]\ndemo_plugin=true\n");
    const ActivePackage native_delivery{native_workshop, 432};
    const auto no_game_data = active_packages_fingerprint({});
    check(active_packages_fingerprint(std::array{native_delivery}) != no_game_data,
          "A native manifest alone does not identify a plugin delivery");
    write(native_workshop / L"plugins" / L"demo_plugin.dll", "test plugin bytes");
    write(native_workshop / L"licenses" / L"Demo-LICENSE.txt", "test license");
    write(native_workshop / L"licenses" / L"Dependency-LICENSE", "test dependency license");
    std::vector<PackageFingerprintItem> details;
    check(active_packages_fingerprint(std::array{native_delivery}, &details) == no_game_data && details.empty(),
          "A Workshop delivery with only plugin files must not add a source-specific game-data fingerprint");
    check(active_packages_fingerprint(std::array{ActivePackage{native_workshop}}) != no_game_data,
          "Legacy local packages must retain their conservative fingerprint");

    const auto mixed = native_workshop / L"Data" / L"rules.xml";
    write(mixed, "first rules");
    const auto hybrid = active_packages_fingerprint(std::array{native_delivery}, &details);
    check(hybrid != no_game_data && details.size() == 1 && details.front().id == "workshop:432",
          "A native manifest does not suppress additional gameplay data");
    write(mixed, "different rules");
    check(active_packages_fingerprint(std::array{native_delivery}) != hybrid,
          "A gameplay change in a hybrid package must change its fingerprint");
    fs::remove(mixed);
    write(native_workshop / L"licenses" / L"rules.xml", "unrecognized file in a delivery folder");
    check(active_packages_fingerprint(std::array{native_delivery}) != no_game_data,
          "Unrecognized files must keep a Workshop package in the game-data fingerprint");

    const auto steamapps = workspace.directory / L"alternate" / L"steamapps";
    const auto discovered = steam_workshop_roots(steamapps / L"common" / L"Rise of Nations");
    check(!discovered.empty() && discovered.front() == (steamapps / L"workshop" / L"content" / L"287450"),
          "Discover Workshop next to the library holding the selected game");
    return 0;
} catch (const std::exception& error) {
    std::cerr << "Installed packages: " << error.what() << '\n';
    return 1;
}
