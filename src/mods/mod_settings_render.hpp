#pragma once

#include "mod_settings.hpp"

namespace rf::mod_settings {

struct Artifact {
    std::filesystem::path relative_path;
    std::string bytes;
};

// Materialize from package-owned originals. This call leaves every input untouched.
std::vector<Artifact> render_artifacts(const std::filesystem::path& package_root,
                                       const Manifest& manifest, const Values& values = {});

}
