#pragma once

#include "workshop.hpp"

namespace rf {
namespace manager {
bool recovery_launch() noexcept;
bool recovery_intervened() noexcept;
// Caller must first verify the owned child's clean, requested process change.
bool authorize_handoff();
void begin_monitored_launch();
void finish_monitored_launch(DWORD exit_code, bool confirmed);
}
bool manage_mods(const std::filesystem::path& installation, const std::filesystem::path& game,
                 const std::filesystem::path& log_path, const std::filesystem::path& profile, const Config& config, Log& log,
                 bool no_workshop, std::wstring_view failure, Handle& guard, WorkshopSession& session, bool& large_address_aware);
}
