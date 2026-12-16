#include "core/features.hpp"
#include <iostream>

int wmain(int argc, wchar_t** argv) {
    try {
        if (argc != 2) throw std::runtime_error("Expected the profile directory");
        const auto config = rf::load_config(std::filesystem::path(argv[1]) / "RONModBase.ini");
        const rf::FeatureSnapshot selected(config);
        if (!config.plugins.empty() || config.fixes.size() != rf::features.size())
            throw std::runtime_error("Base profile must only select platform features");
        for (auto id : rf::features) {
            const bool enabled = id == "game_restart" || id == "local_mod_startup" ||
                id == "local_mod_scripts" || id == "mod_settings" || id == "multiplayer_fingerprint";
            const auto expected = static_cast<std::uint32_t>(enabled ? RF_FEATURE_UNAVAILABLE : RF_FEATURE_OFF);
            if (selected.status(id) != expected)
                throw std::runtime_error("Unexpected standard status for " + std::string(id));
        }
        if (selected.status("farther_zoom") != RF_FEATURE_UNKNOWN)
            throw std::runtime_error("Base profile unexpectedly owns the camera feature");

        const auto options = rf::parse_config("[fixes]\nadditive_mods=true\n"
            "[plugins]\nmod_content=false\nlocal_mod_scripts=true\nconsumer=true\n");
        if (options.enabled("additive_mods") || !options.enabled("local_mod_scripts") ||
            !options.plugins.at("consumer"))
            throw std::runtime_error("Plugin selection did not preserve platform overrides and consumer activation");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
