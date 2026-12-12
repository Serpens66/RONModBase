#include "core/platform.hpp"
#include "core/plugins.hpp"
#include "core/workshop_plan.hpp"
#include <algorithm>
#include <iostream>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void exercise(const std::filesystem::path& dll, rf::Log& log, bool valid,
              bool expected_option, std::string_view local_settings) {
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
    option.enabled = 1;
    option.package = valid ? 1 : 2;
    try {
        plugins.prepare(config, snapshot, log, true, &plan);
    } catch (const std::runtime_error& error) {
        if (!valid && std::string_view(error.what()).contains("does not own option")) return;
        throw;
    }
    require(valid, "Host accepted a Workshop option owned by another package");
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
        exercise(dll, log, false, false, "");
        exercise(dll, log, true, true, "");
        exercise(dll, log, true, false, "[fixes]\nfixture_option=false\n");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
