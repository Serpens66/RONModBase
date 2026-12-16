#include "session_snapshot.hpp"
#include "core/platform.hpp"
#include "core/features.hpp"

#include <algorithm>
#include <charconv>
#include <initializer_list>
#include <set>
#include <stdexcept>
#include <utility>
#include <windows.h>

namespace rf::mods {
namespace {
using additive_mods::ModDependency;
using additive_mods::NetworkMode;
using additive_mods::parse_mod_version;
using additive_mods::to_wide;
using additive_mods::valid_mod_id;

constexpr std::string_view snapshot_header = "RoNFixes session snapshot v1";
constexpr std::string_view gameplay_header = "RoNFixes gameplay fingerprint v1";
constexpr std::size_t max_field_bytes = 64 * 1024;
constexpr std::size_t max_packages = 1024;
constexpr std::size_t max_list_entries = 65536;
using Entries = std::map<std::string, std::string>;

void require(bool ok, std::string_view message) {
    if (!ok) throw std::runtime_error(std::string(message));
}

bool is_literal(char c) {
    const auto byte = static_cast<unsigned char>(c);
    return byte >= 32 && byte != 127;
}

void check_sha256(std::string_view digest) {
    require(digest.size() == 64 && std::ranges::all_of(digest, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    }), "Expected a lowercase 64-digit SHA-256 digest");
}

void check_key(std::string_view value) {
    require(!value.empty() && std::ranges::all_of(value, is_literal),
            "Expected a nonempty snapshot key without control characters");
}

struct PathLess {
    bool operator()(const std::wstring& left, const std::wstring& right) const {
        const auto result = CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
                                                 right.data(), static_cast<int>(right.size()), TRUE);
        if (!result) throw std::runtime_error("Could not compare snapshot paths");
        return result == CSTR_LESS_THAN;
    }
};

using Paths = std::map<std::wstring, bool, PathLess>;

void check_relative_path(std::string_view path, Paths& seen) {
    check_key(path);
    require(path.find_first_of("\\:*?\\\"<>|") == path.npos,
            "Expected a portable relative snapshot path");
    std::size_t start = 0;
    for (;;) {
        const auto end = path.find('/', start);
        const auto component = path.substr(start, end - start);
        require(!component.empty() && component.back() != '.' && component.back() != ' ',
                "Invalid snapshot path component");
        auto base = std::string(component.substr(0, component.find('.')));
        std::ranges::transform(base, base.begin(), [](char c) {
            return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        });
        const bool numbered_device = base.size() == 4 && (base.starts_with("com") || base.starts_with("lpt"))
            && base.back() >= '1' && base.back() <= '9';
        require(base != "con" && base != "prn" && base != "aux" && base != "nul" && !numbered_device,
                "Reserved name in snapshot path");

        const bool file = end == path.npos;
        const auto spelling = to_wide(path.substr(0, end));
        const auto [entry, added] = seen.try_emplace(spelling, file);
        require(added || (!file && !entry->second && entry->first == spelling),
                "Duplicate or colliding snapshot path");
        if (file) return;
        start = end + 1;
    }
}

template<class Unsigned>
Unsigned read_unsigned(std::string_view text) {
    Unsigned result{};
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
    require(!text.empty() && (text.size() == 1 || text.front() != '0') &&
            parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size(),
            "Invalid unsigned number in snapshot");
    return result;
}

void check_context(std::string_view context) {
    require(valid_mod_id(context), "Expected a nonempty snapshot context ID");
}

void append_field(std::string& text, std::string_view field) {
    require(field.size() <= max_field_bytes, "Snapshot field exceeds size limit");
    static_cast<void>(to_wide(field));
    text += '\t';
    for (char c : field) {
        switch (c) {
        case '\\': text += "\\\\"; break;
        case '\t': text += "\\t"; break;
        case '\r': text += "\\r"; break;
        case '\n': text += "\\n"; break;
        default:
            require(is_literal(c), "Unexpected control character in snapshot");
            text += c;
        }
    }
}

void write_row(std::string& text, std::string_view tag, std::initializer_list<std::string_view> fields = {}) {
    text += tag;
    for (auto field : fields) append_field(text, field);
    text += '\n';
    require(text.size() <= session_snapshot_max_bytes, "Snapshot exceeds size limit");
}

std::string unescape(std::string_view field) {
    require(field.size() <= 2 * max_field_bytes, "Snapshot field exceeds size limit");
    std::string value;
    value.reserve(field.size());
    while (!field.empty()) {
        char c = field.front();
        field.remove_prefix(1);
        require(is_literal(c), "Unexpected control character in snapshot");
        if (c == '\\') {
            require(!field.empty(), "Incomplete snapshot escape");
            switch (field.front()) {
            case '\\': c = '\\'; break;
            case 't': c = '\t'; break;
            case 'r': c = '\r'; break;
            case 'n': c = '\n'; break;
            default: throw std::runtime_error("Unknown snapshot escape");
            }
            field.remove_prefix(1);
        }
        value += c;
    }
    require(value.size() <= max_field_bytes, "Snapshot field exceeds size limit");
    static_cast<void>(to_wide(value));
    return value;
}

class Rows {
    std::string_view remaining_;

public:
    explicit Rows(std::string_view text) : remaining_(text) {
        require(text.size() <= session_snapshot_max_bytes, "Snapshot exceeds size limit");
        require(take_line() == snapshot_header, "Unsupported session snapshot format");
    }

    bool next_is(std::string_view tag) const {
        if (remaining_.empty()) return false;
        const auto boundary = remaining_.find_first_of("\t\r\n");
        return remaining_.substr(0, boundary) == tag;
    }

    bool empty() const noexcept { return remaining_.empty(); }

    std::vector<std::string> expect(std::string_view tag, std::size_t count) {
        auto row = take_line();
        auto tab = row.find('\t');
        require(row.substr(0, tab) == tag, "Expected snapshot row " + std::string(tag));
        std::vector<std::string> fields;
        fields.reserve(count);
        while (tab != row.npos) {
            require(fields.size() < count, "Too many fields in snapshot row " + std::string(tag));
            row.remove_prefix(tab + 1);
            tab = row.find('\t');
            fields.push_back(unescape(row.substr(0, tab)));
        }
        require(fields.size() == count, "Missing fields in snapshot row " + std::string(tag));
        return fields;
    }

private:
    std::string_view take_line() {
        const auto newline = remaining_.find('\n');
        require(newline != remaining_.npos, "Truncated snapshot line");
        auto line = remaining_.substr(0, newline);
        remaining_.remove_prefix(newline + 1);
        if (line.ends_with('\r')) line.remove_suffix(1);
        return line;
    }
};

void write_package(std::string& text, const Package& package) {
    const auto& meta = package.metadata;
    const auto mode = meta.network_mode == NetworkMode::networked ? "1" : "0";
    if (!meta.workshop_id.empty()) static_cast<void>(read_unsigned<std::uint64_t>(meta.workshop_id));
    write_row(text, "package", {meta.id, mode, rf::utf8(meta.version), rf::utf8(meta.name),
        rf::utf8(meta.summary), rf::utf8(meta.author), meta.workshop_id, rf::utf8(meta.website), package.payload_sha256});
    require(meta.affects.size() <= max_list_entries && meta.dependencies.size() <= max_list_entries &&
            meta.description.size() <= max_list_entries && package.files.size() <= max_list_entries,
            "Package details exceed snapshot count limit");
    std::set<std::string_view> affects;
    for (const auto& context : meta.affects) {
        check_context(context);
        require(affects.insert(context).second, "Duplicate affected context in snapshot");
        write_row(text, "affects", {context});
    }
    for (const auto& dependency : meta.dependencies) {
        write_row(text, "dependency", {dependency.id,
            dependency.minimum ? dependency.minimum->text() : std::string_view{},
            dependency.maximum ? dependency.maximum->text() : std::string_view{}});
    }
    require(meta.native_features.size() <= max_list_entries,"Too many native requirements in snapshot");
    std::set<std::string_view> native;
    for (const auto& feature : meta.native_features) {
        require(valid_feature_id(feature) && native.insert(feature).second,"Invalid native requirement in snapshot");
        write_row(text,"native-feature",{feature});
    }
    for (const auto& run : meta.description) {
        const auto flags = (run.bold ? 1 : 0) | (run.italic ? 2 : 0) | (run.heading ? 4 : 0);
        write_row(text, "description", {std::to_string(flags), rf::utf8(run.text)});
    }
    for (const auto& file : package.files) {
        write_row(text, "package-file", {file.relative_path, std::to_string(file.size), file.sha256});
    }
    write_row(text, "end-package");
}

Package read_package(Rows& rows) {
    Package package;
    auto& meta = package.metadata;
    const auto fields = rows.expect("package", 9);
    require(fields[1] == "0" || fields[1] == "1", "Invalid NetworkMode in snapshot");
    meta.id = fields[0];
    meta.network_mode = fields[1] == "1" ? NetworkMode::networked : NetworkMode::clientside;
    meta.version = to_wide(fields[2]);
    meta.name = to_wide(fields[3]);
    meta.summary = to_wide(fields[4]);
    meta.author = to_wide(fields[5]);
    meta.workshop_id = fields[6];
    if (!meta.workshop_id.empty()) static_cast<void>(read_unsigned<std::uint64_t>(meta.workshop_id));
    meta.website = to_wide(fields[7]);
    check_sha256(fields[8]);
    package.payload_sha256 = fields[8];

    std::set<std::string> affects;
    while (rows.next_is("affects")) {
        require(meta.affects.size() < max_list_entries, "Too many affected contexts in snapshot");
        auto entry = rows.expect("affects", 1);
        auto& affected = entry.front();
        check_context(affected);
        require(affects.insert(affected).second, "Duplicate affected context in snapshot");
        meta.affects.push_back(std::move(affected));
    }
    while (rows.next_is("dependency")) {
        require(meta.dependencies.size() < max_list_entries, "Too many dependencies in snapshot");
        auto dependency = rows.expect("dependency", 3);
        ModDependency requirement{std::move(dependency[0]), {}, {}};
        if (!dependency[1].empty()) requirement.minimum = parse_mod_version(dependency[1]);
        if (!dependency[2].empty()) requirement.maximum = parse_mod_version(dependency[2]);
        meta.dependencies.push_back(std::move(requirement));
    }
    std::set<std::string> native;
    while (rows.next_is("native-feature")) {
        require(meta.native_features.size() < max_list_entries,"Too many native requirements in snapshot");
        auto feature = rows.expect("native-feature",1).front();
        require(valid_feature_id(feature) && native.insert(feature).second,"Invalid native requirement in snapshot");
        meta.native_features.push_back(std::move(feature));
    }
    while (rows.next_is("description")) {
        require(meta.description.size() < max_list_entries, "Too many description entries in snapshot");
        const auto description = rows.expect("description", 2);
        const auto flags = read_unsigned<unsigned>(description[0]);
        require(flags <= 7, "Invalid description flags in snapshot");
        meta.description.push_back({to_wide(description[1]), bool(flags & 1), bool(flags & 2), bool(flags & 4)});
    }
    while (rows.next_is("package-file")) {
        require(package.files.size() < max_list_entries, "Too many package files in snapshot");
        auto file = rows.expect("package-file", 3);
        const auto size = read_unsigned<std::uintmax_t>(file[1]);
        package.files.push_back({std::move(file[0]), size, std::move(file[2])});
    }
    rows.expect("end-package", 0);
    return package;
}

void write_entries(std::string& text, std::string_view tag, const Entries& entries) {
    require(entries.size() <= max_list_entries, "Too many snapshot entries");
    Paths seen;
    for (const auto& [key, value] : entries) {
        if (tag == "file") {
            check_relative_path(key, seen);
            check_sha256(value);
        } else {
            check_key(key);
        }
        write_row(text, tag, {key, value});
    }
}

Entries read_entries(Rows& rows, std::string_view tag) {
    Entries entries;
    Paths seen;
    while (rows.next_is(tag)) {
        require(entries.size() < max_list_entries, "Too many snapshot entries");
        auto fields = rows.expect(tag, 2);
        if (tag == "file") {
            check_relative_path(fields[0], seen);
            check_sha256(fields[1]);
        } else {
            check_key(fields[0]);
        }
        require(entries.emplace(std::move(fields[0]), std::move(fields[1])).second,
                "Duplicate snapshot key");
    }
    return entries;
}

void write_gameplay_entries(std::string& text, const SessionSnapshot& snapshot) {
    write_entries(text, "setting", snapshot.gameplay_settings);
    write_entries(text, "file", snapshot.files_sha256);
    write_entries(text, "feature", snapshot.features);
}

void compare_entries(std::vector<std::string>& differences, std::string_view label,
                     const Entries& local, const Entries& peer) {
    for (const auto& [key, value] : local) {
        const auto match = peer.find(key);
        if (match == peer.end())
            differences.push_back(std::string(label) + " " + key + ": missing on peer");
        else if (value != match->second)
            differences.push_back(std::string(label) + " " + key + ": differs");
    }
    for (const auto& [key, value] : peer)
        if (!local.contains(key))
            differences.push_back(std::string(label) + " " + key + ": missing locally");
}
}

std::string gameplay_fingerprint(const SessionSnapshot& snapshot) {
    check_context(snapshot.context);
    require(snapshot.packages.packages.size() <= max_packages, "Too many packages in snapshot");
    auto packages = snapshot.packages;
    finalize_package_set(packages);

    std::string text(gameplay_header);
    text += '\n';
    write_row(text, "context", {snapshot.context});
    write_row(text, "network", {packages.network_sha256});
    write_gameplay_entries(text, snapshot);
    write_row(text, "end");
    return rf::sha256(std::span(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}

SessionSnapshot load_snapshot(const std::filesystem::path& path) {
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    LARGE_INTEGER size{};
    if (!file || GetFileType(file.get()) != FILE_TYPE_DISK || !GetFileSizeEx(file.get(), &size) ||
        size.QuadPart <= 0 || size.QuadPart > static_cast<LONGLONG>(session_snapshot_max_bytes))
        throw std::runtime_error("Cannot open a bounded session snapshot: " + utf8(path.wstring()));
    std::string content(static_cast<std::size_t>(size.QuadPart), '\0');
    DWORD read{};
    if (!ReadFile(file.get(), content.data(), static_cast<DWORD>(content.size()), &read, nullptr) ||
        read != content.size())
        throw std::runtime_error("Cannot read session snapshot: " + utf8(path.wstring()));
    return parse_snapshot(content);
}

std::string serialize_snapshot(const SessionSnapshot& snapshot) {
    check_context(snapshot.context);
    if (snapshot.artifact_sha256) check_sha256(*snapshot.artifact_sha256);
    require(snapshot.packages.packages.size() <= max_packages, "Too many packages in snapshot");
    auto packages = snapshot.packages;
    finalize_package_set(packages);

    std::string text(snapshot_header);
    text += '\n';
    write_row(text, "context", {snapshot.context});
    write_row(text, "artifact", {snapshot.artifact_sha256 ? std::string_view(*snapshot.artifact_sha256) : std::string_view{}});
    write_row(text, "network", {packages.network_sha256});
    for (const auto& package : packages.packages) write_package(text, package);
    write_gameplay_entries(text, snapshot);
    write_row(text, "end");
    return text;
}

SessionSnapshot parse_snapshot(std::string_view text) {
    Rows rows(text);
    SessionSnapshot snapshot;
    snapshot.context = rows.expect("context", 1).front();
    check_context(snapshot.context);
    auto artifact = rows.expect("artifact", 1).front();
    if (!artifact.empty()) {
        check_sha256(artifact);
        snapshot.artifact_sha256 = std::move(artifact);
    }
    const auto network_hash = rows.expect("network", 1).front();
    check_sha256(network_hash);
    std::vector<std::string> payload_hashes;
    while (rows.next_is("package")) {
        require(snapshot.packages.packages.size() < max_packages, "Too many packages in snapshot");
        auto package = read_package(rows);
        payload_hashes.push_back(package.payload_sha256);
        snapshot.packages.packages.push_back(std::move(package));
    }
    snapshot.gameplay_settings = read_entries(rows, "setting");
    snapshot.files_sha256 = read_entries(rows, "file");
    snapshot.features = read_entries(rows, "feature");
    rows.expect("end", 0);
    require(rows.empty(), "Unexpected data after snapshot end");

    // Rebuild derived data rather than treating a sidecar's claimed hash as proof.
    finalize_package_set(snapshot.packages);
    for (std::size_t i = 0; i < payload_hashes.size(); ++i)
        require(payload_hashes[i] == snapshot.packages.packages[i].payload_sha256,
                "Package payload fingerprint disagrees with snapshot file details");
    require(snapshot.packages.network_sha256 == network_hash,
            "Networked package fingerprint disagrees with snapshot details");
    return snapshot;
}

std::vector<std::string> compare_snapshots(const SessionSnapshot& local,
                                           const SessionSnapshot& peer) {
    auto differences = compare_package_sets(local.packages, peer.packages);
    if (local.context != peer.context)
        differences.push_back("Session context differs (local " + local.context + ", peer " + peer.context + ")");
    if (local.artifact_sha256 && peer.artifact_sha256 && local.artifact_sha256 != peer.artifact_sha256)
        differences.push_back("Save or replay artifact SHA-256 differs");
    compare_entries(differences, "Gameplay setting", local.gameplay_settings, peer.gameplay_settings);
    compare_entries(differences, "File", local.files_sha256, peer.files_sha256);
    compare_entries(differences, "Feature", local.features, peer.features);
    return differences;
}

}
