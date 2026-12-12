#pragma once

#include "rules.hpp"
#include <windows.h>
#include <filesystem>
#include <span>

namespace rf::additive_mods {

struct ModSource {
    std::filesystem::path directory;
    ModMetadata metadata;
};

bool show_combination_dialog(HWND owner, const std::filesystem::path& game_root,
                             std::span<const ModSource> mods);
void show_details_dialog(HWND owner, const ModMetadata& mod);

}
