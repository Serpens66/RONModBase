#include "gameplay_inventory.hpp"

#include "core/platform.hpp"
#include "installed_packages.hpp"
#include "session_snapshot.hpp"
#include <algorithm>
#include <array>
#include <ranges>
#include <utility>

namespace rf::mods {
namespace {

void append_field(std::string& text, std::string_view value) {
    text += std::to_string(value.size());
    text.push_back(':');
    text.append(value);
}

std::string hash_text(std::string_view text) {
    return sha256({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
}

}

std::string gameplay_installation_fingerprint(std::string_view declared_packages_sha256,
                                               std::span<const NativeGameplayPlugin> plugins,
                                               std::vector<NativeGameplayDigest>* details) {
    std::vector<const NativeGameplayPlugin*> sorted;
    sorted.reserve(plugins.size());
    for (const auto& plugin : plugins) sorted.push_back(&plugin);
    std::ranges::sort(sorted, {}, [](const NativeGameplayPlugin* plugin) { return std::string_view(plugin->id); });

    // Keep the existing session protocol's serialization stable.
    std::string declaration = "RONModBase required installation v2 ";
    declaration.append(declared_packages_sha256);
    for (const auto* plugin : sorted) {
        append_field(declaration, plugin->id);
        append_field(declaration, plugin->version);
        auto digest = stable_file_sha256(plugin->path);
        declaration += digest;
        append_field(declaration, plugin->configuration);
        if (details) {
            std::string contract;
            append_field(contract, plugin->version);
            append_field(contract, digest);
            append_field(contract, plugin->configuration);
            details->push_back({plugin->id, plugin->version, std::move(digest), hash_text(contract)});
        }
    }
    return hash_text(declaration);
}

GameplayInventory inspect_gameplay_inventory(const std::filesystem::path& game_root,
                                              const std::filesystem::path& profile,
                                              std::span<const std::filesystem::path> workshop_roots,
                                              std::span<const NativeGameplayPlugin> plugins,
                                              GameplayInventoryDetails* details) {
    auto declared = inspect_installed_packages(std::array{game_root / L"mods"}, workshop_roots);
    GameplayInventory inventory;
    GameplayInventoryDetails report;
    inventory.installed = gameplay_installation_fingerprint(
        declared.network_sha256, plugins, details ? &report.natives : nullptr);
    for (const auto& package : declared.packages)
        if (package.metadata.network_mode == additive_mods::NetworkMode::networked)
            inventory.packages.push_back({package.metadata.id, package.root.lexically_normal()});
    auto snapshot = profile;
    snapshot.replace_extension(L".ronmods");
    if (std::filesystem::exists(snapshot)) inventory.supplement = gameplay_fingerprint(load_snapshot(snapshot));
    if (details) {
        report.declared = std::move(declared);
        *details = std::move(report);
    }
    return inventory;
}

std::string effective_gameplay_fingerprint(const GameplayInventory& inventory,
                                           std::string_view package_registration,
                                           std::string_view active_packages_sha256) {
    std::string effective = inventory.installed;
    append_field(effective, inventory.supplement);
    append_field(effective, package_registration);
    append_field(effective, active_packages_sha256);
    return hash_text(effective);
}

}
