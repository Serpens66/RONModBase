#include "mods/installed_packages.hpp"
#include <algorithm>
#include <array>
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
}

int main() try {
    const Workspace workspace;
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
