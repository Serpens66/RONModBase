#pragma once

#include "core/platform.hpp"
#include "feature_rules.hpp"
#include <cstdint>
#include <map>
#include <optional>

namespace rf::workshop {
inline constexpr wchar_t manifest_name[] = L"ronmodbase-workshop.ini";
inline constexpr wchar_t local_manifest_name[] = L"ronmodbase-mod.ini";

struct FeatureCapability {
    std::string capability, mode;
};

struct Package {
    std::string item_id, id, version, digest;
    std::string name, github, homepage;
    std::vector<std::string> requires_ids, conflicts;
    bool local{};
    std::filesystem::path source;
    std::uint32_t game_build{}, sdk_abi{};
    std::map<std::string, bool, std::less<>> plugins, fixes;
    std::vector<std::string> dlls;
    std::map<std::string, std::filesystem::path, std::less<>> native_settings;
    std::map<std::string, FeatureCapability, std::less<>> claims, prerequisites;

    std::string author, description, description_de;
    std::map<std::string, Rule, std::less<>> rules;
    std::map<std::string, std::string, std::less<>> minimum_versions;
    bool compatible() const noexcept;
};

class StagedPackage {
    std::vector<rf::Handle> directories_, files_;
    std::filesystem::path directory_;
    std::vector<std::filesystem::path> created_files_, created_directories_;
    void cleanup() noexcept;
    friend StagedPackage stage(const Package&, const std::filesystem::path&);
public:
    std::filesystem::path plugins;
    StagedPackage() = default;
    StagedPackage(const StagedPackage&) = delete;
    StagedPackage& operator=(const StagedPackage&) = delete;
    StagedPackage(StagedPackage&&) noexcept;
    StagedPackage& operator=(StagedPackage&&) = delete;
    ~StagedPackage();
};

// These operations parse and hash files, but never execute package code.
std::optional<Package> inspect(const std::string& item_id, const std::filesystem::path& item_root);
std::optional<Package> inspect_local(const std::filesystem::path& root);
bool is_approved(const Package& package, const std::filesystem::path& state_root);
void approve(const Package& package, const std::filesystem::path& state_root);
void revoke(std::string_view item_id, const std::filesystem::path& state_root);
StagedPackage stage(const Package& package, const std::filesystem::path& state_root);
}
