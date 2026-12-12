#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace rf::multiplayer_fingerprint {

struct DeclaredPackage {
    std::string id;
    std::filesystem::path root;
};

// Call only during the verified visible SetupWin tick on the game thread.
void lobby_notice(std::uint32_t rise, std::wstring_view text);

// Project the native resolver's admitted declared packages in precedence
// order, plus the native registration and eligibility for each declaration.
// The game parameter is the game directory or the path to its executable.
std::string effective_package_order(std::uint32_t rise, const std::filesystem::path& game,
                                    std::span<const DeclaredPackage> packages, bool additive_mods = false);

}
