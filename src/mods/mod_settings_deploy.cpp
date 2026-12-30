#include "mod_settings_deploy.hpp"
#include "core/platform.hpp"
#include "fixes/additive_mods/rules.hpp"
#include <objbase.h>
#include <algorithm>
#include <set>
#include <stdexcept>

namespace rf::mod_settings {
namespace {
namespace fs = std::filesystem;
constexpr std::uintmax_t size_limit = 64 * 1024 * 1024;

std::string hash(std::string_view text) {
    return sha256({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
}

DWORD attributes(const fs::path& path) {
    const auto flags = GetFileAttributesW(path.c_str());
    if (flags == INVALID_FILE_ATTRIBUTES || (flags & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)))
        throw std::runtime_error("Invalid configured package path: " + utf8(path.wstring()));
    return flags;
}

std::string xml_escape(std::wstring_view value) {
    std::string result;
    for (const char c : utf8(value)) {
        switch (c) {
        case '&': result += "&amp;"; break;
        case '<': result += "&lt;"; break;
        case '>': result += "&gt;"; break;
        case '"': result += "&quot;"; break;
        default: result += c; break;
        }
    }
    return result;
}

PackageFiles source_files(const fs::path& source) {
    PackageFiles files;
    std::uintmax_t total{};
    for (const auto& entry : fs::directory_iterator(source)) {
        const auto folder = entry.path().filename().wstring();
        const auto flags = attributes(entry.path());
        if (!(flags & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (_wcsicmp(folder.c_str(), L"Data") != 0 && _wcsicmp(folder.c_str(), L"scenario") != 0)
            throw std::runtime_error("Configured packages currently support Data and scenario asset folders");
        for (const auto& asset : fs::recursive_directory_iterator(entry.path())) {
            if (attributes(asset.path()) & FILE_ATTRIBUTE_DIRECTORY) continue;
            const auto extension = asset.path().extension().wstring();
            if (_wcsicmp(extension.c_str(), L".xml") != 0 && _wcsicmp(extension.c_str(), L".bhs") != 0)
                throw std::runtime_error("Unsupported asset in configured package: " + utf8(asset.path().wstring()));
            if (files.size() >= 512 || fs::file_size(asset.path()) > size_limit - total)
                throw std::runtime_error("Configured package exceeds its file or size limit");
            const auto relative = asset.path().lexically_relative(source);
            auto bytes = read_package_asset(source, relative, size_limit - total);
            total += bytes.size();
            if (!files.emplace(relative, std::move(bytes)).second)
                throw std::runtime_error("Duplicate configured asset path");
        }
    }
    return files;
}

struct Stage {
    fs::path path;
    std::vector<fs::path> files;
    std::set<fs::path> directories;
    bool published{};

    explicit Stage(const fs::path& game) {
        GUID id{};
        wchar_t name[40]{};
        if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, name, 40))
            throw std::runtime_error("Cannot name configured package staging folder");
        path = game / (std::wstring(L".ronmodbase-settings-") + name);
        if (!fs::create_directory(path)) throw std::runtime_error("Cannot create package staging folder");
    }
    ~Stage() {
        if (published) return;
        for (const auto& file : files) DeleteFileW(file.c_str());
        // Lexicographic reverse order places children before their parent.
        for (auto directory = directories.rbegin(); directory != directories.rend(); ++directory)
            RemoveDirectoryW(directory->c_str());
        RemoveDirectoryW(path.c_str());
    }
    void write(const fs::path& relative, std::string_view bytes) {
        const auto file = path / relative;
        for (auto parent = file.parent_path(); parent != path; parent = parent.parent_path())
            directories.insert(parent);
        files.push_back(file);
        additive_mods::write_immutable_content(file, bytes);
    }
};
}

PreparedPackage prepare_package(const fs::path& source, const Manifest& manifest, const Values& values) {
    if (manifest.bindings.empty() || !manifest.plugin.empty())
        throw std::runtime_error("Expected a configurable XML or BHS package");
    static_cast<void>(attributes(source));
    using additive_mods::NetworkMode;
    const auto source_contract = source / L"ronfixes-info.xml";
    auto source_mode = NetworkMode::networked;
    if (fs::exists(source_contract)) {
        static_cast<void>(attributes(source_contract));
        source_mode = additive_mods::load_mod_metadata(source_contract).network_mode;
    }
    const auto effective = resolve(manifest, values);
    Values bound_values;
    for (const auto& binding : manifest.bindings) {
        const auto option = std::ranges::find(manifest.options, binding.option, &Option::id);
        if (option == manifest.options.end()) throw std::runtime_error("Unknown bound setting " + binding.option);
        if (option->network_mode.value_or(source_mode) != source_mode)
            throw std::runtime_error("Data setting and package network modes differ. Place local data settings "
                                     "in a separate NetworkMode=0 overlay: " + option->id);
        bound_values.emplace(option->id, effective.at(option->id));
    }
    std::string settings = "RONMODBASE-MATCH-SETTINGS-1\r\n" + manifest.id + "\r\n";
    for (const auto& [id, value] : bound_values) settings += id + '=' + value + "\r\n";

    // Read each asset once. A source change while preparing a package must never
    // cause the renderer to reopen a different version of an inventoried file.
    PreparedPackage result;
    result.files = source_files(source);
    std::string source_identity;
    for (const auto& [relative, bytes] : result.files)
        source_identity += hash(utf8(relative.generic_wstring())) + hash(bytes);
    result.source_digest = hash(source_identity);

    auto rendered = render_artifacts(RenderRequest{result.files, manifest, effective});
    if (rendered.empty()) throw std::runtime_error("Settings did not produce any files");
    for (auto& artifact : rendered) {
        result.files.at(artifact.relative_path) = std::move(artifact.bytes);
        result.rendered.push_back(std::move(artifact.relative_path));
    }

    // Preserve the published format 1 digest, including its pre-rename BHS names.
    std::string identity = hash(settings) + (source_mode == NetworkMode::clientside ? '0' : '1');
    std::uintmax_t total{};
    for (const auto& [relative, bytes] : result.files) {
        if (bytes.size() > size_limit - total) throw std::runtime_error("Rendered package exceeds its size limit");
        total += bytes.size();
        identity += hash(utf8(relative.generic_wstring())) + hash(bytes);
    }
    result.digest = hash(identity);
    result.settings = std::move(settings);
    result.bound_values = std::move(bound_values);
    result.network_mode = source_mode;
    return result;
}

fs::path deploy_configured_package(const fs::path& game, const fs::path& source,
                                   const Manifest& manifest, const Values& values) {
    auto prepared = prepare_package(source, manifest, values);
    auto& files = prepared.files;
    const auto& digest = prepared.digest;
    const auto name = L"Configured " + additive_mods::to_wide(manifest.id) + L" " +
        additive_mods::to_wide(digest.substr(0, 12));
    for (const auto& relative : prepared.rendered) {
        if (_wcsicmp(relative.extension().c_str(), L".bhs") != 0) continue;
        auto entry = files.extract(relative);
        if (entry.empty()) throw std::runtime_error("Configured script missing from the package");
        const auto script = relative.stem().wstring() + L"-" +
            additive_mods::to_wide(digest.substr(0, 12)) + L".bhs";
        entry.key() = relative.parent_path() / script;
        const auto native_path = fs::path(L"mods") / name / entry.key();
        // Vanilla stores the selected BHS filename in a 180-byte UTF-8 field.
        if (utf8(native_path.wstring()).size() >= 180)
            throw std::runtime_error("Configured script path exceeds the game's path limit");
        if (!files.insert(std::move(entry)).inserted) throw std::runtime_error("Configured script name conflict");
    }

    std::uint64_t total{};
    std::set<fs::path> directories;
    std::string entries;
    for (const auto& [relative, bytes] : files) {
        if (relative.empty() || relative.is_absolute() || relative.has_root_name())
            throw std::runtime_error("Invalid configured asset path");
        for (const auto& part : relative) {
            if (part == L"." || part == L".." || part.native().contains(L':'))
                throw std::runtime_error("Invalid configured asset path");
        }
        total += bytes.size();
        for (auto parent = relative.parent_path(); !parent.empty(); parent = parent.parent_path())
            directories.insert(parent);
        auto native = relative;
        entries += "    <FILE path=\"" + xml_escape(native.make_preferred().wstring()) + "\" size=\"" +
            std::to_string(bytes.size()) + "\" directory=\"0\"/>\r\n";
    }
    std::string directory_entries;
    for (auto directory : directories)
        directory_entries += "    <FILE path=\"" + xml_escape(directory.make_preferred().wstring()) +
            "\" size=\"0\" directory=\"1\"/>\r\n";
    files.emplace(L"info.xml", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n<ROOT>\r\n"
        "  <INFO name=\"" + xml_escape(name) + "\" description=\"RONModBase configured package\" version=\"1\"/>\r\n"
        "  <FILES size=\"" + std::to_string(total) + "\" complete=\"1\">\r\n" +
        directory_entries + entries + "  </FILES>\r\n</ROOT>\r\n");
    // Keep normalized option values even if two inputs render identical bytes.
    files.emplace(L"ronmodbase-match-settings.txt", std::move(prepared.settings));
    if (prepared.network_mode == additive_mods::NetworkMode::clientside) {
        files.emplace(L"ronfixes-info.xml", "<ROOT format=\"2\">\r\n  <INFO id=\"configured." + digest +
            "\" name=\"" + xml_escape(name) + "\" description=\"Configured local package\" version=\"1.0.0\" "
            "networkMode=\"0\"/>\r\n</ROOT>\r\n");
    }

    const auto mods = game / L"mods";
    fs::create_directories(mods);
    static_cast<void>(attributes(mods));
    const auto output = mods / name;
    if (fs::exists(output)) {
        static_cast<void>(attributes(output));
        std::size_t count{};
        for (const auto& entry : fs::recursive_directory_iterator(output)) {
            if (attributes(entry.path()) & FILE_ATTRIBUTE_DIRECTORY) continue;
            const auto expected = files.find(entry.path().lexically_relative(output));
            if (expected == files.end() || fs::file_size(entry.path()) != expected->second.size() ||
                file_sha256(entry.path()) != hash(expected->second))
                throw std::runtime_error("Existing configured package no longer matches its content");
            ++count;
        }
        if (count != files.size()) throw std::runtime_error("Existing configured package is incomplete");
        return output;
    }
    Stage stage(game);
    for (const auto& [relative, bytes] : files) stage.write(relative, bytes);
    if (!MoveFileExW(stage.path.c_str(), output.c_str(), MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Cannot install configured package");
    stage.published = true;
    return output;
}
}
