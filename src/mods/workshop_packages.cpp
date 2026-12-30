#include "workshop_packages.hpp"
#include "mod_settings.hpp"

#include "core/features.hpp"
#include "fixes/additive_mods/rules.hpp"
#include <RoNFixes/plugins.h>
#include <objbase.h>
#include <array>
#include <charconv>
#include <cstddef>
#include <set>
#include <stdexcept>
#include <utility>

namespace rf::workshop {
namespace {
namespace fs = std::filesystem;
constexpr std::uint32_t supported_build = 14787288;
constexpr std::size_t manifest_limit = 256 * 1024;
constexpr std::size_t dll_limit = 64;
constexpr std::size_t asset_entry_limit = 512;
constexpr std::size_t asset_path_limit = 180;
constexpr std::uint64_t package_limit = 512ULL * 1024 * 1024;

[[noreturn]] void io_error(std::string_view action, const fs::path& path, DWORD error) {
    throw std::runtime_error(std::string(action) + " " + utf8(path.wstring()) +
        " (Win32 " + std::to_string(error) + ")");
}

bool missing(DWORD error) { return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND; }

std::string_view trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r");
    if (first == text.npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

template<class T>
T positive_decimal(std::string_view text) {
    if (text.empty() || text.front() == '0')
        throw std::runtime_error("Expected a positive decimal integer");
    T value{};
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() ||
        value == 0)
        throw std::runtime_error("Expected a positive decimal integer");
    return value;
}

void check_item(std::string_view id) { static_cast<void>(positive_decimal<std::uint64_t>(id)); }

bool dll_id(std::string_view id) {
    // DOS device names are reserved even when a file extension is present.
    if (id == "con" || id == "prn" || id == "aux" || id == "nul" ||
        (id.size() == 4 && (id.starts_with("com") || id.starts_with("lpt")) &&
         id.back() >= '0' && id.back() <= '9')) return false;
    return valid_feature_id(id) && id != "ronmodbase" && !is_fix_plugin(id);
}

bool digest_value(std::string_view text) {
    return text.size() == 64 && std::ranges::all_of(text, [](char c) {
        return (c >= 'a' && c <= 'f') || (c >= '0' && c <= '9');
    });
}

void require_regular(HANDLE file, const fs::path& path, bool directory) {
    FILE_ATTRIBUTE_TAG_INFO info{};
    if (!GetFileInformationByHandleEx(file, FileAttributeTagInfo, &info, sizeof(info)))
        io_error("Cannot inspect", path, GetLastError());
    const auto flags = info.FileAttributes;
    if ((flags & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) ||
        ((flags & FILE_ATTRIBUTE_DIRECTORY) != 0) != directory || GetFileType(file) != FILE_TYPE_DISK)
        throw std::runtime_error("Expected a regular package path: " + utf8(path.wstring()));
}

Handle open_regular(const fs::path& path, bool directory, bool optional = false) {
    const auto access = directory ? FILE_READ_ATTRIBUTES : GENERIC_READ;
    const auto share = directory ? (FILE_SHARE_READ | FILE_SHARE_WRITE) : FILE_SHARE_READ;
    const auto flags = FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0);
    Handle file(CreateFileW(path.c_str(), access, share, nullptr, OPEN_EXISTING, flags, nullptr));
    if (!file) {
        const auto error = GetLastError();
        if (optional && missing(error)) return {};
        io_error("Cannot open", path, error);
    }
    require_regular(file.get(), path, directory);
    return file;
}

std::vector<Handle> lock_tree(const fs::path& path, bool create) {
    // Keep parent directories stable while resolving child names. Reparse points
    // are rejected before anything inside the directory is inspected.
    const auto absolute = fs::absolute(path).lexically_normal();
    auto current = absolute.root_path();
    std::vector<Handle> result;
    result.push_back(open_regular(current, true));
    for (const auto& part : absolute.relative_path()) {
        if (part.empty()) continue;
        current /= part;
        auto directory = open_regular(current, true, create);
        if (!directory) {
            if (!CreateDirectoryW(current.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
                io_error("Cannot create", current, GetLastError());
            directory = open_regular(current, true);
        }
        result.push_back(std::move(directory));
    }
    return result;
}

std::uint64_t size_of(HANDLE file, const fs::path& path) {
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size)) io_error("Cannot determine size of", path, GetLastError());
    return static_cast<std::uint64_t>(size.QuadPart);
}

void seek(HANDLE file, std::uint64_t offset, const fs::path& path) {
    LARGE_INTEGER position{};
    position.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(file, position, nullptr, FILE_BEGIN)) io_error("Cannot seek in", path, GetLastError());
}

void read_exact(HANDLE file, void* buffer, DWORD size, const fs::path& path) {
    DWORD count{};
    if (!ReadFile(file, buffer, size, &count, nullptr)) io_error("Cannot read", path, GetLastError());
    if (count != size) throw std::runtime_error("Unexpected end of " + utf8(path.wstring()));
}

void write_exact(HANDLE file, const void* buffer, DWORD size, const fs::path& path) {
    DWORD count{};
    if (!WriteFile(file, buffer, size, &count, nullptr)) io_error("Cannot write", path, GetLastError());
    if (count != size) throw std::runtime_error("Short write to " + utf8(path.wstring()));
}

std::string read_text(HANDLE file, const fs::path& path, std::size_t limit) {
    const auto size = size_of(file, path);
    if (size > limit) throw std::runtime_error("Package metadata is too large: " + utf8(path.wstring()));
    std::string result(static_cast<std::size_t>(size), '\0');
    if (!result.empty()) read_exact(file, result.data(), static_cast<DWORD>(result.size()), path);
    return result;
}

std::string text_digest(std::string_view text) {
    return sha256({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
}

bool ascii(std::string_view text) {
    return std::ranges::all_of(text, [](unsigned char ch) {
        return (ch >= 32 && ch <= 126) || ch == '\t' || ch == '\r' || ch == '\n';
    });
}

bool package_id(std::string_view id) {
    return id.size() <= 80 && additive_mods::valid_mod_id(id);
}

std::vector<std::string> package_ids(std::string_view value, std::string_view self) {
    std::vector<std::string> result;
    for (;;) {
        const auto comma = value.find(',');
        const auto id = trim(value.substr(0, comma));
        if (!package_id(id) || id == self || std::ranges::find(result, id) != result.end() ||
            result.size() == 32)
            throw std::runtime_error("Invalid or repeated package dependency or conflict ID");
        result.emplace_back(id);
        if (comma == value.npos) return result;
        value.remove_prefix(comma + 1);
    }
}

bool alphanum(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
}

bool github_repository(std::string_view value) {
    const auto slash = value.find('/');
    if (slash == value.npos) return false;
    const auto owner = value.substr(0, slash);
    const auto repo = value.substr(slash + 1);
    if (owner.empty() || owner.size() > 39 || !alphanum(owner.front()) ||
        !alphanum(owner.back()) || repo.empty() || repo.size() > 100 ||
        repo == "." || repo == "..") return false;
    return std::ranges::all_of(owner, [](char ch) { return alphanum(ch) || ch == '-'; }) &&
           std::ranges::all_of(repo, [](char ch) {
               return alphanum(ch) || ch == '-' || ch == '_' || ch == '.';
           });
}

bool supported_homepage(std::string_view value) {
    constexpr std::string_view hosts[] = {
        "https://www.nexusmods.com/", "https://nexusmods.com/",
        "https://www.moddb.com/", "https://moddb.com/"
    };
    return value.size() <= 512 &&
           std::ranges::any_of(hosts, [&](auto host) { return value.starts_with(host) && value.size() > host.size(); }) &&
           std::ranges::all_of(value, [](char ch) {
               return alphanum(ch) || std::string_view("/:-._~?&=%+#").contains(ch);
           });
}

Package parse_manifest(const std::string& item_id, const fs::path& root, std::string_view text, bool local) {
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    const auto input = text;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                            nullptr, 0) <= 0 ||
        std::ranges::any_of(text, [](unsigned char ch) {
            return (ch < 32 && ch != '\t' && ch != '\r' && ch != '\n') || ch == 127;
        })) throw std::runtime_error("Native package manifest must contain valid UTF-8 text");

    Package package;
    package.item_id = item_id;
    package.local = local;
    package.source = root;
    std::string_view section;
    std::set<std::string_view> sections;
    std::map<std::string_view, std::string_view> details;
    while (!text.empty()) {
        const auto newline = text.find('\n');
        const auto line = trim(text.substr(0, newline));
        text = newline == text.npos ? std::string_view{} : text.substr(newline + 1);
        if (line.empty() || line.front() == ';' || line.front() == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            section = line.substr(1, line.size() - 2);
            if ((section != "package" && section != "plugins" && section != "fixes" &&
                 section != "rules" && section != "minimum_versions" && section != "feature_claims" && section != "feature_requires") ||
                !sections.insert(section).second)
                throw std::runtime_error("Invalid or repeated native package manifest section");
            continue;
        }
        const auto split = line.find('=');
        if (section.empty() || split == line.npos) throw std::runtime_error("Invalid native package manifest line");
        const auto key = trim(line.substr(0, split));
        const auto value = trim(line.substr(split + 1));
        if (section == "package") {
            if ((key != "format" && key != "id" && key != "version" && key != "game_build" &&
                 key != "sdk_abi" && key != "name" && key != "requires" && key != "conflicts" &&
                 key != "author" && key != "description" && key != "description_de" && key != "github" && key != "homepage") || !details.emplace(key, value).second)
                throw std::runtime_error("Invalid or repeated native package key");
            continue;
        }
        if (section == "rules") {
            if (!valid_feature_id(key) || !package.rules.emplace(key, parse_rule(value)).second)
                throw std::runtime_error("Invalid or repeated feature rule: " + std::string(key));
            continue;
        }
        if (section == "minimum_versions") {
            static_cast<void>(additive_mods::parse_mod_version(value));
            if (!package_id(key) || !package.minimum_versions.emplace(key, value).second)
                throw std::runtime_error("Invalid version requirement");
            continue;
        }
        if (section == "feature_claims" || section == "feature_requires") {
            auto& declarations = section == "feature_claims" ? package.claims : package.prerequisites;
            const auto comma = value.find(',');
            if (comma == value.npos)
                throw std::runtime_error("Expected a capability and mode for " + std::string(key));
            const auto capability = trim(value.substr(0, comma));
            const auto mode = trim(value.substr(comma + 1));
            if (!valid_feature_id(key) || !valid_feature_id(capability) || !valid_feature_id(mode) ||
                declarations.size() == 256 ||
                !declarations.try_emplace(std::string(key),
                    FeatureCapability{std::string(capability), std::string(mode)}).second)
                throw std::runtime_error("Invalid or repeated feature capability declaration");
            continue;
        }
        if (value != "true" && value != "false")
            throw std::runtime_error("Expected a Boolean native package option");
        const bool enabled = value == "true";
        if (section == "fixes") {
            if (!valid_feature_id(key) || std::ranges::find(features, key) != features.end() ||
                is_fix_plugin(key) || !package.fixes.emplace(key, enabled).second)
                throw std::runtime_error("Invalid, reserved or repeated native package fix option");
            if (package.fixes.size() > 256) throw std::runtime_error("Too many native package fix options");
            continue;
        }
        if (!dll_id(key) || !package.plugins.emplace(key, enabled).second)
            throw std::runtime_error("Invalid, reserved or repeated native package DLL name");
        if (package.plugins.size() > dll_limit) throw std::runtime_error("Too many DLLs in the native package");
    }
    for (const auto key : {"format", "id", "version", "game_build", "sdk_abi"})
        if (!details.contains(key)) throw std::runtime_error("Incomplete native package header");
    const auto format = details.at("format");
    if ((format != "1" && format != "2" && format != "3" && format != "4") || !package_id(details.at("id")) || details.at("id")=="base" ||
        details.at("version").size() > 80 || package.plugins.empty() ||
        (!local && format == "1" && (details.size() != 5 || !ascii(input))))
        throw std::runtime_error("Invalid native package header");
    if (format != "4" && format != "3" && (sections.contains("feature_claims") || sections.contains("feature_requires")))
        throw std::runtime_error("Feature capability declarations require native package format 3");
    if (format != "4" && (sections.contains("rules") || sections.contains("minimum_versions")))
        throw std::runtime_error("Feature rules need package format 4");
    if (format == "4") {
        for (const auto& [id, _] : package.fixes)
            if (!package.rules.contains(id)) throw std::runtime_error("Missing feature rule: " + id);
        for (const auto& [id, _] : package.rules)
            if (!package.fixes.contains(id) && !package.plugins.contains(id))
                throw std::runtime_error("Rule without a feature: " + id);
    }
    if (details.contains("author")) package.author = details.at("author");
    if (details.contains("description")) package.description = details.at("description");
    if (details.contains("description_de")) package.description_de = details.at("description_de");
    for (const auto& entry : package.claims) {
        if (!package.fixes.contains(entry.first))
            throw std::runtime_error("Feature capability claim is missing from [fixes]: " + entry.first);
    }
    for (const auto& entry : package.prerequisites) {
        if (!package.fixes.contains(entry.first))
            throw std::runtime_error("Feature capability prerequisite is missing from [fixes]: " + entry.first);
        // Keep mode selection independent of the features it enables.
        if (package.claims.contains(entry.first))
            throw std::runtime_error("A feature cannot claim and require a capability mode: " + entry.first);
    }
    package.id = details.at("id");
    package.version = details.at("version");
    static_cast<void>(additive_mods::parse_mod_version(package.version));
    package.game_build = positive_decimal<std::uint32_t>(details.at("game_build"));
    package.sdk_abi = positive_decimal<std::uint32_t>(details.at("sdk_abi"));
    if (const auto name = details.find("name"); name != details.end()) {
        if (name->second.empty() || name->second.size() > 160 || name->second.find_first_of("\t\r") != text.npos)
            throw std::runtime_error("Invalid native package display name");
        package.name = name->second;
    } else package.name = package.id;
    if (const auto required = details.find("requires"); required != details.end())
        package.requires_ids = package_ids(required->second, package.id);
    if (const auto conflicts = details.find("conflicts"); conflicts != details.end())
        package.conflicts = package_ids(conflicts->second, package.id);
    if (const auto github = details.find("github"); github != details.end()) {
        auto repo = github->second;
        if (repo.starts_with("https://github.com/")) {
            repo.remove_prefix(std::string_view("https://github.com/").size());
            if (repo.ends_with('/')) repo.remove_suffix(1);
            if (repo.ends_with("/releases")) repo.remove_suffix(9);
        }
        if (!github_repository(repo)) throw std::runtime_error("Expected a GitHub owner/repository");
        package.github = repo;
    }
    if (const auto homepage = details.find("homepage"); homepage != details.end()) {
        if (!supported_homepage(homepage->second)) throw std::runtime_error("Expected an HTTPS Nexus Mods or ModDB page");
        package.homepage = homepage->second;
    }
    for (const auto& entry : package.plugins) package.dlls.push_back(entry.first);
    return package;
}

void check_pe(HANDLE file, std::uint64_t size, const fs::path& path) {
    IMAGE_DOS_HEADER dos{};
    read_exact(file, &dos, sizeof(dos), path);
    constexpr auto header_size = sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER);
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < static_cast<LONG>(sizeof(dos)) ||
        static_cast<std::uint64_t>(dos.e_lfanew) + header_size > size)
        throw std::runtime_error("Invalid package DLL image: " + utf8(path.wstring()));
    seek(file, static_cast<std::uint64_t>(dos.e_lfanew), path);
    DWORD signature{};
    IMAGE_FILE_HEADER header{};
    read_exact(file, &signature, sizeof(signature), path);
    read_exact(file, &header, sizeof(header), path);
    if (signature != IMAGE_NT_SIGNATURE || header.Machine != IMAGE_FILE_MACHINE_I386 ||
        !(header.Characteristics & IMAGE_FILE_DLL))
        throw std::runtime_error("Package DLL must be a Win32 DLL: " + utf8(path.wstring()));
    seek(file, 0, path);
}

struct Source {
    struct File {
        std::string hash;
        Handle file;
        fs::path path;
        fs::path target;
        std::uint64_t size{};
    };
    Package package;
    std::vector<Handle> directories;
    std::vector<File> files;
};

std::string asset_component(const fs::path& part) {
    std::string key;
    for (wchar_t character : part.native()) {
        if (character >= L'A' && character <= L'Z') character += L'a' - L'A';
        if (!((character >= L'a' && character <= L'z') || (character >= L'0' && character <= L'9') ||
              character == L'-' || character == L'_' || character == L' ' || character == L'.'))
            throw std::runtime_error("Invalid native package asset name");
        key.push_back(static_cast<char>(character));
    }
    const auto basename = trim(std::string_view(key).substr(0, key.find('.')));
    if (key.empty() || key.front() == ' ' || key.front() == '.' || key.back() == ' ' || key.back() == '.' ||
        basename == "con" || basename == "prn" || basename == "aux" || basename == "nul" ||
        (basename.size() == 4 && (basename.starts_with("com") || basename.starts_with("lpt")) &&
         basename[3] >= '0' && basename[3] <= '9'))
        throw std::runtime_error("Invalid native package asset name");
    return key;
}

void capture_assets(Source& source, const fs::path& assets, std::string& identity, std::uint64_t& total) {
    auto root = open_regular(assets, true, true);
    if (!root) return;
    source.directories.push_back(std::move(root));
    std::vector<fs::path> directories{fs::path{}};
    std::map<std::string, fs::path, std::less<>> paths;
    std::size_t entries{};
    while (!directories.empty()) {
        const auto relative = std::move(directories.back());
        directories.pop_back();
        std::set<std::string, std::less<>> names;
        for (const auto& entry : fs::directory_iterator(assets / relative)) {
            const auto part = entry.path().filename();
            const auto key = asset_component(part);
            const auto target = relative / part;
            if (++entries > asset_entry_limit || target.native().size() > asset_path_limit ||
                !names.insert(key).second)
                throw std::runtime_error("Too many, long or duplicate native package asset paths");
            const auto attributes = GetFileAttributesW(entry.path().c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES) io_error("Cannot inspect", entry.path(), GetLastError());
            if (relative.empty() &&
                (!source.package.plugins.contains(key) || part.native() != fs::path(key).native() ||
                 !(attributes & FILE_ATTRIBUTE_DIRECTORY)))
                throw std::runtime_error("Native assets must be in a directory named for a declared plugin");
            if (attributes & FILE_ATTRIBUTE_DIRECTORY) {
                source.directories.push_back(open_regular(entry.path(), true));
                directories.push_back(target);
            } else {
                if (!key.ends_with(".xml") && !key.ends_with(".tga"))
                    throw std::runtime_error("Only XML and TGA files are supported as native package assets");
                paths.emplace(target.generic_string(), target);
            }
        }
    }

    for (const auto& [key, target] : paths) {
        const auto path = assets / target;
        auto file = open_regular(path, false);
        const auto size = size_of(file.get(), path);
        if (!size || size > package_limit - total)
            throw std::runtime_error("Invalid or oversized native package asset: " + key);
        total += size;
        auto hash = file_handle_sha256(file.get());
        identity += "asset/" + key + ' ' + hash + '\n';
        source.files.push_back({std::move(hash), std::move(file), path, target, size});
    }
}

std::optional<Source> capture(const std::string& item_id, const fs::path& item_root, bool local = false) {
    if (!local) check_item(item_id);
    const auto root = fs::absolute(item_root).lexically_normal();
    auto directories = lock_tree(root, false);
    const auto manifest = root / (local ? local_manifest_name : manifest_name);
    auto manifest_file = open_regular(manifest, false, true);
    if (!manifest_file) return std::nullopt;

    const auto text = read_text(manifest_file.get(), manifest, manifest_limit);
    Source source{parse_manifest(item_id, root, text, local), std::move(directories), {}};
    // Keep approval digests for existing Workshop items stable.
    const std::string_view domain = local ? "ronmodbase-local-v1\n" : "ronmodbase-workshop-v1\n";
    std::string identity = std::string(domain) + text_digest(text) + '\n';
    const auto plugins = root / L"plugins";
    source.directories.push_back(open_regular(plugins, true));
    std::set<std::wstring, std::less<>> expected;
    std::map<std::wstring, std::string, std::less<>> settings_names;
    for (const auto& dll : source.package.dlls) {
        expected.insert(fs::path(dll + ".dll").wstring());
        settings_names.emplace(fs::path(dll + ".settings.xml").wstring(), dll);
    }
    for (const auto& entry : fs::directory_iterator(plugins)) {
        const auto name = entry.path().filename().wstring();
        if (expected.erase(name) == 1) continue;
        const auto declared = settings_names.find(name);
        if (declared == settings_names.end() || !source.package.native_settings.emplace(declared->second, entry.path()).second)
            throw std::runtime_error("Unexpected file in package plugins folder: " + utf8(name));
    }
    if (!expected.empty()) throw std::runtime_error("Package plugin file is missing");
    std::uint64_t total{};
    for (const auto& dll : source.package.dlls) {
        const auto path = plugins / (dll + ".dll");
        auto file = open_regular(path, false);
        const auto size = size_of(file.get(), path);
        if (size < sizeof(IMAGE_DOS_HEADER) || size > package_limit - total)
            throw std::runtime_error("Invalid or oversized package DLL: " + utf8(path.wstring()));
        total += size;
        check_pe(file.get(), size, path);
        auto hash = file_handle_sha256(file.get());
        identity += dll + ".dll " + hash + '\n';
        source.files.push_back({std::move(hash), std::move(file), path, path.filename(), size});
    }
    for (const auto& [id, path] : source.package.native_settings) {
        auto file = open_regular(path, false);
        const auto size = size_of(file.get(), path);
        if (!size || size > manifest_limit || size > package_limit - total)
            throw std::runtime_error("Invalid or oversized native settings manifest: " + utf8(path.wstring()));
        total += size;
        auto hash = file_handle_sha256(file.get());
        identity += id + ".settings.xml " + hash + '\n';
        source.files.push_back({std::move(hash), std::move(file), path, path.filename(), size});
    }
    // Hash and stage the original files unchanged, even for an overridden sidecar.
    for (const auto& id : source.package.dlls) {
        const auto dll = plugins / (id + ".dll");
        if (mod_settings::definition_source(plugins / (id + ".settings.xml"), dll) == dll)
            source.package.native_settings[id] = dll;
    }
    if (local) capture_assets(source, root / L"plugin-assets", identity, total);
    source.package.digest = text_digest(identity);
    return source;
}

fs::path marker(std::string_view id, const fs::path& state) {
    check_item(id);
    return fs::absolute(state).lexically_normal() / L"approvals" / (std::string(id) + ".txt");
}

fs::path marker(const Package& package, const fs::path& state) {
    if (!package.local) return marker(package.item_id, state);
    if (!package_id(package.id)) throw std::runtime_error("Invalid local package ID");
    return fs::absolute(state).lexically_normal() / L"approvals" / ("local-" + package.id + ".txt");
}

void require_approval_marker(const fs::path& path) {
    const auto flags = GetFileAttributesW(path.c_str());
    if (flags == INVALID_FILE_ATTRIBUTES) {
        const auto error = GetLastError();
        if (!missing(error)) io_error("Cannot inspect the approval marker", path, error);
    } else if (flags & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) {
        throw std::runtime_error("Expected a regular package approval marker: " + utf8(path.wstring()));
    }
}

std::wstring unique_name() {
    GUID guid{};
    wchar_t buffer[40]{};
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, buffer, static_cast<int>(std::size(buffer))))
        throw std::runtime_error("Cannot create a unique package state name");
    return buffer;
}

Handle new_file(const fs::path& path) {
    Handle out(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!out) io_error("Cannot create", path, GetLastError());
    return out;
}

void flush(HANDLE file, const fs::path& path) {
    if (!FlushFileBuffers(file)) io_error("Cannot flush", path, GetLastError());
}
}

bool Package::compatible() const noexcept {
    return game_build == supported_build && sdk_abi == RONMODBASE_PLUGIN_ABI;
}

StagedPackage::StagedPackage(StagedPackage&& other) noexcept
    : directories_(std::move(other.directories_)), files_(std::move(other.files_)),
      directory_(std::exchange(other.directory_, {})), created_files_(std::move(other.created_files_)),
      created_directories_(std::move(other.created_directories_)),
      plugins(std::exchange(other.plugins, {})) {}

void StagedPackage::cleanup() noexcept {
    if (directory_.empty()) return;
    files_.clear();
    for (const auto& path : created_files_) DeleteFileW(path.c_str());
    directories_.clear();
    for (auto path = created_directories_.rbegin(); path != created_directories_.rend(); ++path)
        RemoveDirectoryW(path->c_str());
    if (!plugins.empty()) RemoveDirectoryW(plugins.c_str());
    RemoveDirectoryW(directory_.c_str());
}

StagedPackage::~StagedPackage() { cleanup(); }

std::optional<Package> inspect(const std::string& item_id, const fs::path& item_root) {
    auto source = capture(item_id, item_root);
    if (!source) return std::nullopt;
    return std::move(source->package);
}

std::optional<Package> inspect_local(const fs::path& root) {
    auto source = capture({}, root, true);
    if (!source) return std::nullopt;
    return std::move(source->package);
}

bool is_approved(const Package& package, const fs::path& state_root) {
    if (!package.compatible() || !digest_value(package.digest)) return false;
    const auto path = marker(package, state_root);
    if (GetFileAttributesW(path.parent_path().c_str()) == INVALID_FILE_ATTRIBUTES) {
        const auto error = GetLastError();
        if (missing(error)) return false;
        io_error("Cannot inspect approval directory", path.parent_path(), error);
    }
    const auto lock = lock_tree(path.parent_path(), false);
    auto file = open_regular(path, false, true);
    return file && size_of(file.get(), path) == package.digest.size() &&
        read_text(file.get(), path, package.digest.size()) == package.digest;
}

void approve(const Package& package, const fs::path& state_root) {
    if (!package.compatible() || !digest_value(package.digest))
        throw std::runtime_error("Cannot approve an incompatible or unidentified native package");
    const auto path = marker(package, state_root);
    const auto locks = lock_tree(path.parent_path(), true);
    require_approval_marker(path);
    const auto temporary = path.parent_path() / (unique_name() + L".tmp");
    {
        auto file = new_file(temporary);
        try {
            write_exact(file.get(), package.digest.data(), static_cast<DWORD>(package.digest.size()), temporary);
            flush(file.get(), temporary);
        } catch (...) {
            file = {};
            DeleteFileW(temporary.c_str());
            throw;
        }
    }
    if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const auto error = GetLastError();
        DeleteFileW(temporary.c_str());
        io_error("Cannot record approval for", path, error);
    }
}

void revoke(std::string_view item_id, const fs::path& state_root) {
    const auto path = marker(item_id, state_root);
    if (GetFileAttributesW(path.parent_path().c_str()) == INVALID_FILE_ATTRIBUTES) {
        const auto error = GetLastError();
        if (missing(error)) return;
        io_error("Cannot inspect approval directory", path.parent_path(), error);
    }
    const auto locks = lock_tree(path.parent_path(), false);
    require_approval_marker(path);
    if (!DeleteFileW(path.c_str())) {
        const auto error = GetLastError();
        if (!missing(error)) io_error("Cannot remove approval for", path, error);
    }
}

StagedPackage stage(const Package& package, const fs::path& state_root) {
    if (!is_approved(package, state_root)) throw std::runtime_error("Native package needs approval");
    const auto source = capture(package.item_id, package.source, package.local);
    if (!source || source->package.digest != package.digest)
        throw std::runtime_error("Native package changed after inspection; review the new version");

    StagedPackage result;
    const auto sessions = fs::absolute(state_root).lexically_normal() / L"sessions";
    result.directories_ = lock_tree(sessions, true);
    const auto directory = sessions / unique_name();
    if (!CreateDirectoryW(directory.c_str(), nullptr)) io_error("Cannot create session directory", directory, GetLastError());
    result.directory_ = directory;
    result.directories_.push_back(open_regular(directory, true));
    const auto plugins = directory / L"plugins";
    if (!CreateDirectoryW(plugins.c_str(), nullptr)) io_error("Cannot create plugin directory", plugins, GetLastError());
    result.plugins = plugins;
    result.directories_.push_back(open_regular(plugins, true));
    result.created_files_.reserve(source->files.size());
    result.files_.reserve(source->files.size());
    std::array<std::uint8_t, 64 * 1024> buffer{};
    std::set<fs::path> asset_directories;
    for (const auto& file : source->files) {
        auto parent = plugins;
        for (const auto& part : file.target.parent_path()) {
            parent /= part;
            if (!asset_directories.insert(parent).second) continue;
            if (!CreateDirectoryW(parent.c_str(), nullptr)) io_error("Cannot create asset directory", parent, GetLastError());
            result.created_directories_.push_back(parent);
            result.directories_.push_back(open_regular(parent, true));
        }
        const auto target = plugins / file.target;
        {
            auto out = new_file(target);
            result.created_files_.push_back(target);
            seek(file.file.get(), 0, file.path);
            auto remaining = file.size;
            while (remaining) {
                const auto count = static_cast<DWORD>(std::min<std::uint64_t>(remaining, buffer.size()));
                read_exact(file.file.get(), buffer.data(), count, file.path);
                write_exact(out.get(), buffer.data(), count, target);
                remaining -= count;
            }
            flush(out.get(), target);
        }
        auto lock = open_regular(target, false);
        if (file_handle_sha256(lock.get()) != file.hash)
            throw std::runtime_error("Copied package file differs from approved content");
        result.files_.push_back(std::move(lock));
    }
    return result;
}
}
