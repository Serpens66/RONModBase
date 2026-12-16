#include "core/platform.hpp"
#include "core/plugins.hpp"
#include "core/workshop_plan.hpp"
#include "mods/mod_settings.hpp"
#include "mods/mod_settings_paths.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void exercise(const std::filesystem::path& dll, rf::Log& log, rf::WorkshopOptionMode mode,
              bool expected_option, std::string_view local_settings,
              std::string_view expected_error = {}, std::uint32_t package = 1) {
    auto config = rf::parse_config(local_settings);
    rf::FeatureSnapshot snapshot(config);
    rf::NativePlugins plugins(dll, dll.parent_path() / "profile.ini", dll.parent_path(),
                              dll.parent_path() / "workshop-plan.log", 0, 0);
    rf::WorkshopPlan plan;
    plan.plugin_count = plan.option_count = 1;
    auto& plugin = plan.plugins.front();
    const auto directory = dll.parent_path().wstring();
    require(directory.size() < std::size(plugin.directory), "Fixture path too long");
    std::ranges::copy(directory, plugin.directory);
    std::ranges::copy(std::string_view("fixture_plugin"), plugin.id);
    plugin.package = 1;

    auto& option = plan.options.front();
    std::ranges::copy(std::string_view("fixture_option"), option.id);
    option.mode = mode;
    option.package = package;
    try {
        plugins.prepare(config, snapshot, log, true, &plan);
    } catch (const std::runtime_error& error) {
        if (!expected_error.empty() && std::string_view(error.what()).contains(expected_error)) return;
        throw;
    }
    require(expected_error.empty(), "Host accepted an invalid Workshop option");
    plugins.start(log);
    require(snapshot.status("fixture_option") == static_cast<std::uint32_t>(expected_option ? RF_FEATURE_ACTIVE : RF_FEATURE_OFF),
            "Workshop option did not take effect");
    require(snapshot.status("fixture_plugin") == RF_FEATURE_ACTIVE, "Workshop plugin did not start");
}

void exercise_managed_settings(const std::filesystem::path& dll, rf::Log& log) {
    namespace fs = std::filesystem;
    struct TestFiles {
        fs::path directory;
        bool created{};
        ~TestFiles() {
            if (!created) return;
            std::error_code error;
            fs::remove(directory / "settings_example.settings.xml", error);
            fs::remove(directory / "settings_example.dll", error);
            fs::remove(directory, error);
        }
    } files{dll.parent_path() / ("managed-settings-" + std::to_string(GetCurrentProcessId()))};
    files.created = fs::create_directory(files.directory);
    require(files.created, "Could not create managed settings fixture directory");
    const auto plugin_path = files.directory / dll.filename();
    const auto manifest = files.directory / "settings_example.settings.xml";
    fs::copy_file(dll, plugin_path);
    {
        std::ofstream output(manifest, std::ios::binary);
        output << "<SETTINGS format=\"1\" id=\"fixture.managed\" plugin=\"settings_example\">"
                  "<OPTION id=\"startup_value\" name=\"Value\" type=\"integer\" default=\"23\" min=\"1\" max=\"60\" "
                  "step=\"1\" scope=\"startup\" networkMode=\"1\" requiresFeature=\"settings_example_shared\"/></SETTINGS>";
        output.close();
        require(static_cast<bool>(output), "Could not write managed settings fixture manifest");
    }
    for (const bool enabled : {false, true}) {
        auto config = rf::parse_config("");
        rf::FeatureSnapshot snapshot(config);
        rf::NativePlugins plugins(plugin_path, files.directory / "test-profile.ini", files.directory,
                                  dll.parent_path() / "workshop-plan.log", 0, 0);
        rf::WorkshopPlan plan;
        plan.plugin_count = plan.option_count = 1;
        const auto directory = files.directory.wstring();
        require(directory.size() < std::size(plan.plugins[0].directory), "Managed fixture directory is too long");
        std::ranges::copy(directory, plan.plugins[0].directory);
        std::ranges::copy(std::string_view("settings_example"), plan.plugins[0].id);
        plan.plugins[0].package = 1;
        std::ranges::copy(std::string_view("settings_example_shared"), plan.options[0].id);
        plan.options[0].package = 1;
        plan.options[0].mode = enabled ? rf::WorkshopOptionMode::launcher_enabled : rf::WorkshopOptionMode::launcher_disabled;
        plugins.prepare(config, snapshot, log, true, &plan);
        plugins.start(log);
        RONModBaseLoadedPluginSettingsV2 loaded{};
        require(plugins.settings_editor(0, loaded) && loaded.manifest_path && fs::path(loaded.manifest_path) == manifest,
            "The staged package definition must also be available to the native settings editor");
        const auto gameplay = plugins.gameplay_plugins();
        if (enabled)
            require(gameplay.size() == 1 && gameplay.front().configuration ==
                "settings_example_shared\nsetting:startup_value=23\nengine:simulation_sdk=2\n",
                "The effective shared feature carries its typed value and shared simulation SDK revision");
        else
            require(gameplay.empty(), "Neither a shared setting nor the SDK revision may promote a local plugin with its feature off");
    }
}

void exercise_growth_memory_fingerprint(const std::filesystem::path& dll, rf::Log& log) {
    namespace fs = std::filesystem;
    constexpr std::string_view plugin_id = "fixture_growth_settings";
    constexpr std::string_view feature_id = "new_worlds_ai_land_army_growth";
    struct TestFiles {
        fs::path directory;
        bool created{};
        ~TestFiles() {
            if (!created) return;
            std::error_code error;
            const auto presets = directory / "settings" / "presets" / "native" / "fixture_growth_settings";
            fs::remove(presets / "package-fixture.growth.ini", error);
            fs::remove(presets, error);
            fs::remove(presets.parent_path(), error);
            fs::remove(presets.parent_path().parent_path(), error);
            fs::remove(directory / "settings", error);
            fs::remove(directory / "fixture_growth_settings.settings.xml", error);
            fs::remove(directory / "fixture_growth_settings.dll", error);
            fs::remove(directory, error);
        }
    } files{dll.parent_path() / ("managed-growth-settings-" + std::to_string(GetCurrentProcessId()))};
    files.created = fs::create_directory(files.directory);
    require(files.created, "Could not create managed growth setting fixture directory");
    const auto dll_copy = files.directory / dll.filename();
    const auto manifest_path = files.directory / "fixture_growth_settings.settings.xml";
    const auto profile = files.directory / "profile.ini";
    fs::copy_file(dll, dll_copy);
    {
        // Same option ID, numerical range and feature dependency as the managed New Worlds package.
        std::ofstream output(manifest_path, std::ios::binary);
        output << "<SETTINGS format=\"1\" id=\"fixture.growth\" plugin=\"" << plugin_id << "\">"
                  "<OPTION id=\"memory_mb\" name=\"Limit\" type=\"integer\" default=\"3200\" min=\"1500\" max=\"3900\" "
                  "step=\"1\" scope=\"startup\" networkMode=\"1\" requiresFeature=\"" << feature_id << "\"/></SETTINGS>";
        output.close();
        require(static_cast<bool>(output), "Could not write managed growth settings fixture manifest");
    }
    const auto manifest = rf::mod_settings::load_manifest(manifest_path);
    rf::WorkshopPlan plan;
    plan.plugin_count = plan.option_count = 1;
    const auto directory = files.directory.wstring();
    require(directory.size() < std::size(plan.plugins[0].directory), "Managed growth fixture directory is too long");
    std::ranges::copy(directory, plan.plugins[0].directory);
    std::ranges::copy(plugin_id, plan.plugins[0].id);
    std::ranges::copy(feature_id, plan.options[0].id);
    plan.plugins[0].package = plan.options[0].package = 1;

    const auto measure_fingerprint = [&](bool enabled, std::string threshold) {
        rf::mod_settings::save_preset(manifest, rf::mod_settings::preset_directory(profile, plugin_id),
                                    {{"memory_mb", threshold}});
        auto config = rf::parse_config("");
        rf::FeatureSnapshot snapshot(config);
        rf::NativePlugins plugins(dll_copy, profile, files.directory, dll.parent_path() / "workshop-plan.log", 0, 0);
        plan.options[0].mode = enabled ? rf::WorkshopOptionMode::launcher_enabled : rf::WorkshopOptionMode::launcher_disabled;
        plugins.prepare(config, snapshot, log, true, &plan);
        plugins.start(log);
        const auto gameplay = plugins.gameplay_plugins();
        if (enabled) {
            require(gameplay.size() == 1 && gameplay.front().configuration ==
                std::string(feature_id) + "\nsetting:memory_mb=" + threshold + "\nengine:simulation_sdk=2\n",
                "Active growth must carry the effective memory threshold in its required inventory");
        } else {
            require(gameplay.empty(), "Inactive growth and its memory setting cannot promote a local plugin");
        }
        return rf::mods::gameplay_installation_fingerprint({}, gameplay);
    };
    const auto active_default = measure_fingerprint(true, "3200");
    const auto active_changed = measure_fingerprint(true, "1500");
    const auto inactive_default = measure_fingerprint(false, "3200");
    const auto inactive_changed = measure_fingerprint(false, "1500");
    require(active_default != active_changed && inactive_default == inactive_changed,
        "Changing only memory_mb must affect the fingerprint only while growth is active");
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        if (argc != 4) throw std::runtime_error("Expected fixture plugin paths");
        const auto dll = std::filesystem::absolute(argv[1]);
        rf::Log log(dll.parent_path() / "workshop-plan.log");
        using enum rf::WorkshopOptionMode;
        constexpr auto profile_on = "[fixes]\nfixture_option=true\n";
        constexpr auto profile_off = "[fixes]\nfixture_option=false\n";
        exercise(dll, log, package_enabled, true, "");
        exercise(dll, log, package_enabled, false, profile_off);
        exercise(dll, log, package_disabled, true, profile_on);
        exercise(dll, log, launcher_disabled, false, profile_on);
        exercise(dll, log, launcher_enabled, true, profile_off);
        exercise(dll, log, launcher_enabled, false, "", "does not own option", 2);
        exercise(dll, log, static_cast<rf::WorkshopOptionMode>(4), false, "",
                 "Invalid or duplicate Workshop plugin option");
        exercise_managed_settings(std::filesystem::absolute(argv[2]), log);
        exercise_growth_memory_fingerprint(std::filesystem::absolute(argv[3]), log);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
