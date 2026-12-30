#pragma once

#include "mod_settings.hpp"

namespace rf::mod_settings {

struct PackagePathLess {
    bool operator()(const std::filesystem::path& left, const std::filesystem::path& right) const noexcept;
};
using PackageFiles = std::map<std::filesystem::path, std::string, PackagePathLess>;

struct Artifact {
    std::filesystem::path relative_path;
    std::string bytes;
};

// A snapshot uses package-relative paths with Windows separators. A missing input
// is an error, never a request to read a potentially newer file from disk.
struct RenderRequest {
    const PackageFiles& sources;
    const Manifest& manifest;
    const Values& values;
};

std::string read_package_asset(const std::filesystem::path& root, const std::filesystem::path& file,
                               std::uintmax_t maximum_size);
std::vector<Artifact> render_artifacts(const RenderRequest& request);

// Materialize from package-owned originals. This call leaves every input untouched.
std::vector<Artifact> render_artifacts(const std::filesystem::path& package_root,
                                       const Manifest& manifest, const Values& values = {});

}
