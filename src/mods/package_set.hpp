#pragma once

#include "fixes/additive_mods/rules.hpp"
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace rf::mods {

struct PackageFile {
    std::string relative_path;
    std::uintmax_t size;
    std::string sha256;
};

struct Package {
    std::filesystem::path root;
    additive_mods::ModMetadata metadata;
    std::vector<PackageFile> files;
    std::string payload_sha256;
};

struct PackageOverlap {
    std::string relative_path;
    // Provider IDs in the explicit selection order.
    std::vector<std::string> package_ids;
};

struct PackageSet {
    std::vector<Package> packages;
    std::vector<PackageOverlap> overlaps;
    std::string network_sha256;
};

// Inspects an explicit, ordered selection. No engine state or package
// activation is inferred from this report.
PackageSet inspect_package_set(std::span<const std::filesystem::path> roots);
// Rebuilds derived data from a captured inventory without touching the disk.
void finalize_package_set(PackageSet& set);
std::vector<std::string> compare_package_sets(const PackageSet& local, const PackageSet& peer);

struct PackageFingerprintItem {
    std::string id;
    std::string digest;
};

std::vector<PackageFingerprintItem> installed_package_fingerprints(const PackageSet& packages);

struct ActivePackage {
    std::filesystem::path root;
    std::uint64_t workshop_id{};
    bool operator==(const ActivePackage&) const = default;
};

// Packages are supplied in native precedence order. A resolved package with no
// sidecar is required by default. Local packages are omitted from this digest.
struct ActiveXmlLoader {
    std::filesystem::path game_root;
    std::string language;
    bool available{};
    std::vector<std::string> native_features;
    bool native_features_available{};
    bool additive_rules{true};
};
std::string active_packages_fingerprint(std::span<const ActivePackage> packages,
                                        std::vector<PackageFingerprintItem>* items = nullptr,
                                        const ActiveXmlLoader* loader = nullptr);

// A package explicitly selected in a replay can affect gameplay even if its
// metadata marks its ordinary use as client-side.
std::string selected_package_fingerprint(const ActivePackage& package, const ActiveXmlLoader& loader);

}
