#include "mods/session_snapshot.hpp"
#include "core/platform.hpp"
#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using namespace rf::mods;
using rf::additive_mods::parse_mod_version;

void check(bool result, std::string_view message) {
    if (!result) throw std::runtime_error(std::string(message));
}

template<class Action>
void rejects(Action action, std::string_view expected) {
    try {
        action();
    } catch (const std::exception& error) {
        check(std::string_view(error.what()).contains(expected), error.what());
        return;
    }
    throw std::runtime_error("Expected rejection: " + std::string(expected));
}

struct Workspace {
    fs::path directory = fs::temp_directory_path() /
        (L"ronfixes-mod-packages-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));

    Workspace() { check(fs::create_directory(directory), "Could not create fixture directory"); }
    ~Workspace() {
        std::error_code error;
        fs::remove_all(directory, error);
    }

    fs::path package(std::wstring_view key, std::string_view id, std::string_view mode,
                     std::string_view version = "1.1.0", std::string_view extra = "") const {
        const auto root = directory / key;
        fs::create_directories(root);
        file(root / "ronfixes-info.xml", "<ROOT format=\"2\"><INFO id=\"" + std::string(id)
            + "\" name=\"Test\" description=\"Testing\" networkMode=\"" + std::string(mode)
            + "\" version=\"" + std::string(version) + "\"/>" + std::string(extra) + "</ROOT>");
        return root;
    }

    static void file(const fs::path& path, std::string_view bytes) {
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary);
        out << bytes;
        out.close();
        check(bool(out), "Could not write fixture");
    }
};

bool has_reason(const std::vector<std::string>& differences, std::string_view part) {
    return std::ranges::any_of(differences, [&](const auto& value) { return value.contains(part); });
}
}

int main() try {
    const Workspace workspace;
    check(parse_mod_version("1.0.0-beta.2") < parse_mod_version("1.0.0-beta.11")
        && parse_mod_version("1.0.0-rc.1") < parse_mod_version("1.0.0")
        && parse_mod_version("1.0.0+build.1") == parse_mod_version("1.0.0+build.2"), "SemVer precedence failed");
    rejects([] { parse_mod_version("2.0.0-07"); }, "prerelease");
    rejects([] { parse_mod_version("2.0.0+"); }, "build metadata");

    const auto base = workspace.package(L"base", "demo.base", "1", "2.0.0",
        "<AFFECTS><CONTEXT id=\"campaign.ctw\"/><CONTEXT id=\"editor\"/><CONTEXT id=\"replay\"/></AFFECTS>");
    const auto balance = workspace.package(L"balance", "demo.balance", "1", "1.1.0",
        "<DEPENDENCIES><MOD id=\"demo.base\" minimumVersion=\"2.0.0\" maximumVersion=\"2.0.0\"/></DEPENDENCIES>");
    const auto local_art = workspace.package(L"art", "demo.art", "0");
    const auto other_art = workspace.package(L"other-art", "demo.art", "0", "2.0.0");
    Workspace::file(base / "Data" / "rules.xml", "rules fixture");
    Workspace::file(balance / "data" / "RULES.xml", "other fixture");
    Workspace::file(local_art / "art" / "overlay.tga", "first art");
    Workspace::file(other_art / "art" / "overlay.tga", "second art");

    const auto guard = workspace.package(L"guard", "test.guard", "1", "1.0.0",
        "<NATIVE_FEATURES><FEATURE id=\"new_worlds_object_capacity\"/></NATIVE_FEATURES>");
    Workspace::file(guard / "Data" / "rules.xml","guarded complete package");
    const auto guarded = inspect_package_set(std::array{guard});
    SessionSnapshot guarded_snapshot;
    guarded_snapshot.context = "solo"; guarded_snapshot.packages = guarded;
    const auto encoded_guard = serialize_snapshot(guarded_snapshot);
    const auto decoded_guard = parse_snapshot(encoded_guard);
    check(decoded_guard.packages.packages.front().metadata.native_features ==
        guarded.packages.front().metadata.native_features && serialize_snapshot(decoded_guard) == encoded_guard,
        "Snapshot discarded native prerequisites");
    auto removed_guard = guarded;
    removed_guard.packages.front().metadata.native_features.clear(); finalize_package_set(removed_guard);
    check(removed_guard.network_sha256 != guarded.network_sha256,"Removing a native prerequisite did not change required content");
    const auto inactive = workspace.package(L"inactive", "test.inactive", "1", "1.0.0",
        "<NATIVE_FEATURES><FEATURE id=\"new_worlds_object_capacity\"/></NATIVE_FEATURES>");
    Workspace::file(inactive / "Data/rules.patch.xml","<ROOT><CONSTANTS><MAX_POP_LIMIT value=\"9999\"/></CONSTANTS></ROOT>");
    ActiveXmlLoader disabled_combiner{}; disabled_combiner.native_features_available = true; disabled_combiner.additive_rules = false;
    check(active_packages_fingerprint(std::array{ActivePackage{inactive}},nullptr,&disabled_combiner) ==
        active_packages_fingerprint({},nullptr,&disabled_combiner),"An unselected pure fragment with the combiner off must remain inert");
    rejects([&] { selected_package_fingerprint(ActivePackage{inactive},disabled_combiner); },"requires the effective native feature");
    const auto mixed_case = workspace.directory / L"inactive-mixed-case";
    Workspace::file(mixed_case / "data/RULES.PATCH.XML","<ROOT><CONSTANTS><MAX_POP_LIMIT value=\"9999\"/></CONSTANTS></ROOT>");
    fs::copy_file(inactive / "ronfixes-info.xml",mixed_case / "RONFIXES-INFO.XML");
    Workspace::file(mixed_case / "README.MD","case-insensitive non-gameplay documentation");
    check(rf::additive_mods::inert_rules_fragment(mixed_case) &&
        active_packages_fingerprint(std::array{ActivePackage{mixed_case}},nullptr,&disabled_combiner) ==
            active_packages_fingerprint({},nullptr,&disabled_combiner),
        "Windows case variants of an inactive pure fragment must remain inert with the combiner off");
    Workspace::file(mixed_case / "data/unitrules.xml","<ROOT/>");
    check(!rf::additive_mods::inert_rules_fragment(mixed_case),"Case folding must not hide another gameplay input");
    ActiveXmlLoader missing_native{};
    missing_native.native_features_available = true;
    rejects([&] { active_packages_fingerprint(std::array{ActivePackage{guard}},nullptr,&missing_native); },"requires the effective native feature");
    ActiveXmlLoader accepted_native{};
    accepted_native.native_features_available = true;
    accepted_native.native_features = {"some_other_required_feature"};
    rejects([&] { selected_package_fingerprint(ActivePackage{guard},accepted_native); },"requires the effective native feature");
    accepted_native.native_features = {"new_worlds_object_capacity"};
    check(!active_packages_fingerprint(std::array{ActivePackage{guard}},nullptr,&accepted_native).empty(),
        "An accepted immutable native roster did not admit its selected complete data package");
    rejects([&] { selected_package_fingerprint(ActivePackage{guard},missing_native); },"requires the effective native feature");
    const auto original = inspect_package_set(std::array{base, balance, local_art});
    check(original.packages.front().metadata.affects.size() == 3, "Context declaration was lost");
    check(original.overlaps.size() == 1
        && original.overlaps.front().package_ids == std::vector<std::string>{"demo.base", "demo.balance"},
        "Windows overlap or explicit input order was not retained");
    const auto local_difference = inspect_package_set(std::array{base, balance, other_art});
    check(original.network_sha256 == local_difference.network_sha256
        && compare_package_sets(original, local_difference).empty(), "Local-only differences changed compatibility");
    check(compare_package_sets(original, inspect_package_set(std::array{base, balance})).empty(),
        "A missing local package was treated as required");
    check(!compare_package_sets(original, inspect_package_set(std::array{balance, base, local_art})).empty(),
        "Network package order was ignored");

    auto peer_base = workspace.package(L"peer-base", "demo.base", "1", "2.0.0");
    Workspace::file(peer_base / "Data" / "rules.xml", "different contents");
    auto peer = inspect_package_set(std::array{peer_base, balance});
    check(has_reason(compare_package_sets(original, peer), "rules.xml"), "Same-version file difference was not explained");
    check(has_reason(compare_package_sets(peer, inspect_package_set(std::array{peer_base})), "demo.balance"),
        "Missing gameplay mod was not identified");

    const auto wrong_kind = workspace.package(L"wrong-kind", "demo.art", "1");
    check(has_reason(compare_package_sets(original, inspect_package_set(std::array{base, balance, wrong_kind})),
        "demo.art"), "Same-version network mode mismatch was accepted");
    rejects([&] { inspect_package_set(std::array{balance}); }, "demo.base");
    auto old_base = workspace.package(L"old", "demo.base", "1", "1.9.9");
    rejects([&] { inspect_package_set(std::array{old_base, balance}); }, "demo.base");
    rejects([&] { inspect_package_set(std::array{base, peer_base}); }, "Duplicate package ID");
    auto first = workspace.package(L"cycle-a", "demo.a", "1", "1.0.0",
        "<DEPENDENCIES><MOD id=\"demo.b\"/></DEPENDENCIES>");
    auto second = workspace.package(L"cycle-b", "demo.b", "1", "1.0.0",
        "<DEPENDENCIES><MOD id=\"demo.a\"/></DEPENDENCIES>");
    rejects([&] { inspect_package_set(std::array{first, second}); }, "cycle");
    const auto invalid = workspace.package(L"invalid", "demo.invalid", "");
    rejects([&] { inspect_package_set(std::array{invalid}); }, "networkMode");

    SessionSnapshot save;
    save.context = "campaign.ctw";
    save.packages = original;
    save.gameplay_settings.emplace("demo.balance.limit", "80\tstrict\nline");
    save.features.emplace("example.balance", "1");
    save.files_sha256.emplace("conquest/Campaign.xml", rf::file_sha256(base / "Data" / "rules.xml"));
    save.artifact_sha256 = save.files_sha256.begin()->second;
    const auto encoded = serialize_snapshot(save);
    auto decoded = parse_snapshot(encoded);
    check(compare_snapshots(save, decoded).empty() && serialize_snapshot(decoded) == encoded, "Snapshot roundtrip failed");
    check(encoded.find(workspace.directory.string()) == std::string::npos, "Machine-specific path escaped into snapshot");
    decoded.gameplay_settings["demo.balance.limit"] = "75";
    decoded.artifact_sha256 = std::string(64, '0');
    check(compare_snapshots(save, decoded).size() == 2, "Setting or final artifact mismatch was ignored");
    rejects([&] { parse_snapshot(encoded + "unexpected record\n"); }, "");

    SessionSnapshot empty;
    empty.context = "multiplayer";
    check(gameplay_fingerprint(empty) == "8ac3554334d679aaa98363ef5c06933b3e6fff07cfe010cae4a13aff63ca12cc",
        "Gameplay fingerprint no longer matches the v1 published bytes");
    const auto gameplay = gameplay_fingerprint(save);
    auto variant = parse_snapshot(encoded);
    variant.packages = local_difference;
    variant.artifact_sha256.reset();
    check(gameplay_fingerprint(variant) == gameplay, "Presentation package or artifact hash changed gameplay digest");
    variant.packages = inspect_package_set(std::array{base, balance});
    check(gameplay_fingerprint(variant) == gameplay, "Missing presentation package changed gameplay digest");
    variant.packages = inspect_package_set(std::array{base, balance, wrong_kind});
    check(gameplay_fingerprint(variant) != gameplay, "Changed network mode did not change gameplay digest");
    variant.packages = inspect_package_set(std::array{balance, base});
    check(gameplay_fingerprint(variant) != gameplay, "Networked package order did not change gameplay digest");
    variant.packages = peer;
    check(gameplay_fingerprint(variant) != gameplay, "Different networked package content did not change gameplay digest");
    variant = save;
    variant.context = "multiplayer";
    check(gameplay_fingerprint(variant) != gameplay, "Different context did not change gameplay digest");
    variant = save;
    variant.gameplay_settings["demo.balance.limit"] = "75";
    check(gameplay_fingerprint(variant) != gameplay, "Different synchronized setting did not change gameplay digest");
    variant = save;
    variant.files_sha256.begin()->second.assign(64, '0');
    check(gameplay_fingerprint(variant) != gameplay, "Different resolved file did not change gameplay digest");
    variant = save;
    variant.features["example.balance"] = "2";
    check(gameplay_fingerprint(variant) != gameplay, "Different feature contract did not change gameplay digest");
    std::cout << "Package and session snapshot contracts passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
