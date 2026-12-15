#pragma once

#include "mod_settings.hpp"
#include <functional>
#include <windows.h>

namespace rf::mod_settings {

struct LoadedNativeSettings {
    std::string id;
    std::filesystem::path manifest;
};

std::vector<LoadedNativeSettings> loaded_native_settings_plugins();

// Returns false for a plugin without an available custom editor. The caller
// can then show the standard editor with the same manifest and preset.
bool edit_custom_native_settings(HWND owner, const Manifest& manifest, const Values& values,
                                 const std::function<void(const Values&)>& save);

}
