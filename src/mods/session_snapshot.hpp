#pragma once

#include "package_set.hpp"
#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rf::mods {

// Caller-supplied report for a session, save or replay. It describes selected
// inputs and can be compared without reading or changing the game artifact.
struct SessionSnapshot {
    PackageSet packages;
    std::string context;
    std::map<std::string, std::string> gameplay_settings;
    std::map<std::string, std::string> files_sha256;
    std::map<std::string, std::string> features;
    std::optional<std::string> artifact_sha256;
};

inline constexpr std::size_t session_snapshot_max_bytes = 16 * 1024 * 1024;

std::string serialize_snapshot(const SessionSnapshot& snapshot);
SessionSnapshot parse_snapshot(std::string_view text);
SessionSnapshot load_snapshot(const std::filesystem::path& path);
// Hashes the declared gameplay inputs, including networked package order.
// Presentation packages and the separate save/replay attachment are excluded.
std::string gameplay_fingerprint(const SessionSnapshot& snapshot);
std::vector<std::string> compare_snapshots(const SessionSnapshot& local,
                                           const SessionSnapshot& peer);

}
