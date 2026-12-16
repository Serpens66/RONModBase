#pragma once

#include "package_set.hpp"

namespace rf::mods {

// Scope the automatic lobby inventory to declared networked installations
// and their dependency closure. The selected engine content is separate.
PackageSet inspect_installed_packages(std::span<const std::filesystem::path> mods_roots,
                                      std::span<const std::filesystem::path> workshop_roots);
// Metadata-only discovery; does not hash every installed asset.
bool has_installed_native_requirements(std::span<const std::filesystem::path> mods_roots,
                                      std::span<const std::filesystem::path> workshop_roots);
std::vector<std::filesystem::path> steam_workshop_roots(const std::filesystem::path& game_root);

}
