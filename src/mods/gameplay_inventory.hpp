#pragma once

#include "package_set.hpp"
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rf::mods {

struct NativeGameplayPlugin {
    std::string id;
    std::string version;
    std::filesystem::path path;
    std::string configuration;
    // Internal admission metadata. The lobby v2 digest already includes the DLL ID.
    bool active_required_id{};
};

// Private startup binding for the two built-in package readers. A local DLL
// may have required settings or services, so roster membership alone is insufficient.
using ActiveRequiredId = bool (__stdcall *)(void*, const char*) noexcept;
using BindRequiredIds = void (__stdcall *)(ActiveRequiredId) noexcept;
inline ActiveRequiredId active_required_id{};

std::vector<std::string> effective_native_features(std::span<const NativeGameplayPlugin> plugins);

struct DeclaredGameplayPackage {
    std::string id;
    std::filesystem::path root;
};

struct GameplayInventory {
    std::string installed;
    std::string supplement;
    std::vector<DeclaredGameplayPackage> packages;
    // Immutable effective REQUIRED feature IDs from accepted native startup declarations.
    std::vector<std::string> native_features;
};

struct NativeGameplayDigest {
    std::string id;
    std::string version;
    std::string file_sha256;
    std::string contract_sha256;
};

struct GameplayInventoryDetails {
    PackageSet declared;
    std::vector<NativeGameplayDigest> natives;
};

// Reads the declared installation and the supplemental snapshot beside the active profile.
// The native plugin records must come from the host after effective feature selection.
// A nonempty executable_sha256 is the actual already-validated game hash, never a setting:
// the exact LAA-only variant is required inventory; Stock retains its protocol digest.
GameplayInventory inspect_gameplay_inventory(const std::filesystem::path& game_root,
                                              const std::filesystem::path& profile,
                                              std::span<const std::filesystem::path> workshop_roots,
                                              std::span<const NativeGameplayPlugin> plugins,
                                              GameplayInventoryDetails* details = nullptr,
                                              std::string_view executable_sha256 = {});

// Precedence for native callbacks is carried by the accepted configuration
// supplied by the host. Discovery order and absolute install paths are local.
std::string gameplay_installation_fingerprint(std::string_view declared_packages_sha256,
                                               std::span<const NativeGameplayPlugin> plugins,
                                               std::vector<NativeGameplayDigest>* details = nullptr);

std::string effective_gameplay_fingerprint(const GameplayInventory& inventory,
                                           std::string_view package_registration,
                                           std::string_view active_packages_sha256);

}
