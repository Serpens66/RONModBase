#include "package_set.hpp"
#include "core/features.hpp"
#include "core/platform.hpp"
#include "fixes/additive_mods/xml_combination.hpp"

#include <algorithm>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>

namespace rf::mods {
namespace {
namespace fs = std::filesystem;
using additive_mods::NetworkMode;
using additive_mods::parse_mod_version;

constexpr std::string_view manifest_name = "ronfixes-info.xml";

std::string location(const fs::path& path) {
    return rf::utf8(path.generic_wstring());
}

struct WindowsPathLess {
    bool operator()(const std::wstring& left, const std::wstring& right) const {
        constexpr auto max_length = (std::numeric_limits<int>::max)();
        if (left.size() > max_length || right.size() > max_length)
            throw std::runtime_error("Package path exceeds Windows comparison limits");
        const int result = CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
                                                right.data(), static_cast<int>(right.size()), TRUE);
        if (!result) throw std::runtime_error("Could not compare package paths");
        return result == CSTR_LESS_THAN;
    }
};

bool is_manifest(std::string_view path) {
    if (path.size() != manifest_name.size()) return false;
    return std::ranges::equal(path, manifest_name, [](char left, char right) {
        const auto lower = left >= 'A' && left <= 'Z' ? left - 'A' + 'a' : left;
        return lower == right;
    });
}

bool native_workshop_delivery(std::span<const PackageFile> files) {
    constexpr std::string_view plugins = "plugins/";
    constexpr std::string_view dll = ".dll";
    bool has_manifest = false;
    bool has_plugin = false;
    for (const auto& file : files) {
        std::string_view path = file.relative_path;
        if (path == "ronmodbase-workshop.ini") {
            has_manifest = true;
            continue;
        }
        if (path.starts_with(plugins) && path.ends_with(dll) &&
            valid_feature_id(path.substr(plugins.size(), path.size() - plugins.size() - dll.size()))) {
            has_plugin = true;
            continue;
        }
        if (path.starts_with("licenses/")) {
            path.remove_prefix(9);
            if (!path.contains('/') && (path.ends_with("-LICENSE") || path.ends_with("-LICENSE.txt")))
                continue;
        }
        return false;
    }
    return has_manifest && has_plugin;
}

void append_field(std::string& data, std::string_view value) {
    data += std::to_string(value.size());
    data += ':';
    data += value;
}

std::string digest(std::string_view data) {
    return rf::sha256(std::span(reinterpret_cast<const std::uint8_t*>(data.data()), data.size()));
}

DWORD checked_attributes(const fs::path& path) {
    const auto flags = GetFileAttributesW(path.c_str());
    if (flags == INVALID_FILE_ATTRIBUTES)
        throw std::runtime_error("Cannot inspect package path: " + location(path));
    if (flags & FILE_ATTRIBUTE_REPARSE_POINT)
        throw std::runtime_error("Package path is a reparse point: " + location(path));
    return flags;
}

std::vector<PackageFile> inventory(const fs::path& root) {
    std::set<std::wstring, WindowsPathLess> paths;
    std::vector<PackageFile> files;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        const auto attributes = checked_attributes(entry.path());
        const auto relative = entry.path().lexically_relative(root).generic_wstring();
        if (!paths.insert(relative).second)
            throw std::runtime_error("Case-insensitive path collision in " + location(root) +
                                     ": " + rf::utf8(relative));
        if (attributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (!entry.is_regular_file())
            throw std::runtime_error("Package contains a non-regular file: " + location(entry.path()));

        const auto size = fs::file_size(entry.path());
        const auto modified = fs::last_write_time(entry.path());
        auto sha256 = rf::file_sha256(entry.path());
        if (size != fs::file_size(entry.path()) || modified != fs::last_write_time(entry.path()))
            throw std::runtime_error("Package file changed during inspection: " + location(entry.path()));
        files.push_back({rf::utf8(relative), size, std::move(sha256)});
    }
    std::ranges::sort(files, {}, &PackageFile::relative_path);
    return files;
}

Package inspect_package(const fs::path& input) {
    if (input.empty()) throw std::runtime_error("Empty package directory");
    const auto root = fs::absolute(input).lexically_normal();
    if (!(checked_attributes(root) & FILE_ATTRIBUTE_DIRECTORY))
        throw std::runtime_error("Package path is not a directory: " + location(root));

    auto files = inventory(root);
    const auto manifest = std::ranges::find_if(files, [](const auto& file) {
        return is_manifest(file.relative_path);
    });
    if (manifest == files.end())
        throw std::runtime_error("Package has no ronfixes-info.xml: " + location(root));
    const auto manifest_path = root / additive_mods::to_wide(manifest->relative_path);
    auto metadata = additive_mods::load_mod_metadata(manifest_path);
    if (rf::file_sha256(manifest_path) != manifest->sha256)
        throw std::runtime_error("Package manifest changed during inspection: " + location(manifest_path));

    return {root, std::move(metadata), std::move(files), {}};
}

using PackageIndex = std::map<std::string_view, const Package*, std::less<>>;

PackageIndex index_packages(const PackageSet& set) {
    PackageIndex index;
    for (const auto& package : set.packages) {
        const auto [match, added] = index.try_emplace(package.metadata.id, &package);
        if (!added)
            throw std::runtime_error("Duplicate package ID " + package.metadata.id + ": " +
                                     location(match->second->root) + " and " + location(package.root));
    }
    return index;
}

void validate_dependencies(const PackageSet& set, const PackageIndex& packages) {
    enum class Visit { active, done };
    std::map<std::string_view, Visit, std::less<>> visited;
    std::vector<std::string_view> stack;
    const auto walk = [&](auto&& recurse, const Package& package) -> void {
        const auto id = std::string_view(package.metadata.id);
        const auto [entry, added] = visited.try_emplace(id, Visit::active);
        if (!added) {
            if (entry->second == Visit::done) return;
            std::string message = "Package dependency cycle: ";
            for (auto part : std::span(stack).subspan(
                 static_cast<std::size_t>(std::ranges::find(stack, id) - stack.begin()))) {
                message += part;
                message += " -> ";
            }
            throw std::runtime_error(message + std::string(id));
        }
        stack.push_back(id);
        std::set<std::string_view, std::less<>> requirements;
        for (const auto& dependency : package.metadata.dependencies) {
            if (!requirements.insert(dependency.id).second)
                throw std::runtime_error(package.metadata.id + " repeats dependency " + dependency.id);
            const auto target = packages.find(dependency.id);
            if (target == packages.end())
                throw std::runtime_error(package.metadata.id + " requires missing package " + dependency.id);
            const auto version = parse_mod_version(rf::utf8(target->second->metadata.version));
            if ((dependency.minimum && version < *dependency.minimum) ||
                (dependency.maximum && *dependency.maximum < version))
                throw std::runtime_error(package.metadata.id + " has an incompatible dependency " +
                                         dependency.id + " version " +
                                         rf::utf8(target->second->metadata.version));
            recurse(recurse, *target->second);
        }
        stack.pop_back();
        entry->second = Visit::done;
    };
    for (const auto& package : set.packages) walk(walk, package);
}

bool networked(const Package& package) {
    return package.metadata.network_mode == NetworkMode::networked;
}

std::vector<PackageOverlap> find_overlaps(const PackageSet& set) {
    std::map<std::wstring, PackageOverlap, WindowsPathLess> providers;
    for (const auto& package : set.packages) {
        for (const auto& file : package.files) {
            if (is_manifest(file.relative_path)) continue;
            auto [entry, added] = providers.try_emplace(additive_mods::to_wide(file.relative_path));
            if (added) entry->second.relative_path = file.relative_path;
            entry->second.package_ids.push_back(package.metadata.id);
        }
    }

    std::vector<PackageOverlap> result;
    for (auto& [path, overlap] : providers)
        if (overlap.package_ids.size() > 1) result.push_back(std::move(overlap));
    return result;
}

void compare_files(const Package& local, const Package& peer, std::vector<std::string>& differences) {
    auto lhs = local.files.begin();
    auto rhs = peer.files.begin();
    const auto add = [&](std::string_view path, std::string_view difference) {
        differences.push_back(local.metadata.id + "/" + std::string(path) + ": " + std::string(difference));
    };
    while (lhs != local.files.end() || rhs != peer.files.end()) {
        if (lhs != local.files.end() && is_manifest(lhs->relative_path)) {
            ++lhs;
            continue;
        }
        if (rhs != peer.files.end() && is_manifest(rhs->relative_path)) {
            ++rhs;
            continue;
        }
        if (rhs == peer.files.end() || (lhs != local.files.end() && lhs->relative_path < rhs->relative_path)) {
            add(lhs++->relative_path, "file missing on peer");
        } else if (lhs == local.files.end() || rhs->relative_path < lhs->relative_path) {
            add(rhs++->relative_path, "file missing locally");
        } else {
            if (lhs->size != rhs->size || lhs->sha256 != rhs->sha256)
                add(lhs->relative_path, "file content differs");
            ++lhs;
            ++rhs;
        }
    }
}

std::vector<std::string_view> shared_network_order(const PackageSet& set, const PackageIndex& other) {
    std::vector<std::string_view> order;
    for (const auto& package : set.packages) {
        const auto match = other.find(package.metadata.id);
        if (networked(package) && match != other.end() && networked(*match->second))
            order.push_back(package.metadata.id);
    }
    return order;
}

std::string describe_order(std::span<const std::string_view> order) {
    std::string result;
    for (auto id : order) {
        if (!result.empty()) result += ", ";
        result += id;
    }
    return result;
}


std::string dependency_contract(const Package& package) {
    std::vector<const additive_mods::ModDependency*> dependencies;
    for (const auto& dependency : package.metadata.dependencies) dependencies.push_back(&dependency);
    std::ranges::sort(dependencies, {}, &additive_mods::ModDependency::id);
    std::string result;
    for (const auto* dependency : dependencies) {
        append_field(result, dependency->id);
        append_field(result, dependency->minimum ? dependency->minimum->text() : std::string_view{});
        append_field(result, dependency->maximum ? dependency->maximum->text() : std::string_view{});
    }
    if (!package.metadata.native_features.empty()) {
        append_field(result, "native-features-v1");
        auto required = package.metadata.native_features;
        std::ranges::sort(required);
        for (const auto& feature : required) append_field(result, feature);
    }
    return result;
}

}

std::vector<PackageFingerprintItem> installed_package_fingerprints(const PackageSet& packages) {
    std::vector<PackageFingerprintItem> items;
    for (const auto& package : packages.packages) {
        if (!networked(package)) continue;
        std::string contract;
        append_field(contract, rf::utf8(package.metadata.version));
        append_field(contract, dependency_contract(package));
        append_field(contract, package.payload_sha256);
        items.push_back({package.metadata.id, digest(contract)});
    }
    return items;
}

namespace {
void append_xml_loader_contract(std::string& contract, const std::vector<PackageFile>& files,
                                const ActiveXmlLoader& loader) {
    if (!std::ranges::any_of(files, [](const auto& file) {
            return _stricmp(file.relative_path.c_str(), "info.xml") == 0;
        })) return;
    bool has_gameplay_patch = false;
    bool locale_dependent = false;
    std::set<fs::path> stock_inputs;
    for (const auto& file : files) {
        auto relative = fs::path(additive_mods::to_wide(file.relative_path));
        if (!additive_mods::valid_xml_combination_path(relative)) continue;
        if (additive_mods::is_presentation_xml_path(relative)) continue;
        auto name = relative.filename().wstring();
        for (auto& ch : name) if (ch >= L'A' && ch <= L'Z') ch += L'a' - L'A';
        const auto extension = name.rfind(L".xml");
        const auto suffix = name.substr(extension + 4);
        const bool patch = name.substr(0, extension).ends_with(L".patch");
        if (!patch && suffix.empty()) continue;
        has_gameplay_patch = true;
        if (!suffix.empty()) locale_dependent = true;
        if (!patch) continue;

        name.erase(extension - 6, 6);
        const auto input = relative.parent_path() / name;
        stock_inputs.insert(input);
        // An unsuffixed patch may be active only when Vanilla falls back to English.
        if (suffix.empty()) {
            for (const std::wstring_view locale : {L".7", L".10", L".12", L".16"}) {
                const auto localized = relative.parent_path() / (name + std::wstring(locale));
                if (!fs::is_regular_file(loader.game_root / localized)) continue;
                locale_dependent = true;
                stock_inputs.insert(localized);
            }
        }
    }
    if (!has_gameplay_patch) return;
    if (!loader.available)
        throw std::runtime_error("The selected game data needs RONModBase XML patch support");
    append_field(contract, "xml-loader-v2");
    if (locale_dependent) append_field(contract, loader.language);
    for (const auto& input : stock_inputs) {
        const auto stock = loader.game_root / input;
        append_field(contract, location(input));
        append_field(contract, fs::is_regular_file(stock) ? stable_file_sha256(stock) : "missing");
    }
}
}

namespace {

std::string fingerprint_packages(std::span<const ActivePackage> packages,
                                 std::vector<PackageFingerprintItem>* items,
                                 const ActiveXmlLoader* loader, bool explicit_selection) {
    std::set<std::string, std::less<>> identities;
    std::string fingerprint = "RONModBase active packages v1\n";
    for (const auto& active : packages) {
        const auto root = fs::absolute(active.root).lexically_normal();
        if (!(checked_attributes(root) & FILE_ATTRIBUTE_DIRECTORY))
            throw std::runtime_error("Active package path is not a directory: " + location(root));
        const auto manifest = root / L"ronfixes-info.xml";
        const auto attributes = GetFileAttributesW(manifest.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES && GetLastError() != ERROR_FILE_NOT_FOUND)
            throw std::runtime_error("Cannot inspect active package manifest: " + location(manifest));

        std::string identity;
        std::string version;
        std::string dependencies;
        std::vector<PackageFile> payload;
        if (attributes != INVALID_FILE_ATTRIBUTES) {
            if (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
                throw std::runtime_error("Invalid active package manifest: " + location(manifest));
            const auto mode = additive_mods::load_mod_metadata(manifest).network_mode;
            if (!explicit_selection && mode == NetworkMode::clientside) continue;
            auto package = inspect_package(root);
            if (package.metadata.network_mode != mode)
                throw std::runtime_error("Active package mode changed during inspection: " + location(root));
            if (!explicit_selection && loader && !loader->additive_rules &&
                !package.metadata.native_features.empty() && additive_mods::inert_rules_fragment(root)) continue;
            identity = "declared:" + package.metadata.id;
            version = rf::utf8(package.metadata.version);
            additive_mods::require_native_features(package.metadata,
                loader ? std::span<const std::string>(loader->native_features) : std::span<const std::string>{},
                loader && loader->native_features_available);
            dependencies = dependency_contract(package);
            payload = std::move(package.files);
        } else {
            payload = inventory(root);
            if (std::ranges::any_of(payload, [](const auto& file) { return is_manifest(file.relative_path); }))
                throw std::runtime_error("Active package mode changed during inspection: " + location(root));
            // A native-only Workshop delivery can also appear in the game's registry.
            // The plugin fingerprint already covers its effective DLLs and settings.
            // A mixed delivery still has an independent game-data fingerprint.
            if (!explicit_selection && active.workshop_id && native_workshop_delivery(payload)) continue;
            identity = active.workshop_id ? "workshop:" + std::to_string(active.workshop_id)
                                          : "local:" + location(root.filename());
        }
        if (payload.empty() || !identities.insert(identity).second)
            throw std::runtime_error("Empty or duplicate active package: " + identity);
        std::string files;
        for (const auto& file : payload) {
            if (is_manifest(file.relative_path)) continue;
            append_field(files, file.relative_path);
            append_field(files, std::to_string(file.size));
            append_field(files, file.sha256);
        }
        if (files.empty()) throw std::runtime_error("Active package has no payload: " + identity);
        append_field(fingerprint, identity);
        std::string contract;
        append_field(contract, version);
        append_field(contract, dependencies);
        append_field(contract, digest(files));
        if (loader) append_xml_loader_contract(contract, payload, *loader);
        fingerprint += contract;
        if (items) items->push_back({std::move(identity), digest(contract)});
    }
    return digest(fingerprint);
}

}

std::string active_packages_fingerprint(std::span<const ActivePackage> packages,
                                        std::vector<PackageFingerprintItem>* items,
                                        const ActiveXmlLoader* loader) {
    return fingerprint_packages(packages, items, loader, false);
}

std::string selected_package_fingerprint(const ActivePackage& package, const ActiveXmlLoader& loader) {
    return fingerprint_packages(std::span(&package, 1), nullptr, &loader, true);
}

PackageSet inspect_package_set(std::span<const std::filesystem::path> roots) {
    PackageSet set;
    set.packages.reserve(roots.size());
    for (const auto& root : roots) set.packages.push_back(inspect_package(root));
    finalize_package_set(set);
    return set;
}


void finalize_package_set(PackageSet& set) {
    for (auto& package : set.packages) {
        if (!additive_mods::valid_mod_id(package.metadata.id))
            throw std::runtime_error("Invalid package ID: " + package.metadata.id);
        (void)parse_mod_version(rf::utf8(package.metadata.version));
        if (package.metadata.network_mode != NetworkMode::clientside &&
            package.metadata.network_mode != NetworkMode::networked)
            throw std::runtime_error(package.metadata.id + ": invalid NetworkMode");
        for (const auto& dependency : package.metadata.dependencies) {
            if (!additive_mods::valid_mod_id(dependency.id))
                throw std::runtime_error(package.metadata.id + ": invalid dependency ID " + dependency.id);
            if (dependency.minimum && dependency.maximum && *dependency.maximum < *dependency.minimum)
                throw std::runtime_error(package.metadata.id + ": inverted version range for " + dependency.id);
        }

        std::ranges::sort(package.files, {}, &PackageFile::relative_path);
        std::map<std::wstring, bool, WindowsPathLess> paths;
        std::string payload = "RoNFixes payload v1\n";
        for (const auto& file : package.files) {
            const auto path = std::string_view(file.relative_path);
            std::size_t component_start = 0;
            for (;;) {
                const auto end = path.find('/', component_start);
                const auto part = path.substr(component_start, end - component_start);
                if (part.empty() || part.ends_with('.') || part.ends_with(' ') ||
                    part.find_first_of("\\:*?\"<>|") != part.npos ||
                    std::ranges::any_of(part, [](unsigned char ch) { return ch < 0x20; }))
                    throw std::runtime_error(package.metadata.id + ": invalid relative path " + file.relative_path);
                const bool is_file = end == path.npos;
                const auto spelling = additive_mods::to_wide(path.substr(0, end));
                const auto [entry, added] = paths.try_emplace(spelling, is_file);
                if (!added && (is_file || entry->second || entry->first != spelling))
                    throw std::runtime_error(package.metadata.id + ": duplicate or colliding path " +
                                             file.relative_path);
                if (is_file) break;
                component_start = end + 1;
            }
            if (file.sha256.size() != 64 || !std::ranges::all_of(file.sha256, [](char ch) {
                return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
            }))
                throw std::runtime_error(package.metadata.id + ": invalid SHA-256 for " + file.relative_path);
            // Presentation metadata may vary while the selected payload stays the same.
            if (is_manifest(path)) continue;
            append_field(payload, path);
            append_field(payload, std::to_string(file.size));
            append_field(payload, file.sha256);
        }
        package.payload_sha256 = digest(payload);
    }

    validate_dependencies(set, index_packages(set));
    set.overlaps = find_overlaps(set);

    std::string network = "RoNFixes selected networked packages v1\n";
    for (const auto& package : set.packages) {
        if (!networked(package)) continue;
        append_field(network, package.metadata.id);
        append_field(network, rf::utf8(package.metadata.version));
        append_field(network, dependency_contract(package));
        append_field(network, package.payload_sha256);
    }
    set.network_sha256 = digest(network);
}


std::vector<std::string> compare_package_sets(const PackageSet& local, const PackageSet& peer) {
    const auto local_index = index_packages(local);
    const auto peer_index = index_packages(peer);
    std::vector<std::string> differences;
    for (const auto& package : local.packages) {
        const auto& id = package.metadata.id;
        const auto match = peer_index.find(id);
        if (match == peer_index.end()) {
            if (networked(package)) differences.push_back(id + ": networked package missing on peer");
            continue;
        }

        const auto& other = *match->second;
        if (networked(package) != networked(other)) {
            differences.push_back(id + ": NetworkMode differs (local " +
                                  (networked(package) ? "Networked" : "Clientside") +
                                  ", peer " + (networked(other) ? "Networked" : "Clientside") + ")");
            continue;
        }
        if (!networked(package)) continue;

        if (package.metadata.version != other.metadata.version)
            differences.push_back(id + ": version differs (local " + rf::utf8(package.metadata.version) +
                                  ", peer " + rf::utf8(other.metadata.version) + ")");
        if (dependency_contract(package) != dependency_contract(other))
            differences.push_back(id + ": dependency declarations differ");
        const auto reported = differences.size();
        compare_files(package, other, differences);
        if (package.payload_sha256 != other.payload_sha256 && differences.size() == reported)
            differences.push_back(id + ": payload hash differs");
    }

    for (const auto& package : peer.packages) {
        if (networked(package) && !local_index.contains(package.metadata.id))
            differences.push_back(package.metadata.id + ": networked package missing locally");
    }
    const auto local_order = shared_network_order(local, peer_index);
    const auto peer_order = shared_network_order(peer, local_index);
    if (local_order != peer_order)
        differences.push_back("Networked package order differs (local: " + describe_order(local_order) +
                              "; peer: " + describe_order(peer_order) + ")");
    if (differences.empty() && local.network_sha256 != peer.network_sha256)
        differences.push_back("Selected networked package fingerprint differs");
    return differences;
}

}
