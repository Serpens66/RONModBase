#pragma once

#include "mods/package_set.hpp"
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace rf { struct HookRequest; }

namespace rf::multiplayer_fingerprint {

struct DeclaredPackage {
    std::string id;
    std::filesystem::path root;
};

struct PackageProjection {
    std::string registration;
    std::vector<mods::ActivePackage> active;
    std::vector<std::uint32_t> active_registrations; // Local cache identity only.
    bool operator==(const PackageProjection&) const = default;
};

// Call only during the verified visible SetupWin tick on the game thread.
void lobby_notice(std::uint32_t rise, std::wstring_view text);

// Replace the short status line while the native Quickmatch search is visible.
HookRequest quickmatch_notice_hook(std::uint32_t rise);
std::uint64_t set_quickmatch_notice(std::wstring text, std::wstring_view log_path = {});

// Copy the native resolver's admitted package roots in precedence order and
// the native registration state of explicitly declared required packages.
// The game parameter is the game directory or the path to its executable.
PackageProjection project_packages(std::uint32_t rise, const std::filesystem::path& game,
                                    std::span<const DeclaredPackage> packages, std::uint64_t game_mod,
                                    std::uint64_t scenario_mod, bool additive_mods);

}
