#include "launcher/manager_ui.hpp"

#include <algorithm>
#include <fstream>
#include <iostream>

namespace rf::manager {
Action show_manager(Model&) { throw std::logic_error("Unexpected interactive manager"); }
Action show_countdown(const Model&) { throw std::logic_error("Unexpected interactive countdown"); }
}

namespace {
namespace fs = std::filesystem;
using rf::manager::Model;
using rf::manager::Row;

struct TestRoot {
    fs::path path = fs::temp_directory_path() /
        (L"ronmodbase-manager-tests-" + std::to_wstring(GetCurrentProcessId()) +
         L"-" + std::to_wstring(GetTickCount64()));
    TestRoot() {
        if (!fs::create_directory(path)) throw std::runtime_error("Cannot create unique test directory");
    }
    ~TestRoot() { std::error_code error; fs::remove_all(path, error); }
};

void expect(bool check, const char* message) {
    if (!check) throw std::runtime_error(message);
}

Row row(std::string id, std::string source, std::string plugin) {
    rf::workshop::Package package;
    package.id = std::move(id);
    package.version = "1.0.0";
    package.game_build = 14787288;
    package.sdk_abi = 1;
    package.digest.assign(64, 'a');
    package.plugins.emplace(std::move(plugin), true);
    auto name = rf::manager::wide(package.id);
    return {std::move(package), std::move(source), std::move(name), {}, {}, false, false, true};
}

void test_selection(Model& model) {
    auto zip = row("example.zip", "local", "zip_plugin");
    auto workshop_copy = row("example.zip", "workshop:123", "zip_plugin");
    auto dependency = row("example.dependency", "local", "dep_plugin");
    zip.package.requires_ids.emplace_back("example.dependency");
    model.rows = {zip, workshop_copy, dependency};
    model.choices = {{zip.package.id, {zip.source, zip.package.digest}}};
    model.validate();
    expect(!model.ready() && model.rows[0].selected && !model.rows[1].selected &&
        model.rows[0].problem.contains(L"Requires"), "Missing dependency did not block the selected source");

    model.choices.emplace(dependency.package.id, rf::manager::Selection{dependency.source, dependency.package.digest});
    model.validate();
    expect(model.ready(), "Matching source and active required package should be ready");

    model.rows[2].package.conflicts.push_back(zip.package.id);
    model.validate();
    expect(!model.ready() && model.rows[0].problem.contains(L"Incompatible") &&
        model.rows[2].problem.contains(L"Incompatible"), "Declared conflict must be shown on both rows");
    model.rows[2].package.conflicts.clear();

    model.rows[2].package.plugins.emplace("zip_plugin", true);
    model.validate();
    expect(!model.ready() && model.rows[0].problem.contains(L"Duplicate plugin") &&
        model.rows[2].problem.contains(L"Duplicate plugin"), "Active DLL duplicates must block both owners");
    model.rows[2].package.plugins.erase("zip_plugin");

    model.rows[0].package.digest.assign(64, 'b');
    model.validate();
    expect(!model.ready() && model.rows[0].problem.contains(L"Confirm"), "Changed version must be confirmed again");
    model.rows[0].package.digest = zip.package.digest;

    model.rows[2].package.plugins.at("dep_plugin") = false;
    model.validate();
    expect(!model.ready() && !model.rows[2].can_enable(), "Empty effective package must not satisfy a dependency");
}

void test_preferences(const fs::path& root, rf::Config& config, rf::Log& log) {
    Model written{root, {}, {}, root, config, log, true, false};
    written.quick = true;
    written.choices.emplace("example.zip", rf::manager::Selection{"local", std::string(64, 'a')});
    written.choices.emplace("example.workshop", rf::manager::Selection{"workshop:77", std::string(64, 'b')});
    written.save();

    Model loaded{root, {}, {}, root, config, log, true, false};
    loaded.read();
    expect(loaded.quick && loaded.choices.size() == 2 && loaded.choices.at("example.workshop").source == "workshop:77",
        "Saved settings or source selection did not round-trip");

    const auto path = root / "Launcher.ini";
    std::ofstream(path, std::ios::binary | std::ios::app) << "invalid last line\r\n";
    Model invalid{root, {}, {}, root, config, log, true, false};
    invalid.read();
    expect(!invalid.quick && invalid.choices.empty(), "Corrupt settings partially applied an active selection");

    std::ofstream(path, std::ios::binary | std::ios::trunc) << "\xef\xbb\xbf[launcher]\r\nquick_start = true\r\n";
    Model edited{root, {}, {}, root, config, log, true, false};
    edited.read();
    expect(edited.quick && edited.choices.empty(), "An edited INI with BOM and spaces must remain usable");
}
}

int main() {
    try {
        TestRoot root;
        rf::Log log(root.path / L"test.log");
        rf::Config config;
        Model model{root.path, {}, {}, root.path, config, log, true, false};
        test_selection(model);
        test_preferences(root.path, config, log);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
