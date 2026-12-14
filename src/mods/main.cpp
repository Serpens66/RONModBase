#include "session_snapshot.hpp"

#include "core/platform.hpp"
#include "fixes/additive_mods/xml_combination.hpp"
#include <iostream>
#include <stdexcept>
#include <utility>

namespace {
namespace fs = std::filesystem;
using rf::mods::SessionSnapshot;

[[noreturn]] void usage() {
    throw std::runtime_error(
        "Usage:\n"
        "  RoNFixesMods inspect [PACKAGE ...] [--context ID] [--artifact FILE]\n"
        "  RoNFixesMods capture OUTPUT [PACKAGE ...] [--context ID] [--artifact FILE]\n"
        "  Both support --file LOGICAL_NAME FILE, --setting ID VALUE, --feature ID CONTRACT\n"
        "  RoNFixesMods build-rules BASE_RULES OUTPUT_RULES PACKAGE ...\n"
        "  RONModBaseMods combine-xml GAME_ROOT OUTPUT_MODS NAME PACKAGE PACKAGE [PACKAGE ...]\n"
        "  RoNFixesMods compare LOCAL_SNAPSHOT PEER_SNAPSHOT [PEER_SNAPSHOT ...]\n"
        "  RoNFixesMods fingerprint SNAPSHOT\n"
        "  RoNFixesMods verify-artifact SNAPSHOT FILE");
}

std::string hash_input(std::wstring_view argument) {
    return rf::file_sha256(rf::host_path(argument));
}

void insert(std::map<std::string, std::string>& values, std::string key, std::string value) {
    if (!values.emplace(key, std::move(value)).second)
        throw std::runtime_error("Duplicate snapshot input: " + key);
}

SessionSnapshot inspect(std::span<wchar_t*> arguments) {
    SessionSnapshot snapshot;
    snapshot.context = "unspecified";
    bool context_given = false;
    std::vector<fs::path> roots;
    for (std::size_t n = 0; n < arguments.size(); ++n) {
        const std::wstring_view argument = arguments[n];
        auto next = [&]() -> std::wstring_view {
            ++n;
            if (n == arguments.size()) usage();
            return arguments[n];
        };
        if (argument == L"--context") {
            if (context_given) throw std::runtime_error("Duplicate --context");
            snapshot.context = rf::utf8(next());
            context_given = true;
        } else if (argument == L"--artifact") {
            if (snapshot.artifact_sha256) throw std::runtime_error("Duplicate --artifact");
            snapshot.artifact_sha256 = rf::stable_file_sha256(rf::host_path(next()));
        } else if (argument == L"--file" || argument == L"--setting" || argument == L"--feature") {
            auto key = rf::utf8(next());
            const auto value = next();
            if (argument == L"--file")
                insert(snapshot.files_sha256, std::move(key), hash_input(value));
            else if (argument == L"--setting")
                insert(snapshot.gameplay_settings, std::move(key), rf::utf8(value));
            else
                insert(snapshot.features, std::move(key), rf::utf8(value));
        } else {
            if (argument.starts_with(L"--")) usage();
            roots.push_back(rf::host_path(argument));
        }
    }
    snapshot.packages = rf::mods::inspect_package_set(roots);
    for (const auto& overlap : snapshot.packages.overlaps) {
        std::cerr << "Shared relative path " << overlap.relative_path;
        for (const auto& id : overlap.package_ids) std::cerr << " " << id;
        std::cerr << '\n';
    }
    return snapshot;
}

void build_rules(std::span<wchar_t*> arguments) {
    namespace additive = rf::additive_mods;
    std::vector<fs::path> roots;
    for (const auto* argument : arguments.subspan(2)) roots.push_back(rf::host_path(argument));
    const auto selection = rf::mods::inspect_package_set(roots);
    std::vector<additive::RulePatch> patches;
    for (const auto& package : selection.packages) {
        const auto fragment = package.root / L"Data" / L"rules.patch.xml";
        if (!fs::exists(fragment)) continue;
        if (package.metadata.network_mode != additive::NetworkMode::networked)
            throw std::runtime_error(package.metadata.id + " must declare networkMode=1 to build rule changes");
        patches.push_back(additive::load_rule_patch(fragment, additive::to_wide(package.metadata.id)));
    }
    if (patches.empty()) throw std::runtime_error("No Data/rules.patch.xml found in the selected packages");
    const auto merged = additive::merge_rules(rf::host_path(arguments[0]), patches);
    const auto output = fs::absolute(rf::host_path(arguments[1]));
    additive::write_immutable_content(output, merged.xml);
    for (const auto& row : merged.rows) {
        if (!row.conflict) continue;
        const auto winner = row.contributions.back().patch_index;
        std::cerr << "Rule conflict " << rf::utf8(row.field.element) << "/@" << rf::utf8(row.field.attribute)
                  << ": " << rf::utf8(patches[winner].name) << " supplies " << rf::utf8(row.result) << '\n';
    }
}

void combine_xml(std::span<wchar_t*> arguments) {
    namespace additive = rf::additive_mods;
    std::vector<fs::path> packages;
    for (const auto* argument : arguments.subspan(3)) packages.push_back(rf::host_path(argument));
    const auto combined = additive::merge_xml_combination(rf::host_path(arguments[0]), packages);
    if (combined.files.empty()) throw std::runtime_error("No package changes relative to the selected game directory");
    const auto output = additive::save_xml_combination(rf::host_path(arguments[1]), arguments[2], combined);
    std::cout << rf::utf8(output.wstring()) << '\n'
              << combined.files.size() << " package files written, " << combined.conflicts.size()
              << " conflicts resolved in load order.\n";
}

}

int wmain(int argc, wchar_t** argv) try {
    if (argc < 2) usage();
    const std::wstring_view command = argv[1];
    if (command == L"inspect") {
        std::cout << rf::mods::serialize_snapshot(inspect(std::span(argv + 2, static_cast<std::size_t>(argc - 2))));
        return 0;
    }
    if (command == L"capture" && argc >= 3) {
        const auto snapshot = inspect(std::span(argv + 3, static_cast<std::size_t>(argc - 3)));
        const auto output = fs::absolute(rf::host_path(argv[2]));
        rf::additive_mods::write_immutable_content(output, rf::mods::serialize_snapshot(snapshot));
        return 0;
    }
    if (command == L"build-rules" && argc >= 5) {
        build_rules(std::span(argv + 2, static_cast<std::size_t>(argc - 2)));
        return 0;
    }
    if (command == L"combine-xml" && argc >= 7) {
        combine_xml(std::span(argv + 2, static_cast<std::size_t>(argc - 2)));
        return 0;
    }
    if (command == L"compare" && argc >= 4) {
        const auto local = rf::mods::load_snapshot(rf::host_path(argv[2]));
        bool mismatch = false;
        for (int i = 3; i < argc; ++i) {
            const auto differences = rf::mods::compare_snapshots(local, rf::mods::load_snapshot(rf::host_path(argv[i])));
            if (argc > 4) std::cout << "Peer " << (i - 2) << " (" << rf::utf8(argv[i]) << "):\n";
            for (const auto& reason : differences) std::cout << reason << '\n';
            if (differences.empty()) std::cout << "Declared gameplay inputs match.\n";
            else mismatch = true;
        }
        return mismatch ? 2 : 0;
    }
    if (command == L"fingerprint" && argc == 3) {
        std::cout << rf::mods::gameplay_fingerprint(rf::mods::load_snapshot(rf::host_path(argv[2]))) << '\n';
        return 0;
    }
    if (command == L"verify-artifact" && argc == 4) {
        const auto snapshot = rf::mods::load_snapshot(rf::host_path(argv[2]));
        if (!snapshot.artifact_sha256) throw std::runtime_error("Snapshot has no save or replay hash");
        if (*snapshot.artifact_sha256 == rf::stable_file_sha256(rf::host_path(argv[3]))) {
            std::cout << "Save or replay matches the recorded file.\n";
            return 0;
        }
        std::cout << "Save or replay differs from the recorded file.\n";
        return 2;
    }
    usage();
} catch (const std::exception& error) {
    std::cerr << "RoNFixesMods: " << error.what() << '\n';
    return 1;
}
