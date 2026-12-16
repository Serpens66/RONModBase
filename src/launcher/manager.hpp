#pragma once

#include "workshop.hpp"

namespace rf {
bool manage_mods(const std::filesystem::path& installation, const std::filesystem::path& game,
                 const std::filesystem::path& log_path, const std::filesystem::path& profile, const Config& config, Log& log,
                 bool no_workshop, std::wstring_view failure, Handle& guard, WorkshopSession& session, bool& large_address_aware);
}
