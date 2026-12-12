#pragma once
#include "mod_settings.hpp"

namespace rf::mod_settings {
std::filesystem::path deploy_configured_package(const std::filesystem::path& game,
    const std::filesystem::path& source, const Manifest& manifest, const Values& values);
}
