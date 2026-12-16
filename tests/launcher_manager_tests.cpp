#include "launcher/manager_ui.hpp"
#include <RoNFixes/plugins.h>

#include <algorithm>
#include <fstream>
#include <iostream>
#include <set>
#include <span>
#include <bit>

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

void select_all(Model& model) {
    for (const auto& row : model.rows)
        model.choices.insert_or_assign(row.package.id, rf::manager::Selection{row.source, row.package.digest});
    model.validate();
}

void test_modes(const fs::path& root, rf::Log& log) {
    rf::Config cfg;
    auto cbp = row("cbp", "local", "cbp_plugin");
    auto mixed = row("worlds", "local", "mixed_plugin");
    auto equal = row("compatible", "local", "equal_plugin");
    auto third = row("third", "local", "third_plugin");
    cbp.package.fixes = {{"cbp_rng", true}, {"cbp_other", true}};
    mixed.package.fixes = {{"mixed_rng", true}, {"whole_world", true}};
    equal.package.fixes = {{"equal_rng", true}};
    third.package.fixes = {{"third_rng", true}};
    cbp.package.claims = {{"cbp_rng", {"rng", "cbp"}}};
    mixed.package.claims = {{"mixed_rng", {"rng", "mixed"}}};
    equal.package.claims = {{"equal_rng", {"rng", "cbp"}}};
    third.package.claims = {{"third_rng", {"rng", "third"}}};
    mixed.package.prerequisites = {{"whole_world", {"rng", "mixed"}}};

    Model model{root, {}, {}, root, cfg, log, true, false};
    model.profile = root / "modes.ini";
    model.quick = true;
    model.rows = {cbp, mixed, equal, third};
    select_all(model);
    expect(!model.ready() && model.modes.at("rng").providers.size() == 3 &&
        model.rows[0].problem.contains(L"Choose") && model.rows[1].problem.contains(L"Choose"),
        "An unresolved conflict with a third mode must block play, even for quick start");

    model.choose_mode("rng", "cbp");
    expect(model.ready() && model.modes.at("rng").selected == "cbp" &&
        model.rows[0].features.at("cbp_rng").effective && model.rows[2].features.at("equal_rng").effective &&
        model.rows[1].features.at("whole_world").reason.contains(L"Requires") &&
        !model.rows[1].features.at("whole_world").effective && model.rows[1].features.at("whole_world").requested &&
        model.launch_overrides(model.rows[1]).at("mixed_rng") == false &&
        model.launch_overrides(model.rows[1]).at("whole_world") == false &&
        model.rows[0].features.at("cbp_other").effective,
        "CBP mode must share equal providers and suspend only incompatible features and prerequisites");

    Model loaded{root, {}, {}, root, cfg, log, true, false};
    loaded.profile = model.profile;
    loaded.rows = model.rows;
    loaded.read_feature_preferences();
    select_all(loaded);
    expect(loaded.ready() && loaded.modes.at("rng").selected == "cbp", "Mode must persist");
    loaded.choose_mode("rng", "mixed");
    expect(loaded.ready() && loaded.rows[1].features.at("mixed_rng").effective &&
        loaded.rows[1].features.at("whole_world").effective && !loaded.rows[0].features.at("cbp_rng").effective,
        "Switching back to Mixed must restore dependent settings automatically");

    loaded.edit_features(loaded.rows[0], {{"cbp_rng", false}}, false);
    loaded.choices.erase("compatible");
    loaded.choices.erase("third");
    cfg.fixes["mixed_rng"] = false;
    loaded.validate();
    expect(loaded.ready() && loaded.modes.empty() && !loaded.rows[1].features.at("whole_world").effective,
        "Both disabled providers must leave the mode unselected and suspend the dependent feature");
    loaded.edit_features(loaded.rows[1], {{"mixed_rng", true}}, false);
    expect(loaded.launch_overrides(loaded.rows[1]).at("mixed_rng") &&
        loaded.rows[1].features.at("whole_world").effective,
        "A launcher override must take precedence over a false profile value");
    loaded.edit_features(loaded.rows[1], {}, true);
    expect(!loaded.rows[1].features.at("mixed_rng").requested && loaded.launch_overrides(loaded.rows[1]).at("whole_world") == false,
        "Reset must restore inheritance and keep prerequisite checks");
    Model other{root, {}, {}, root, cfg, log, true, false};
    other.profile = root / "other.ini";
    other.read_feature_preferences();
    expect(other.mode_choices.empty() && other.feature_overrides.empty(), "Launcher preferences crossed profile boundaries");
    loaded.rows[0].package.fixes.erase("cbp_rng");
    loaded.rows[0].package.claims.erase("cbp_rng");
    loaded.rows[0].package.digest.assign(64, 'b');
    loaded.validate();
    expect(!loaded.ready() && !loaded.launch_overrides(loaded.rows[0]).contains("cbp_rng"),
           "Removed option must be ignored and updated package must require approval");
}

void verify_cbp_plan(const Model& model, std::string_view option, bool enabled) {
    rf::WorkshopSession session;
    model.stage(session);
    const auto* plan = static_cast<const rf::WorkshopPlan*>(
        MapViewOfFile(session.mapping(), FILE_MAP_READ, 0, 0, sizeof(rf::WorkshopPlan)));
    expect(plan != nullptr, "Could not read the CBP start plan");
    const auto count = plan->option_count;
    const auto requested = std::ranges::find_if(std::span(plan->options).first(count), [option](const auto& entry) {
        return entry.id == option;
    });
    const auto correct_switch = requested != std::span(plan->options).first(count).end() && requested->mode ==
        (enabled ? rf::WorkshopOptionMode::launcher_enabled : rf::WorkshopOptionMode::launcher_disabled);
    const auto unchanged = std::ranges::count_if(std::span(plan->options).first(count),
        [](const auto& value) { return value.mode == rf::WorkshopOptionMode::package_enabled; });
    UnmapViewOfFile(plan);
    expect(count == 23 && correct_switch && unchanged == 22,
        "One CBP setting must change only its own start-plan value");
}

void test_cbp_package(const fs::path& root, const fs::path& package_path, rf::Log& log) {
    const auto inspected = rf::workshop::inspect_local(package_path);
    expect(inspected && inspected->id == "roncbpexe" && inspected->fixes.size() == 23 &&
        inspected->claims.contains("roncbpexe_random_mapping"), "Missing managed CBP package features");
    const auto& package = *inspected;
    const auto module = LoadLibraryW((package_path / L"plugins" / L"roncbpexe.dll").c_str());
    expect(module != nullptr, "Could not load CBP descriptor into the standalone test");
    const auto get = std::bit_cast<RoNFixesGetPluginV1Fn>(GetProcAddress(module, "RoNFixesGetPluginV1"));
    const auto* descriptor = get ? get() : nullptr;
    std::set<std::string> descriptor_ids;
    if (descriptor && descriptor->features)
        for (auto names = descriptor->features; *names; ++names) descriptor_ids.emplace(*names);
    FreeLibrary(module);
    expect(descriptor_ids.size() == package.fixes.size() &&
        std::ranges::all_of(package.fixes, [&](const auto& entry) {
            return entry.second && descriptor_ids.contains(entry.first);
        }), "Manifest and CBP DLL feature lists must agree");

    rf::Config cfg;
    Model model{root, {}, {}, root, cfg, log, true, false};
    model.profile = root / "cbp-test.ini";
    model.rows.push_back({package, "local", L"RONCBPExe", {}, {}, false, false, true});
    rf::workshop::approve(package, root);
    select_all(model);
    expect(model.ready() && model.rows.front().features.size() == 23, "CBP options were not exposed to the editor");
    for (const auto& [id, default_value] : package.fixes) {
        model.edit_features(model.rows.front(), {{id, false}}, true);
        verify_cbp_plan(model, id, false);
        model.edit_features(model.rows.front(), {{id, true}}, false);
        verify_cbp_plan(model, id, true);
    }
    model.edit_features(model.rows.front(), {}, true);
    expect(model.launch_overrides(model.rows.front()).empty(), "Restoring CBP defaults retained an override");
}

void test_managed_pair(const fs::path& root, const fs::path& cbp_path, const fs::path& worlds_path, rf::Log& log) {
    const auto cbp = rf::workshop::inspect_local(cbp_path);
    const auto worlds = rf::workshop::inspect_local(worlds_path);
    expect(cbp && worlds && worlds->id == "ron_new_worlds", "Expected both managed release packages");
    const auto assert_suspended = [](const Model& model, std::string_view id) {
        const auto row = std::ranges::find_if(model.rows, [id](const Row& row) { return row.features.contains(id); });
        expect(row != model.rows.end(), "Expected a released option");
        const auto& preview = row->features.find(id)->second;
        expect(preview.requested && !preview.effective && !preview.reason.empty(),
               "A staged option must retain the user's request and explain its suspension");
    };

    rf::Config cfg;
    cfg.fixes["new_worlds_integer_random_mapping"] = true;
    cfg.fixes["new_worlds_whole_world"] = true;
    std::vector<std::string> mixed_map_sizes;
    for (const auto* id : {"new_worlds_great_lakes_z38_medium", "new_worlds_great_lakes_z38_wide_maps",
                           "new_worlds_whole_world_z38_sizes", "new_worlds_ordinary_z38_sizes",
                           "new_worlds_random_z38_sizes"}) {
        if (!worlds->fixes.contains(id)) continue;
        mixed_map_sizes.emplace_back(id);
        cfg.fixes[id] = true;
    }
    Model model{root, {}, {}, root, cfg, log, true, false};
    model.profile = root / "release-pair.ini";
    model.rows = {{*cbp, "local", L"RONCBPExe", {}, {}, false, false, true},
                  {*worlds, "local", L"RoNNewWorlds", {}, {}, false, false, true}};
    rf::workshop::approve(*worlds, root);
    select_all(model);
    expect(!model.ready(), "Both released RNG requests must be visible as a conflict");

    const auto verify_launch = [&](bool cbp_selected) {
        rf::WorkshopSession session;
        model.stage(session);
        const auto* plan = static_cast<const rf::WorkshopPlan*>(
            MapViewOfFile(session.mapping(), FILE_MAP_READ, 0, 0, sizeof(rf::WorkshopPlan)));
        expect(plan != nullptr, "Could not read the managed pair start plan");
        std::map<std::string, rf::WorkshopOptionMode, std::less<>> options;
        const auto plugin_count = plan->plugin_count;
        for (const auto& option : std::span(plan->options).first(plan->option_count))
            options.emplace(option.id, option.mode);
        fs::path worlds_directory;
        for (const auto& plugin : std::span(plan->plugins).first(plugin_count))
            if (std::string_view(plugin.id) == "ron_new_worlds") worlds_directory = plugin.directory;
        UnmapViewOfFile(plan);
        const auto assets = worlds_path / L"plugin-assets/ron_new_worlds";
        if (fs::exists(assets)) {
            expect(!worlds_directory.empty(), "The plan did not identify the staged New Worlds plugin");
            for (const auto* path : {L"mapstyles/ronnewworlds-greatlakes-14.xml", L"mapstyles/ronnewworlds-default.xml",
                                     L"Data/ronnewworlds-tilesets.xml"}) {
                expect(rf::file_sha256(worlds_directory / L"ron_new_worlds" / path) == rf::file_sha256(assets / path),
                       "The launcher plan must use the approved New Worlds XMLs next to the staged DLL");
            }
        }
        using enum rf::WorkshopOptionMode;
        expect(plugin_count == 2 && options.size() == cbp->fixes.size() + worlds->fixes.size() &&
            options.at("roncbpexe_random_mapping") == (cbp_selected ? package_enabled : launcher_disabled) &&
            options.at("new_worlds_integer_random_mapping") == (cbp_selected ? launcher_disabled : package_disabled) &&
            options.at("new_worlds_whole_world") == (cbp_selected ? launcher_disabled : package_disabled),
            "The launch plan must suppress the losing modes and retain inherited profile values");
        for (const auto& id : mixed_map_sizes)
            expect(options.at(id) == (cbp_selected ? launcher_disabled : package_disabled),
                   "Only Mixed should retain the configured larger size profiles");
    };

    model.choose_mode("integer_random_mapping", "cbp_alpha11");
    assert_suspended(model, "new_worlds_integer_random_mapping");
    assert_suspended(model, "new_worlds_whole_world");
    for (const auto& id : mixed_map_sizes) assert_suspended(model, id);
    verify_launch(true);
    model.choose_mode("integer_random_mapping", "mixed_multiply_high");
    assert_suspended(model, "roncbpexe_random_mapping");
    expect(model.rows[1].features.at("new_worlds_whole_world").effective,
           "Selecting Mixed must restore Whole World without editing its request");
    for (const auto& id : mixed_map_sizes)
        expect(model.rows[1].features.at(id).effective, "Selecting Mixed must restore the requested larger profiles");
    verify_launch(false);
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
    config.large_address_aware = true;
    Model engine{root, {}, {}, root, config, log, true, false};
    engine.profile = root / L"Laa.ini";
    expect(engine.large_address_aware, "Manager inherits the profile's explicit LAA default");
    engine.choose_large_address_aware(false);
    Model remembered{root, {}, {}, root, config, log, true, false};
    remembered.profile = engine.profile;
    remembered.read_feature_preferences();
    expect(!remembered.large_address_aware, "Manager remembers explicit Stock mode for this profile");
    remembered.choose_large_address_aware(true);
    engine.read_feature_preferences();
    expect(engine.large_address_aware, "Manager can re-enable and remember LAA");
    Model other_profile{root, {}, {}, root, config, log, true, false};
    other_profile.profile = root / L"Other.ini";
    other_profile.read_feature_preferences();
    expect(other_profile.large_address_aware, "A different profile retains its own configured engine mode");
    // Saving unrelated mod preferences must not freeze an inherited engine default.
    other_profile.save_feature_preferences();
    config.large_address_aware = false;
    Model changed_default{root, {}, {}, root, config, log, true, false};
    changed_default.profile = other_profile.profile;
    changed_default.read_feature_preferences();
    expect(!changed_default.large_address_aware && !changed_default.large_address_aware_override,
        "Unrelated preference saves must preserve later profile-default changes");
    Model still_explicit{root, {}, {}, root, config, log, true, false};
    still_explicit.profile = engine.profile;
    still_explicit.read_feature_preferences();
    expect(still_explicit.large_address_aware && still_explicit.large_address_aware_override,
        "Only an explicit manager choice overrides a changed profile default");
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        TestRoot root;
        rf::Log log(root.path / L"test.log");
        rf::Config config;
        Model model{root.path, {}, {}, root.path, config, log, true, false};
        test_selection(model);
        test_preferences(root.path, config, log);
        test_modes(root.path, log);
        if (argc >= 2) test_cbp_package(root.path, fs::absolute(argv[1]), log);
        if (argc == 3) test_managed_pair(root.path, fs::absolute(argv[1]), fs::absolute(argv[2]), log);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
