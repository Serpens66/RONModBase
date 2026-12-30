#include "virtual_rules.hpp"
#include "virtual_cache.hpp"
#include "mod_settings_paths.hpp"
#include "virtual_render.hpp"
#include "installed_packages.hpp"
#include <algorithm>
#include <set>
#include <stdexcept>

namespace rf::mod_settings {
namespace {
namespace fs = std::filesystem;
constexpr auto request_key = L"RONMODBASE_VIRTUAL_XML";
constexpr auto snapshot_key = L"RONMODBASE_VIRTUAL_DIGEST";
std::wstring variable(const wchar_t* name) {
    const auto size = GetEnvironmentVariableW(name, nullptr, 0);
    if (!size) return {};
    std::wstring result(size, 0);
    if (GetEnvironmentVariableW(name, result.data(), size) != size - 1)
        throw std::runtime_error("Virtual XML environment changed");
    result.pop_back();
    return result;
}
bool same(const fs::path& a, const fs::path& b) {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}
std::string hash_bytes(std::string_view value) {
    return sha256({reinterpret_cast<const std::uint8_t*>(value.data()), value.size()});
}
void validate_input(const fs::path& path) {
    auto attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & (FILE_ATTRIBUTE_DEVICE | FILE_ATTRIBUTE_REPARSE_POINT)))
        throw std::runtime_error("Missing or redirected virtual XML input: " + utf8(path.wstring()));
}
std::string local_selection(const std::vector<VirtualRules>& packages) {
    std::string identity;
    for (const auto& rules : packages)
        identity += hash_bytes(utf8(rules.package.native())) + rules.digest;
    return hash_bytes(identity);
}
}

PilotMode pilot_mode() {
    const auto mode = variable(request_key);
    if (mode.empty() || mode == L"off") return PilotMode::off;
    if (mode == L"observe") return PilotMode::observe;
    if (mode == L"solo") return PilotMode::solo;
    throw std::runtime_error("RONMODBASE_VIRTUAL_XML must be off, observe or solo");
}
std::vector<fs::path> pilot_packages() {
    const auto list = variable(L"RONMODBASE_VIRTUAL_PACKAGE");
    std::vector<fs::path> packages;
    if (list.empty()) return packages;
    for (size_t start = 0;;) {
        const auto end = list.find(L';', start);
        fs::path path(list.substr(start, end-start));
        if (!path.is_absolute() || std::ranges::find(path, fs::path(L"..")) != path.end())
            throw std::runtime_error("Expected absolute virtual package paths");
        packages.push_back(path.lexically_normal());
        if (end == list.npos) break;
        start = end+1;
    }
    std::ranges::sort(packages, PackagePathLess{});
    return packages;
}

bool virtual_package_root(const fs::path& game, const fs::path& package) {
    if (!game.is_absolute() || !package.is_absolute() ||
        std::ranges::find(package, fs::path(L"..")) != package.end()) return false;
    const auto root = package.lexically_normal();
    const auto id = root.filename().native();
    if (id.empty() || id.find_first_of(L":*?") != id.npos || id.back() == L' ' || id.back() == L'.') return false;
    if (same(root.parent_path(), (game / L"mods").lexically_normal())) return true;
    if (id.front() == L'0' || id.find_first_not_of(L"0123456789") != id.npos ||
        id.size() > 20 || (id.size() == 20 && id > L"18446744073709551615")) return false;
    for (const auto& library : mods::steam_workshop_roots(game))
        if (same(root.parent_path(), library.lexically_normal())) return true;
    return false;
}
fs::path pilot_presets(const fs::path& profile) {
    const fs::path path(variable(L"RONMODBASE_VIRTUAL_PRESET_DIR"));
    if (path.empty()) return preset_directory(profile, {});
    if (!path.is_absolute()) throw std::runtime_error("Expected absolute virtual preset directory");
    return path;
}
bool pilot_editor(const fs::path& package) {
    if (pilot_mode() != PilotMode::solo) return false;
    for (const auto& root : pilot_packages())
        if (same(package.lexically_normal(),root)) return true;
    return false;
}

const VirtualEntry* VirtualRules::find(const fs::path& resolved) const {
    if (mode == PilotMode::off || resolved.empty() || (!resolved.is_absolute() && resolved.has_root_path()) ||
        std::ranges::find(resolved, fs::path(L"..")) != resolved.end()) return nullptr;
    const auto path = (resolved.is_absolute() ? resolved : game / resolved).lexically_normal();
    for (const auto& file : files)
        if (same(file.source, path)) return &file;
    return nullptr;
}
bool VirtualRules::matches(const fs::path& resolved) const { return find(resolved) != nullptr; }

void VirtualRules::verify_source() const {
    validate_input(package.parent_path());
    validate_input(package);
    validate_input(package / L"Data");
    if (virtual_source_digest(package, manifest) != input_hash)
        throw std::runtime_error("XML source changed. Restart before using virtual settings.");
}

VirtualRules prepare_virtual_rules(PilotMode mode, const fs::path& game, const fs::path& package,
    const fs::path& presets, const fs::path& cache, const Values* preview) {
    if (mode == PilotMode::off) return {};
    if (!virtual_package_root(game, package))
        throw std::runtime_error("Select a direct local mod or installed Workshop item");
    const auto root = package.lexically_normal();
    for (const auto& input : {root.parent_path(),root,root/L"Data",root/manifest_filename}) validate_input(input);
    const auto before = stable_file_sha256(root / manifest_filename);
    auto manifest = load_manifest(root / manifest_filename);
    const auto original = virtual_source_digest(root, manifest);
    const auto values = preview ? *preview : load_preset(manifest, presets);
    auto prepared = render_virtual_package(root, manifest, values);
    if (original != prepared.source_digest || before != stable_file_sha256(root / manifest_filename))
        throw std::runtime_error("XML source changed during preparation");
    VirtualRules result{mode,game,root,prepared.digest,original,std::move(manifest),{}};
    result.verify_source();
    for (const auto& [relative, bytes] : prepared.files) {
        VirtualEntry file{root / relative,{}};
        if (mode == PilotMode::solo) {
            const auto key = hash_bytes(result.digest + utf8(relative.generic_wstring()));
            file.output = cache_virtual_xml(cache, key, bytes);
            if (file.output->path.native().size() >= MAX_PATH)
                throw std::runtime_error("Virtual XML cache path exceeds the supported game path length");
        }
        result.files.push_back(std::move(file));
    }
    return result;
}
std::vector<VirtualRules> pilot_snapshot(const fs::path& game, const fs::path& profile,
                                        const Values* preview, const fs::path& source) {
    const auto mode = pilot_mode();
    if (mode == PilotMode::off) return {};
    const fs::path local(variable(L"LOCALAPPDATA"));
    if (!local.is_absolute()) throw std::runtime_error("Virtual XML requires local application storage");
    std::vector<VirtualRules> result;
    std::set<std::string> ids;
    bool matched = false;
    for (const auto& package : pilot_packages()) {
        const bool editing = preview && same(source.lexically_normal(), package);
        matched |= editing;
        auto rules = prepare_virtual_rules(mode, game, package, pilot_presets(profile),
            local / L"RONModBase" / L"VirtualXML", editing ? preview : nullptr);
        if (!ids.insert(rules.manifest.id).second) throw std::runtime_error("Duplicate virtual package ID");
        result.push_back(std::move(rules));
    }
    if (result.empty() || (preview && !matched)) throw std::runtime_error("Missing virtual XML package");
    if (!preview) {
        const auto expected = variable(snapshot_key);
        if (!expected.empty() && utf8(expected) != local_selection(result))
            throw std::runtime_error("Virtual XML selection changed after launcher preview");
    }
    return result;
}
void pilot_launch(const fs::path& game, const fs::path& profile, bool safe, Log& log) {
    if (safe && !SetEnvironmentVariableW(request_key,L"off"))
        throw std::runtime_error("Could not disable virtual XML during recovery");
    if (pilot_mode() == PilotMode::off) return;
    SetEnvironmentVariableW(snapshot_key,nullptr);
    auto rules = pilot_snapshot(game,profile);
    const auto selection = local_selection(rules);
    const std::wstring key(selection.begin(),selection.end());
    if (!SetEnvironmentVariableW(snapshot_key,key.c_str())) throw std::runtime_error("Cannot publish virtual XML digest");
    for (const auto& package : rules)
        log.write("virtual_xml: preview " + utf8(package.package.wstring()) + " " + package.digest);
}
}
