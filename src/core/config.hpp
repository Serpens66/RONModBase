#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
namespace rf {
struct Config {
    Config();
    bool large_address_aware{}; // Launcher selection, not an in-process patch.
    std::map<std::string, bool, std::less<>> fixes;
    std::map<std::string, bool, std::less<>> plugins;
    std::map<std::string, std::int32_t, std::less<>> plugin_priority;
    std::int32_t priority(std::string_view id) const;
    bool enabled(std::string_view id) const;
};
Config parse_config(std::string_view text);
Config load_config(const std::filesystem::path& path);
}
