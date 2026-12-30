#pragma once

#include "core/platform.hpp"
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

namespace rf::launcher {
inline void validate_lobby_id(std::wstring_view id) {
    constexpr std::wstring_view max_id = L"18446744073709551615";
    if (id.empty() || id.front() == L'0' || id.size() > max_id.size() ||
        (id.size() == max_id.size() && id > max_id) ||
        id.find_first_not_of(L"0123456789") != std::wstring_view::npos)
        throw std::runtime_error("Expected a positive decimal Steam lobby ID");
}

// Steam supplies the original command. The portable starter independently locates and verifies the game.
inline std::wstring steam_lobby(std::span<const std::wstring> args) {
    if (args.empty()) throw std::runtime_error("Missing Steam command");
    const auto name = std::filesystem::path(args.front()).filename().wstring();
    if (_wcsicmp(name.c_str(), L"riseofnations.exe") && _wcsicmp(name.c_str(), L"patriots.exe"))
        throw std::runtime_error("Expected the Rise of Nations Steam command");
    if (args.size() == 1) return {};
    if (args.size() != 3 || args[1] != L"+connect_lobby")
        throw std::runtime_error("Unsupported Steam launch arguments");
    validate_lobby_id(args[2]);
    return args[2];
}

// A duplicate owned by the child keeps the name occupied if the launcher exits early.
// Windows drops this non-inheritable handle with that process.
inline bool retain_installation_lock(HANDLE lock, HANDLE child) noexcept {
    HANDLE remote{};
    return DuplicateHandle(GetCurrentProcess(),lock,child,&remote,SYNCHRONIZE,FALSE,0)!=FALSE;
}

// A recovery launch never replays the invocation that may have caused the failure.
inline bool permit_handoff(unsigned code, bool confirmed, bool recovering, bool before_import) noexcept {
    return code==8008 && confirmed && !recovering && before_import;
}

inline std::wstring game_command(std::wstring_view exe, std::span<const std::wstring> args, bool stock_ee2024,
                                 bool recovering = false) {
    auto command = quote_argument(exe);
    if (recovering) return command;
    // EE parses the raw WinMain tail. Quotes become part of the invitation key.
    // Only the exact standalone Steam invitation has a fixed, safe unquoted form.
    if (stock_ee2024 && !args.empty() && args.front() == L"+connect_lobby") {
        if (args.size() != 2) throw std::runtime_error("Expected +connect_lobby and one Steam lobby ID");
        validate_lobby_id(args[1]);
        return command + L" +connect_lobby " + args[1];
    }
    for (const auto& arg : args) command += L" " + quote_argument(arg);
    return command;
}
}
