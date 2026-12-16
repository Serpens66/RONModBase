#pragma once
#include "config.hpp"
#include <RoNFixes/feature_status.h>
#include <algorithm>
#include <array>
#include <stdexcept>

namespace rf {
inline constexpr std::string_view replay_archive_feature = "replay_archive";
inline constexpr std::string_view simulation_commands_feature = "simulation_commands";
inline constexpr std::array<std::string_view, 8> features{
    "additive_mods", "game_restart", "local_mod_scripts", "local_mod_startup",
    "mod_observation", "mod_settings", "multiplayer_fingerprint", "multiplayer_mod_acquisition"
};

inline constexpr bool valid_feature_id(std::string_view id) noexcept {
    return !id.empty() && id.size() <= RONFIXES_FEATURE_ID_MAX_BYTES &&
        std::ranges::all_of(id, [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        });
}

inline constexpr std::string_view fix_plugin(std::string_view id) noexcept {
    if (id == RONMODBASE_NATIVE_DATA_REQUIREMENTS_V1_FEATURE || id == "mod_observation" || id == "mod_settings" || id == "additive_mods") return "mod_content";
    return id;
}

inline constexpr bool is_fix_plugin(std::string_view id) noexcept {
    return id == "mod_content" || id == RONMODBASE_NATIVE_DATA_REQUIREMENTS_V1_FEATURE ||
        (std::ranges::find(features, id) != features.end() && fix_plugin(id) == id);
}

class FeatureSnapshot {
    std::map<std::string, std::uint32_t, std::less<>> states_;
public:
    FeatureSnapshot() = default;
    explicit FeatureSnapshot(const Config& config) {
        for (const auto& [id, enabled] : config.fixes)
            set(id, enabled ? RF_FEATURE_UNAVAILABLE : RF_FEATURE_OFF);
    }

    void set(std::string_view id, std::uint32_t status) {
        states_.insert_or_assign(std::string(id), status);
    }

    std::uint32_t status(std::string_view id) const noexcept {
        const auto entry = states_.find(id);
        return entry == states_.end() ? RF_FEATURE_UNKNOWN : entry->second;
    }
};
}
