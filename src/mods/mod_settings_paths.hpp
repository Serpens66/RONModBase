#pragma once

#include <filesystem>
#include <string_view>

namespace rf::mod_settings {
inline std::filesystem::path preset_directory(const std::filesystem::path& profile, std::string_view plugin) {
    const auto root = profile.parent_path() / L"settings" / L"presets";
    return plugin.empty() ? root : root / L"native" / plugin;
}
inline std::filesystem::path native_manifest(const std::filesystem::path& profile, std::string_view plugin) {
    return profile.parent_path() / L"settings" / L"plugins" / plugin / L"ronmodbase-settings.xml";
}
}
