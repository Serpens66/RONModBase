#pragma once
#include "mod_settings_render.hpp"

namespace rf::mod_settings {

struct VirtualRendered {
    PackageFiles files;
    std::string source_digest;
    std::string digest;
};

// Keys use canonical package-relative Windows paths, including the language
// suffix when present. Unbound assets stay in their original package.
VirtualRendered render_virtual_package(const std::filesystem::path& package, const Manifest& manifest,
                                       const Values& values = {});

// Recheck the same inputs without parsing XML or rebuilding any outputs.
std::string virtual_source_digest(const std::filesystem::path& package, const Manifest& manifest);

}
