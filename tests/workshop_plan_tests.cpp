#include "core/platform.hpp"
#include "core/plugins.hpp"
#include "core/workshop_plan.hpp"
#include <algorithm>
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
}

int wmain(int argc, wchar_t** argv) {
    try {
        if (argc != 2) throw std::runtime_error("Expected installed fixture plugin path");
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
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
