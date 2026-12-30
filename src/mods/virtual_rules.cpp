#include "virtual_rules.hpp"
#include "virtual_cache.hpp"
#include "mod_settings_paths.hpp"
#include "fixes/additive_mods/rules.hpp"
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
std::string input_identity(const fs::path& root) {
    // All four files influence eligibility or meaning, including an optional network declaration.
    std::string hashes;
    for (const auto* name : {L"info.xml", static_cast<const wchar_t*>(manifest_filename), L"Data/rules.xml", L"ronfixes-info.xml"}) {
        const auto path = root / name;
        if (!fs::exists(path)) {
            if (name == std::wstring_view(L"ronfixes-info.xml")) continue;
            throw std::runtime_error("Missing virtual XML input");
        }
        validate_input(path);
        hashes += stable_file_sha256(path);
    }
    return hash_bytes(hashes);
}
std::string local_selection(const VirtualRules& rules) {
    // This local launcher check is separate from the portable, content-based cache key.
    return hash_bytes(utf8(rules.package.native()) + "\n" + rules.digest);
}
void check_assets(const fs::path& source) {
    validate_input(source.parent_path());
    validate_input(source);
    validate_input(source / L"info.xml");
    validate_input(source / manifest_filename);
    validate_input(source / L"Data");
    validate_input(source / L"Data" / L"rules.xml");
    for (const auto& entry : fs::directory_iterator(source / L"Data"))
        if (!same(entry.path().filename(), L"rules.xml"))
            throw std::runtime_error("Solo XML pilot requires Data/rules.xml alone (no patches or language variants)");
    if (fs::exists(source / L"scenario"))
        throw std::runtime_error("Use Configured export for packages containing scenarios");
}
}

PilotMode pilot_mode() {
    const auto mode = variable(request_key);
    if (mode.empty() || mode == L"off") return PilotMode::off;
    if (mode == L"observe") return PilotMode::observe;
    if (mode == L"solo") return PilotMode::solo;
    throw std::runtime_error("RONMODBASE_VIRTUAL_XML must be off, observe or solo");
}
fs::path pilot_package() { return fs::path(variable(L"RONMODBASE_VIRTUAL_PACKAGE")).lexically_normal(); }
fs::path pilot_presets(const fs::path& profile) {
    const fs::path path(variable(L"RONMODBASE_VIRTUAL_PRESET_DIR"));
    if (path.empty()) return preset_directory(profile, {});
    if (!path.is_absolute()) throw std::runtime_error("Expected absolute virtual preset directory");
    return path;
}
bool pilot_editor(const fs::path& package) {
    return pilot_mode() == PilotMode::solo && same(package.lexically_normal(), pilot_package());
}

bool VirtualRules::matches(const fs::path& resolved) const {
    if (mode == PilotMode::off || resolved.empty() || (resolved.has_root_name() && !resolved.is_absolute()))
        return false;
    const auto path = (resolved.is_absolute() ? resolved : game / resolved).lexically_normal();
    return same(source, path);
}
void VirtualRules::verify_source() const {
    check_assets(package);
    if (input_identity(package) != input_hash)
        throw std::runtime_error("XML source changed. Restart before using virtual settings.");
}

VirtualRules prepare_virtual_rules(PilotMode mode, const fs::path& game, const fs::path& package,
    const fs::path& presets, const fs::path& cache, const Values* preview) {
    if (mode == PilotMode::off) return {};
    const auto root = package.lexically_normal();
    if (!game.is_absolute() || !root.is_absolute() || root.filename().empty() ||
        !same(root.parent_path(), (game / L"mods").lexically_normal()) ||
        root.filename().native().find_first_of(L":*?") != std::wstring::npos ||
        root.filename().native().find_last_of(L" .") == root.filename().native().size()-1)
        throw std::runtime_error("Select a direct local mod folder under the game mods directory");
    check_assets(root);
    const auto original = input_identity(root);
    const auto manifest = load_manifest(root / manifest_filename);
    const auto values = preview ? *preview : load_preset(manifest, presets);
    const auto source = root / L"Data" / L"rules.xml";
    auto prepared = prepare_package(root, manifest, values);
    const auto file = prepared.files.find(fs::path(L"Data") / L"rules.xml");
    if (file == prepared.files.end() || prepared.files.size() != 1 || prepared.rendered.size() != 1 ||
        prepared.network_mode != additive_mods::NetworkMode::networked)
        throw std::runtime_error("Only a complete network-relevant rules.xml is supported by the Solo pilot");
    const auto& bytes = file->second;
    if (bytes.find("<?xml-stylesheet") != bytes.npos || bytes.find("http://www.w3.org/2001/XInclude") != bytes.npos ||
        bytes.find("schemaLocation") != bytes.npos || bytes.find("noNamespaceSchemaLocation") != bytes.npos)
        throw std::runtime_error("Virtual rules require self-contained XML");
    VirtualRules result{mode,game,root,source,
        hash_bytes("RONModBase-SoloRules-v1\n" + prepared.source_digest + "\n" + prepared.digest +
                   "\n" + original + "\n" + hash_bytes(bytes)),original,{}};
    result.verify_source();
    if (mode == PilotMode::solo) {
        result.output = cache_virtual_xml(cache, result.digest, bytes);
        if (result.output->path.native().size() >= MAX_PATH)
            throw std::runtime_error("Virtual XML cache path exceeds the supported game path length");
    }
    return result;
}
VirtualRules pilot_snapshot(const fs::path& game, const fs::path& profile, const Values* preview) {
    const auto mode = pilot_mode();
    if (mode == PilotMode::off) return {};
    const fs::path local(variable(L"LOCALAPPDATA"));
    if (!local.is_absolute()) throw std::runtime_error("Virtual XML requires local application storage");
    auto result = prepare_virtual_rules(mode, game, pilot_package(), pilot_presets(profile),
        local / L"RONModBase" / L"VirtualXML", preview);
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
    log.write("virtual_xml: preview " + utf8(rules.source.wstring()) + " " + rules.digest);
}
}
