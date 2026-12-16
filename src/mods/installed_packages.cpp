#include "installed_packages.hpp"
#include "core/platform.hpp"
#include <algorithm>
#include <map>
#include <stdexcept>
#include <windows.h>

namespace rf::mods {
namespace {
namespace fs = std::filesystem;
using additive_mods::NetworkMode;

constexpr auto metadata_filename = L"ronfixes-info.xml";

bool same_path(const fs::path& first, const fs::path& second) {
    const auto& a = first.native();
    const auto& b = second.native();
    return CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()),
        b.c_str(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

std::optional<DWORD> attributes(const fs::path& path) {
    const auto value = GetFileAttributesW(path.c_str());
    if (value != INVALID_FILE_ATTRIBUTES) return value;
    const auto error = GetLastError();
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return {};
    throw std::runtime_error("Cannot inspect installed mod path " + utf8(path.wstring()) +
        " (Win32 " + std::to_string(error) + ")");
}

std::vector<fs::path> folders(const fs::path& root) {
    if (root.empty()) throw std::runtime_error("Empty installed mods path");
    const auto flags = attributes(root);
    if (!flags) return {};
    if (!(*flags & FILE_ATTRIBUTE_DIRECTORY) || (*flags & FILE_ATTRIBUTE_REPARSE_POINT))
        throw std::runtime_error("Expected a regular mods directory: " + utf8(root.wstring()));
    std::vector<fs::path> result;
    for (const auto& entry : fs::directory_iterator(root)) {
        const auto child = attributes(entry.path());
        if (child && (*child & FILE_ATTRIBUTE_DIRECTORY)) result.push_back(entry.path());
    }
    std::ranges::sort(result);
    return result;
}

bool workshop_folder(const fs::path& path) {
    const auto name = path.filename().native();
    return !name.empty() && name.front() != L'0' &&
        std::ranges::all_of(name, [](wchar_t c) { return c >= L'0' && c <= L'9'; });
}

struct FoundPackage {
    fs::path root;
    additive_mods::ModMetadata metadata;
};

struct Discovery {
    std::map<std::string, std::vector<FoundPackage>, std::less<>> packages;
    std::vector<fs::path> inspected;

    bool package(const fs::path& input) {
        auto root = fs::absolute(input).lexically_normal();
        root.make_preferred();
        const auto sidecar = root / metadata_filename;
        const auto flags = attributes(sidecar);
        if (!flags) return false;
        if (std::ranges::any_of(inspected, [&](const auto& previous) { return same_path(previous, root); }))
            return true;
        if (*flags & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
            throw std::runtime_error("Invalid RoNFixes manifest path: " + utf8(sidecar.wstring()));
        try {
            auto metadata = additive_mods::load_mod_metadata(sidecar);
            auto& available = packages[metadata.id];
            available.push_back({root, std::move(metadata)});
        } catch (const std::exception& error) {
            throw std::runtime_error("Invalid manifest " + utf8(sidecar.wstring()) + ": " + error.what());
        }
        inspected.push_back(root);
        return true;
    }
};

std::optional<fs::path> registered_path(HKEY hive, const wchar_t* key, const wchar_t* value, DWORD view = 0) {
    const DWORD flags = RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | view;
    DWORD size{};
    if (RegGetValueW(hive, key, value, flags, nullptr, nullptr, &size) != ERROR_SUCCESS ||
        size < sizeof(wchar_t) || size % sizeof(wchar_t) != 0) return {};
    std::wstring path(size / sizeof(wchar_t), L'\0');
    if (RegGetValueW(hive, key, value, flags, nullptr, path.data(), &size) != ERROR_SUCCESS) return {};
    if (const auto end = path.find(L'\0'); end != path.npos) path.resize(end);
    if (const fs::path root(path); root.is_absolute()) return root;
    return {};
}

void add_root(std::vector<fs::path>& roots, fs::path root) {
    root = root.lexically_normal();
    root.make_preferred();
    if (!std::ranges::any_of(roots, [&](const auto& previous) { return same_path(previous, root); }))
        roots.push_back(std::move(root));
}
}

bool has_installed_native_requirements(std::span<const fs::path> mods_roots, std::span<const fs::path> workshop_roots) {
    Discovery found;
    for (const auto& root : mods_roots)
        for (const auto& entry : folders(root)) found.package(entry);
    for (const auto& root : workshop_roots)
        for (const auto& item : folders(root))
            if (workshop_folder(item) && !found.package(item))
                for (const auto& child : folders(item)) found.package(child);
    for (const auto& [id,copies] : found.packages)
        for (const auto& package : copies)
            if (!package.metadata.native_features.empty()) return true;
    return false;
}

PackageSet inspect_installed_packages(std::span<const fs::path> mods_roots,
                                      std::span<const fs::path> workshop_roots) {
    Discovery found;
    for (const auto& root : mods_roots)
        for (const auto& entry : folders(root)) found.package(entry);
    for (const auto& root : workshop_roots)
        for (const auto& item : folders(root))
            if (workshop_folder(item) && !found.package(item))
                for (const auto& child : folders(item)) found.package(child);

    std::map<std::string, const FoundPackage*, std::less<>> selected;
    const auto select = [&](auto&& recurse, std::string_view id, std::string_view dependent) -> void {
        const auto available = found.packages.find(id);
        if (available == found.packages.end())
            throw std::runtime_error(std::string(dependent) + " requires missing package " + std::string(id));
        if (available->second.size() != 1)
            throw std::runtime_error("Duplicate package ID " + std::string(id) + " in " +
                utf8(available->second.front().root.wstring()) + " and " +
                utf8(available->second[1].root.wstring()));
        const auto& package = available->second.front();
        if (!selected.try_emplace(package.metadata.id, &package).second) return;
        for (const auto& dependency : package.metadata.dependencies)
            recurse(recurse, dependency.id, package.metadata.id);
    };
    for (const auto& [id, copies] : found.packages) {
        if (std::ranges::any_of(copies, [](const auto& package) {
            return package.metadata.network_mode == NetworkMode::networked;
        })) select(select, id, {});
    }

    std::vector<fs::path> ordered;
    ordered.reserve(selected.size());
    for (const auto& [id, package] : selected) ordered.push_back(package->root);
    auto inventory = inspect_package_set(ordered);
    for (const auto& package : inventory.packages) {
        const auto expected = selected.find(package.metadata.id);
        if (expected == selected.end() || expected->second->root != package.root ||
            expected->second->metadata.network_mode != package.metadata.network_mode)
            throw std::runtime_error("Installed mod identity changed during inspection: " + utf8(package.root.wstring()));
    }
    return inventory;
}

std::vector<fs::path> steam_workshop_roots(const fs::path& game_root) {
    constexpr auto suffix = L"workshop/content/287450";
    std::vector<fs::path> roots;
    const auto add_game_library = [&](const fs::path& directory) {
        const auto common = directory.lexically_normal().parent_path();
        const auto steamapps = common.parent_path();
        if (same_path(common.filename(), L"common") && same_path(steamapps.filename(), L"steamapps"))
            add_root(roots, steamapps / suffix);
    };
    add_game_library(game_root);
    // A standalone game copy can still use the Workshop files of the Steam-installed app.
    constexpr auto app = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Steam App 287450";
    auto installed = registered_path(HKEY_LOCAL_MACHINE, app, L"InstallLocation", RRF_SUBKEY_WOW6464KEY);
    if (!installed) installed = registered_path(HKEY_LOCAL_MACHINE, app, L"InstallLocation", RRF_SUBKEY_WOW6432KEY);
    if (installed) add_game_library(*installed);
    auto steam = registered_path(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath");
    if (!steam) steam = registered_path(HKEY_LOCAL_MACHINE, L"Software\\Valve\\Steam", L"InstallPath");
    if (steam) add_root(roots, *steam / L"steamapps" / suffix);
    return roots;
}

}
