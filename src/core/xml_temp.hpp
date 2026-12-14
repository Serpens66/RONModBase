#pragma once

#include "core/platform.hpp"

#include <algorithm>
#include <format>
#include <string_view>
#include <utility>

namespace rf::xml_temp {

// The launcher and the game can both derive this name from the same process.
// Creation time distinguishes a later process that reuses the same PID.
inline std::wstring prefix(HANDLE process) {
    FILETIME creation{}, exit{}, kernel{}, user{};
    const auto pid = GetProcessId(process);
    if (!pid || !GetProcessTimes(process, &creation, &exit, &kernel, &user)) return {};
    return std::format(L"RoNModBase-XML-{}-{:08x}{:08x}-", pid, creation.dwHighDateTime, creation.dwLowDateTime);
}

inline bool decimal(std::wstring_view name) {
    return !name.empty() && std::ranges::all_of(name, [](wchar_t character) {
        return character >= L'0' && character <= L'9';
    });
}

inline bool ordinary_entry(HANDLE handle, bool directory) {
    FILE_ATTRIBUTE_TAG_INFO info{};
    return GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &info, sizeof info) &&
        !(info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        ((info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) == directory;
}

inline bool working_file(const std::filesystem::path& path) {
    const auto name = path.stem().wstring();
    if (path.extension() == L".xml") return decimal(name);
    constexpr std::wstring_view staging_prefix = L".ronfixes-{";
    if (path.extension() != L".tmp" || !name.starts_with(staging_prefix) || !name.ends_with(L'}') ||
        name.size() != staging_prefix.size() + 37) return false;
    const auto guid = std::wstring_view(name).substr(staging_prefix.size(), 36);
    return guid[8] == L'-' && guid[13] == L'-' && guid[18] == L'-' && guid[23] == L'-' &&
        guid.find_first_not_of(L"0123456789abcdefABCDEF-") == std::wstring_view::npos &&
        std::ranges::count(guid, L'-') == 4;
}

inline bool clean_directory(const std::filesystem::path& path) {
    // Keep the directory name pinned while inspecting and removing its direct children.
    const Handle directory(CreateFileW(path.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | DELETE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!directory || !ordinary_entry(directory.get(), true)) return false;

    std::vector<Handle> files;
    for (const auto& entry : std::filesystem::directory_iterator(path)) {
        const auto& file_path = entry.path();
        if (!working_file(file_path)) return false;
        Handle file(CreateFileW(file_path.c_str(), FILE_READ_ATTRIBUTES | DELETE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!file || !ordinary_entry(file.get(), false)) return false;
        files.emplace_back(std::move(file));
    }

    FILE_DISPOSITION_INFO remove{TRUE};
    for (const auto& file : files) {
        if (!SetFileInformationByHandle(file.get(), FileDispositionInfo, &remove, sizeof remove)) return false;
    }
    files.clear();
    return SetFileInformationByHandle(directory.get(), FileDispositionInfo, &remove, sizeof remove) != FALSE;
}

inline std::size_t cleanup_completed(HANDLE process, const std::filesystem::path& temp) noexcept {
    if (WaitForSingleObject(process, 0) != WAIT_OBJECT_0) return 0;
    std::size_t removed{};
    try {
        const auto owner_prefix = prefix(process);
        if (owner_prefix.empty()) return 0;
        for (const auto& entry : std::filesystem::directory_iterator(temp)) {
            const auto name = entry.path().filename().wstring();
            if (name.starts_with(owner_prefix) && decimal(std::wstring_view(name).substr(owner_prefix.size())) &&
                clean_directory(entry.path())) ++removed;
        }
    } catch (const std::exception&) {
        // A missing or unreadable temp root cannot change the exit status of the game.
    }
    return removed;
}

inline std::size_t cleanup_completed(HANDLE process) noexcept {
    try { return cleanup_completed(process, std::filesystem::temp_directory_path()); }
    catch (const std::exception&) { return 0; }
}

}
