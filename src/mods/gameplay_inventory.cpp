#include "gameplay_inventory.hpp"

#include "core/platform.hpp"
#include "core/features.hpp"
#include "game/ee2024/build.hpp"
#include <stdexcept>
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

std::vector<std::string> effective_native_features(std::span<const NativeGameplayPlugin> plugins) {
    std::vector<std::string> result;
    for (const auto& plugin : plugins) {
        if (plugin.active_required_id && plugin.id.size() <= 63 && valid_feature_id(plugin.id))
            result.push_back(plugin.id);
        std::string_view declaration = plugin.configuration;
        while (!declaration.empty()) {
            const auto end = declaration.find('\n');
            const auto id = declaration.substr(0,end);
            if (id.size() <= 63 && valid_feature_id(id)) result.emplace_back(id);
            if (end == declaration.npos) break;
            declaration.remove_prefix(end+1);
        }
    }
    std::ranges::sort(result);
    result.erase(std::unique(result.begin(),result.end()),
        result.end());
    return result;
}

GameplayInventory inspect_gameplay_inventory(const std::filesystem::path& game_root,
                                              const std::filesystem::path& profile,
                                              std::span<const std::filesystem::path> workshop_roots,
                                              std::span<const NativeGameplayPlugin> plugins,
                                              GameplayInventoryDetails* details, std::string_view executable_sha256) {
    auto declared = inspect_installed_packages(std::array{game_root / L"mods"}, workshop_roots);
    GameplayInventory inventory;
    inventory.native_features = effective_native_features(plugins);
    GameplayInventoryDetails report;
    inventory.installed = gameplay_installation_fingerprint(
        declared.network_sha256, plugins, details ? &report.natives : nullptr);
    if (!executable_sha256.empty() && executable_sha256 != ee2024_hash && executable_sha256 != ee2024_laa_hash)
        throw std::runtime_error("Unsupported executable identity in gameplay inventory");
    // Keep Stock's existing protocol stable; LAA is an explicit required engine variant.
    if (executable_sha256 == ee2024_laa_hash)
        inventory.installed = hash_text("RONModBase engine large_address_aware v1 " + inventory.installed +
            " " + std::string(executable_sha256));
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
