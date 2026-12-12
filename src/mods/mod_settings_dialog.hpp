#pragma once

#include <filesystem>
#include <windows.h>

namespace rf::mod_settings {
bool has_package_settings(const std::filesystem::path& selection) noexcept;
bool has_native_settings(const std::filesystem::path& profile) noexcept;
void edit_package_settings(HWND owner, const std::filesystem::path& game,
                           const std::filesystem::path& profile, const std::filesystem::path& selection);
void edit_native_settings(HWND owner, const std::filesystem::path& game, const std::filesystem::path& profile);
}
