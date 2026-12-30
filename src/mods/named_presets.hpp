#pragma once
#include "mod_settings.hpp"
#include "mod_settings_paths.hpp"
#include "fixes/additive_mods/rules.hpp"
#include <algorithm>
#include <stdexcept>
#include <windows.h>

namespace rf::mod_settings::named {
namespace fs = std::filesystem;
inline constexpr int max_name = 48;

inline bool valid(std::wstring_view name) {
    return !name.empty() && name.size() <= max_name && name.front() != L' ' && name.back() != L' ' &&
        name.back() != L'.' && name.find_first_of(L"\\/:*\"<>|?~") == name.npos &&
        std::ranges::none_of(name, [](wchar_t ch) { return ch < 32; });
}

// Each slot is a directory so the regular preset reader/writer owns the format,
// validation and atomic save. Prefixes avoid reserved Windows device names.
inline fs::path root(const fs::path& profile, const Manifest& manifest) {
    return preset_directory(profile, manifest.plugin) / L"named";
}

inline fs::path slot(const fs::path& profile, const Manifest& manifest, std::wstring_view name) {
    if (!valid(name)) throw std::runtime_error("Invalid preset name");
    const auto base = root(profile, manifest);
    const auto path = base / (L"preset-" + std::wstring(name));
    for (const auto* folder : {&base, &path}) {
        const auto attr = GetFileAttributesW(folder->c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT))
            throw std::runtime_error("Invalid preset directory");
    }
    return path;
}

inline fs::path file(const fs::path& directory, const Manifest& manifest) {
    if (!additive_mods::valid_mod_id(manifest.id) || manifest.id.size() > 80)
        throw std::runtime_error("Invalid preset owner");
    return directory / additive_mods::to_wide("package-" + manifest.id + ".ini");
}

inline std::vector<std::wstring> list(const fs::path& profile, const Manifest& manifest) {
    std::vector<std::wstring> names;
    const auto base = root(profile, manifest);
    const auto attr = GetFileAttributesW(base.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_REPARSE_POINT)) return names;
    for (const auto& entry : fs::directory_iterator(base)) {
        const auto folder = entry.path().filename().wstring();
        if (!folder.starts_with(L"preset-")) continue;
        const auto name = folder.substr(7);
        const auto flags = GetFileAttributesW(entry.path().c_str());
        if (!valid(name) || flags == INVALID_FILE_ATTRIBUTES || !(flags & FILE_ATTRIBUTE_DIRECTORY) ||
            (flags & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if (fs::is_regular_file(file(entry.path(), manifest))) names.push_back(name);
    }
    std::ranges::sort(names);
    return names;
}

inline Values load(const fs::path& profile, const Manifest& manifest, std::wstring_view name) {
    const auto path = slot(profile, manifest, name);
    if (!fs::is_regular_file(file(path, manifest))) throw std::runtime_error("Unknown named preset");
    return load_preset(manifest, path);
}

inline void erase(const fs::path& profile, const Manifest& manifest, std::wstring_view name) {
    const auto path = slot(profile, manifest, name);
    const auto target = file(path, manifest);
    if (!DeleteFileW(target.c_str())) throw std::runtime_error("Could not remove named preset");
    // Other manifests may still have a preset with the same name.
    RemoveDirectoryW(path.c_str());
}
}
