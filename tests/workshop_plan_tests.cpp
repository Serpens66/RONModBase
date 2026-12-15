#include "core/platform.hpp"
#include "core/plugins.hpp"
#include "core/workshop_plan.hpp"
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
                "settings_example_shared\nsetting:startup_value=23\n", "Only the effective feature should add its typed value");
        else
            require(gameplay.empty(), "A shared setting must not force a local plugin into the roster with its feature off");
    }
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        if (argc != 3) throw std::runtime_error("Expected fixture plugin paths");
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
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
