#pragma once
#include "mod_settings_render.hpp"

namespace rf::mod_settings {

// Assets before export-only renaming and metadata generation. Only paths in
// rendered are bound to options. Keep the remaining files for the legacy export.
struct PreparedPackage {
    PackageFiles files;
    std::vector<std::filesystem::path> rendered;
    Values bound_values;
    additive_mods::NetworkMode network_mode{};
    std::string settings;
    std::string source_digest;
    std::string digest;
};

PreparedPackage prepare_package(const std::filesystem::path& source, const Manifest& manifest,
                                const Values& values = {});

std::filesystem::path deploy_configured_package(const std::filesystem::path& game,
    const std::filesystem::path& source, const Manifest& manifest, const Values& values);
}
