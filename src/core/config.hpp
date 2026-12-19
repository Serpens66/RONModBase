#pragma once
#include "automatic_scripts.hpp"
#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <vector>
#include <string>
#include <string_view>
namespace rf {
struct Config {
    Config();
    std::map<std::string,std::string,std::less<>> planned_labels, planned_values, planned_reasons, planned_settings;
    std::set<std::string,std::less<>> planned_required, planned_bundled;
    std::vector<std::string> planned_order;
    automatic_scripts::Order bhs_order;
    std::map<std::string,std::set<std::string>> planned_dependencies;
    bool large_address_aware{}; // Launcher selection, not an in-process patch.
    std::map<std::string, bool, std::less<>> fixes;
    std::map<std::string, bool, std::less<>> plugins;
    bool enabled(std::string_view id) const;
};
Config parse_config(std::string_view text);
Config load_config(const std::filesystem::path& path);
}
