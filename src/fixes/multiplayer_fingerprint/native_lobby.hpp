#pragma once

#include "mods/package_set.hpp"
#include "mods/gameplay_inventory.hpp"
#include "game/ee2024/replay_header.hpp"
#include <optional>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace rf { struct HookRequest; }

namespace rf::multiplayer_fingerprint {

using DeclaredPackage = mods::DeclaredGameplayPackage;

struct PackageProjection {
    std::string registration;
    std::vector<mods::ActivePackage> active;
    std::vector<std::uint32_t> active_registrations; // Local cache identity only.
    bool operator==(const PackageProjection&) const = default;
};

struct ReplayPackages {
    std::optional<mods::ActivePackage> game;
    std::optional<mods::ActivePackage> scenario;
};

// Resolve installed replay selections against the native registry before any
// native replay header load. The caller separately checks content and overlays.
ReplayPackages resolve_replay_packages(std::uint32_t rise, const std::filesystem::path& game,
                                       const replay_header::Selection& recorded, bool additive_mods);
std::string replay_packages_fingerprint(const ReplayPackages& packages, const mods::ActiveXmlLoader& loader);
// v15 ignores historical saved paths and retains current data; v16 applies its saved selections.
PackageProjection project_load_packages(std::uint32_t rise, const std::filesystem::path& game,
    const replay_header::Selection& saved, bool legacy_game_info, bool additive_mods);

// Predict registered package eligibility for the GameInfo replay header load.
// This reads the live gate for unloading and leaves the registry unchanged.
struct ReplayPackageProjection {
    ReplayPackages selected;
    PackageProjection effective;
};
ReplayPackageProjection project_replay_packages(std::uint32_t rise, const std::filesystem::path& game,
                                               std::span<const DeclaredPackage> packages,
                                               const replay_header::Selection& recorded, bool additive_mods);

// Call only during the verified visible SetupWin tick on the game thread.
void lobby_notice(std::uint32_t rise, std::wstring_view text);

// Replace the short status line while the native Quickmatch search is visible.
HookRequest quickmatch_notice_hook(std::uint32_t rise);
void set_quickmatch_notice(std::wstring text, std::wstring_view log_path = {});

// Copy the native resolver's admitted package roots in precedence order and
// the native registration state of explicitly declared required packages.
// The game parameter is the game directory or the path to its executable.
PackageProjection project_packages(std::uint32_t rise, const std::filesystem::path& game,
                                    std::span<const DeclaredPackage> packages, std::uint64_t game_mod,
                                    std::uint64_t scenario_mod, bool additive_mods);

// Measure the active package stack in the current game. Use only after the
// native selection has taken effect and on the game thread.
std::string current_gameplay_fingerprint(std::uint32_t rise, const mods::GameplayInventory& inventory,
                                         const mods::ActiveXmlLoader& loader, bool additive_mods);

}
