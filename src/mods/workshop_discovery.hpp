#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rf {
class Log;

namespace workshop {
struct InstalledItem {
    std::string id;
    std::filesystem::path folder;
};

// Legacy SteamUGC009 state flags. An installed copy can still be outdated.
bool install_ready(std::uint32_t state) noexcept;
std::optional<InstalledItem> item_from_install_path(std::uint64_t id, std::string_view path);

// An empty list means Steam confirmed that no subscribed copy is ready.
// Unavailable or mismatched Steam context throws so callers can distinguish it.
std::vector<InstalledItem> discover(const std::filesystem::path& game_exe, Log& log);
}
}
