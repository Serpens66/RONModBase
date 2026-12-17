#pragma once
#include "mod_settings.hpp"

#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <windows.h>

namespace rf { struct Config; }

namespace rf::mod_settings {
bool has_package_settings(const std::filesystem::path& selection) noexcept;
bool has_native_settings(const std::filesystem::path& profile) noexcept;
void edit_package_settings(HWND owner, const std::filesystem::path& game,
                           const std::filesystem::path& profile, const std::filesystem::path& selection);
void edit_native_settings(HWND owner, const std::filesystem::path& game, const std::filesystem::path& profile);

struct StartupSwitch {
    std::string id;
    std::wstring name, help;
    bool package_default{}, selected{}, inherited{};
};

struct StartupSwitchEdits {
    std::map<std::string, bool, std::less<>> changes;
    bool reset{};
};

// Save returns the edited overrides. Reset uses inherited profile/package values
// and is only persisted if the player subsequently saves.
std::optional<StartupSwitchEdits> edit_startup_switches(HWND owner, std::wstring_view package_name,
    std::span<const StartupSwitch> switches, bool german);
std::vector<std::string> configured_native_plugins(const std::filesystem::path& profile, const Config& config);
void edit_configured_native_settings(HWND owner, const std::filesystem::path& profile,
    std::span<const std::string> plugins, bool german, DraftValues* draft = nullptr);
void edit_managed_native_settings(HWND owner, const std::filesystem::path& profile,
    const std::filesystem::path& manifest, std::string_view plugin, bool german, DraftValues* draft = nullptr,
    std::wstring_view title = {});
}
