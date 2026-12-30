#include "virtual_render.hpp"
#include "core/platform.hpp"
#include "fixes/additive_mods/rules.hpp"

#include <algorithm>
#include <stdexcept>

namespace rf::mod_settings {
namespace {
namespace fs = std::filesystem;
using additive_mods::NetworkMode;
constexpr std::uintmax_t template_limit = 8 * 1024 * 1024;
constexpr std::uintmax_t package_limit = 64 * 1024 * 1024;

std::string hash(std::string_view bytes) {
    return sha256({reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()});
}

void append_file(std::string& identity, const fs::path& name, std::string_view bytes) {
    // Each entry consists of two fixed-width digests, independent of drive or install folder.
    identity += hash(utf8(name.generic_wstring()));
    identity += hash(bytes);
}

bool present(const fs::path& path) {
    const auto flags = GetFileAttributesW(path.c_str());
    if (flags == INVALID_FILE_ATTRIBUTES) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) return false;
        throw std::runtime_error("Cannot inspect virtual XML input: " + utf8(path.wstring()));
    }
    if (flags & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE | FILE_ATTRIBUTE_REPARSE_POINT))
        throw std::runtime_error("Invalid or redirected virtual XML input: " + utf8(path.wstring()));
    return true;
}

fs::path canonical_target(const Binding& binding) {
    if (binding.kind == BindingKind::bhs_integer)
        throw std::runtime_error("Use Configured export for BHS or mixed XML/BHS bindings");
    auto name = binding.file;
    name.make_preferred();
    for (const auto* target : {L"Data\\rules.xml", L"Data\\unitrules.xml", L"Data\\buildingrules.xml",
                               L"Data\\techrules.xml", L"Data\\resourcerules.xml"}) {
        if (name.native().size() == std::wstring_view(target).size() &&
            CompareStringOrdinal(name.c_str(), static_cast<int>(name.native().size()), target, -1, TRUE) == CSTR_EQUAL)
            return target;
    }
    throw std::runtime_error("Unsupported virtual XML binding. Use Configured export: " + utf8(name.wstring()));
}

using Groups = std::map<fs::path, std::vector<Binding>, PackagePathLess>;

Groups binding_groups(const Manifest& manifest) {
    if (manifest.bindings.empty() || !manifest.plugin.empty())
        throw std::runtime_error("Expected a configurable XML data package with bindings");
    Groups groups;
    for (const auto& binding : manifest.bindings) {
        const auto target = canonical_target(binding);
        auto& group = groups[target];
        group.push_back(binding);
        group.back().file = target;
    }
    return groups;
}

constexpr auto metadata = L"ronfixes-info.xml";

template<class Consume>
std::string visit_inputs(const fs::path& package, const Groups& groups, Consume consume) {
    std::string identity = "RONModBase-VirtualXML-inputs-v1\n";
    append_file(identity, L"info.xml", read_package_asset(package, L"info.xml", template_limit));
    append_file(identity, manifest_filename, read_package_asset(package, manifest_filename, template_limit));
    if (present(package / metadata))
        append_file(identity, metadata, read_package_asset(package, metadata, template_limit));

    std::uintmax_t remaining = package_limit;
    for (const auto& [target, group] : groups) {
        // Only a complete document can serve as the base. Adjacent patches
        // never override an existing full file in the native selection.
        if (!present(package / target))
            throw std::runtime_error("Missing complete XML base. Use Configured export for patch-only inputs: " +
                                     utf8(target.wstring()));
        for (const auto* suffix : {L"", L".7", L".10", L".12", L".16"}) {
            auto path = target;
            path += suffix;
            if (*suffix && !present(package / path)) continue;
            auto bytes = read_package_asset(package, path, std::min(template_limit, remaining));
            remaining -= bytes.size();
            append_file(identity, path, bytes);
            consume(target, path, group, std::move(bytes));
        }
    }
    return hash(identity);
}

void check_document(std::string_view xml) {
    if (xml.contains("<?xml-stylesheet") || xml.contains("http://www.w3.org/2001/XInclude") ||
        xml.contains("schemaLocation") || xml.contains("noNamespaceSchemaLocation") || xml.contains("xml:base"))
        throw std::runtime_error("Virtual rules require self-contained XML");
}
}

std::string virtual_source_digest(const fs::path& package, const Manifest& manifest) {
    return visit_inputs(package, binding_groups(manifest), [](const auto&...) {});
}

VirtualRendered render_virtual_package(const fs::path& package, const Manifest& manifest, const Values& values) {
    const auto groups = binding_groups(manifest);
    const auto mode = present(package / metadata) ? additive_mods::load_mod_metadata(package / metadata).network_mode
                                                  : NetworkMode::networked;
    if (mode != NetworkMode::networked)
        throw std::runtime_error("Virtual gameplay XML must be network-relevant");

    const auto effective = resolve(manifest, values);
    Values bound;
    for (const auto& binding : manifest.bindings) {
        const auto option = std::ranges::find(manifest.options, binding.option, &Option::id);
        if (option == manifest.options.end() || option->scope != Scope::match)
            throw std::runtime_error("Unknown or non-match virtual setting: " + binding.option);
        if (option->network_mode.value_or(mode) != mode)
            throw std::runtime_error("Data setting and package network modes differ: " + option->id);
        bound.emplace(option->id, effective.at(option->id));
    }

    VirtualRendered result;
    auto single = manifest;
    std::uintmax_t remaining = package_limit;
    result.source_digest = visit_inputs(package, groups, [&](const fs::path& target, const fs::path& path,
                                                             const std::vector<Binding>& group, std::string bytes) {
        try {
            check_document(bytes);
            // The common renderer accepts .xml. Give it the exact variant's
            // bytes under its logical XML name and restore the suffix on output.
            single.bindings = group;
            PackageFiles input;
            input.emplace(target, std::move(bytes));
            auto rendered = render_artifacts(RenderRequest{input, single, effective});
            if (rendered.size() != 1 || rendered.front().bytes.size() > remaining)
                throw std::runtime_error("Invalid or oversized virtual XML result");
            auto& output = rendered.front().bytes;
            check_document(output);
            remaining -= output.size();
            result.files.emplace(path, std::move(output));
        } catch (const std::exception& e) {
            throw std::runtime_error(utf8(path.generic_wstring()) + ": " + e.what());
        }
    });

    std::string identity = "RONModBase-VirtualXML-renderer-v1\n" + result.source_digest + hash(manifest.id);
    for (const auto& [id, value] : bound) identity += hash(id) + hash(value);
    for (const auto& [path, bytes] : result.files) append_file(identity, path, bytes);
    result.digest = hash(identity);
    return result;
}
}
