#pragma once

#include <filesystem>
#include <windows.h>

namespace rf::mod_settings {
void edit_settings(HWND owner, const std::filesystem::path& game,
                   const std::filesystem::path& profile, const std::filesystem::path& selection);
}
