#include "replay_archive.hpp"

#include <algorithm>
#include <bit>
#include <bitset>
#include <cstring>
#include <limits>
#include <map>
#include <ranges>
#include <set>
#include <stdexcept>
#include <utility>
#include <objbase.h>

namespace rf::replay_archive {
namespace {

static_assert(std::endian::native == std::endian::little);
constexpr std::array<std::uint8_t, 8> magic{'R', 'O', 'N', 'R', 'P', 'L', 'Y', 0};
constexpr std::uint16_t archive_version = 2;
constexpr std::uint16_t package_bound_version = 3;
constexpr std::uint16_t input_bound_version = 4;
constexpr std::uint16_t object_layout_version = 5;
constexpr std::uint16_t generated_map_version = 6;
constexpr std::uint16_t bhs_bundle_version = 7;
constexpr std::size_t digest_length = 64;
constexpr std::size_t version_offset = magic.size();
constexpr std::size_t count_offset = version_offset + sizeof(std::uint16_t);
constexpr std::size_t size_offset = count_offset + sizeof(std::uint16_t);
constexpr std::size_t exe_offset = size_offset + sizeof(std::uint64_t);
constexpr std::size_t simulation_offset = exe_offset + digest_length;
constexpr std::size_t content_digest_offset = simulation_offset + digest_length;
constexpr std::size_t encoding_offset = content_digest_offset + digest_length;
constexpr std::size_t padding_offset = encoding_offset + 1;
constexpr std::size_t seed_offset = padding_offset + 1;
constexpr std::size_t fixed_header = seed_offset + sizeof(std::uint32_t);
constexpr std::size_t inputs_count_offset = fixed_header + digest_length;
constexpr std::size_t layout_offset = inputs_count_offset + sizeof(std::uint16_t);
constexpr std::size_t layout_end = layout_offset + 2 * sizeof(std::uint16_t);
constexpr std::size_t map_start_offset = layout_end;
constexpr std::size_t map_start_end = map_start_offset + 2 + sizeof(std::uint16_t);
constexpr std::size_t bundle_size_offset = map_start_end;
constexpr std::size_t bundle_header_end = bundle_size_offset + sizeof(std::uint32_t);
constexpr std::size_t input_size_offset = 1;
constexpr std::size_t input_packet_offset = input_size_offset + sizeof(std::uint32_t);
constexpr std::size_t input_digest_offset = input_packet_offset + sizeof(std::uint32_t);
constexpr std::size_t input_record_size = input_digest_offset + digest_length;
constexpr std::uint64_t largest_payload = std::numeric_limits<std::int32_t>::max();
constexpr std::size_t max_bhs_file_size = 16 * 1024 * 1024;
constexpr std::size_t max_bhs_files = max_observed_inputs;
constexpr std::size_t max_bhs_path_size = 1024;
constexpr std::uint16_t wire_bhs_native_slot = UINT16_MAX;
constexpr std::uint8_t bhs_game_script = 1;
constexpr std::uint8_t bhs_run_during_pause = 2;

template<class T>
T read_value(const std::uint8_t* bytes) noexcept {
    T value;
    std::memcpy(&value, bytes, sizeof(T));
    return value;
}

template<class T>
void put_value(std::uint8_t* bytes, T value) noexcept {
    std::memcpy(bytes, &value, sizeof(T));
}

template<class T>
void append_value(std::vector<std::uint8_t>& bytes, T value) {
    const auto offset = bytes.size();
    bytes.resize(offset + sizeof(T));
    put_value(bytes.data() + offset, value);
}

bool same_path_text(std::wstring_view left, std::wstring_view right) noexcept {
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(),
                                static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

struct PathLess {
    bool operator()(const std::wstring& left, const std::wstring& right) const noexcept {
        return CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(),
                                    static_cast<int>(right.size()), TRUE) == CSTR_LESS_THAN;
    }
};

bool reserved_path_component(std::wstring_view component) noexcept {
    const auto end = component.find(L'.');
    auto stem = component.substr(0, end);
    while (stem.ends_with(L' ')) stem.remove_suffix(1);
    if (stem.empty()) return false;
    constexpr std::wstring_view devices[]{L"con", L"prn", L"aux", L"nul", L"conin$", L"conout$"};
    return std::ranges::any_of(devices, [stem](auto device) { return same_path_text(stem, device); }) ||
        (stem.size() == 4 && (same_path_text(stem.substr(0, 3), L"com") || same_path_text(stem.substr(0, 3), L"lpt")) &&
         std::wstring_view(L"0123456789\u00b9\u00b2\u00b3").find(stem.back()) != std::wstring_view::npos);
}

enum class BhsPathType { invalid, script, localization };

BhsPathType add_bhs_path(std::string_view path, std::map<std::wstring, bool, PathLess>& seen) {
    if (path.empty() || path.size() > max_bhs_path_size) return BhsPathType::invalid;
    const auto bytes = static_cast<int>(path.size());
    const auto chars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), bytes, nullptr, 0);
    if (!chars) return BhsPathType::invalid;
    std::wstring wide(chars, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), bytes, wide.data(), chars))
        return BhsPathType::invalid;

    std::size_t start = 0;
    for (;;) {
        const auto end = wide.find(L'/', start);
        const bool file = end == wide.npos;
        const auto component = std::wstring_view(wide).substr(start, file ? wide.size() - start : end - start);
        if (component.empty() || component.size() > 255 || component.ends_with(L'.') || component.ends_with(L' ') ||
            component.find_first_of(L"\\:*?\"<>|") != component.npos ||
            std::ranges::any_of(component, [](wchar_t c) { return c < L' ' || c == 127; }) ||
            reserved_path_component(component))
            return BhsPathType::invalid;
        const std::wstring prefix(wide, 0, end);
        const auto [previous, inserted] = seen.try_emplace(prefix, file);
        if (!inserted && (file || previous->second || previous->first != prefix))
            return BhsPathType::invalid;
        if (file) {
            if (component.size() <= 4) return BhsPathType::invalid;
            const auto extension = component.substr(component.size() - 4);
            if (same_path_text(extension, L".bhs")) return BhsPathType::script;
            if (same_path_text(extension, L".xml")) return BhsPathType::localization;
            return BhsPathType::invalid;
        }
        start = end + 1;
    }
}

bool valid_bhs_bundle(const BhsBundle& bundle) {
    if (bundle.files.empty() || bundle.files.size() > max_bhs_files || bundle.roots.empty() ||
        bundle.roots.size() > bundle.files.size() + 1)
        return false;
    std::map<std::wstring, bool, PathLess> paths;
    std::vector<BhsPathType> types;
    types.reserve(bundle.files.size());
    std::size_t total = 2 * sizeof(std::uint16_t) + 3 * bundle.roots.size();
    for (const auto& file : bundle.files) {
        const auto type = add_bhs_path(file.relative_path, paths);
        if (type == BhsPathType::invalid || file.bytes.empty() || file.bytes.size() > max_bhs_file_size)
            return false;
        total += sizeof(std::uint16_t) + sizeof(std::uint32_t) + file.relative_path.size() + file.bytes.size();
        if (total > max_bhs_bundle_size) return false;
        types.push_back(type);
    }
    bool game_script = false;
    bool concrete_root = false;
    for (const auto& root : bundle.roots) {
        if (root.game_script && std::exchange(game_script, true)) return false;
        if (root.file_index == BhsRoot::native_slot) {
            if (!root.game_script || root.run_during_pause) return false;
            continue;
        }
        if (root.file_index >= types.size() || types[root.file_index] != BhsPathType::script) return false;
        types[root.file_index] = BhsPathType::invalid;
        concrete_root = true;
    }
    return concrete_root;
}

void append_bhs_bundle(std::vector<std::uint8_t>& bytes, const BhsBundle& bundle) {
    append_value(bytes, static_cast<std::uint16_t>(bundle.files.size()));
    append_value(bytes, static_cast<std::uint16_t>(bundle.roots.size()));
    for (const auto& file : bundle.files) {
        append_value(bytes, static_cast<std::uint16_t>(file.relative_path.size()));
        append_value(bytes, static_cast<std::uint32_t>(file.bytes.size()));
        bytes.insert(bytes.end(), file.relative_path.begin(), file.relative_path.end());
        bytes.insert(bytes.end(), file.bytes.begin(), file.bytes.end());
    }
    for (const auto& root : bundle.roots) {
        append_value(bytes, root.file_index == BhsRoot::native_slot
            ? wire_bhs_native_slot : static_cast<std::uint16_t>(root.file_index));
        bytes.push_back((root.game_script ? bhs_game_script : 0) | (root.run_during_pause ? bhs_run_during_pause : 0));
    }
}

std::optional<BhsBundle> read_bhs_bundle(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 4) return std::nullopt;
    const auto file_count = read_value<std::uint16_t>(bytes.data());
    const auto root_count = read_value<std::uint16_t>(bytes.data() + 2);
    if (!file_count || file_count > max_bhs_files || !root_count || root_count > file_count + 1) return std::nullopt;
    bytes = bytes.subspan(4);
    BhsBundle bundle;
    bundle.files.reserve(file_count);
    bundle.roots.reserve(root_count);
    for (std::size_t i = 0; i < file_count; ++i) {
        if (bytes.size() < 6) return std::nullopt;
        const auto path_size = read_value<std::uint16_t>(bytes.data());
        const auto content_size = read_value<std::uint32_t>(bytes.data() + 2);
        bytes = bytes.subspan(6);
        if (!path_size || path_size > max_bhs_path_size || !content_size || content_size > max_bhs_file_size ||
            bytes.size() < path_size + content_size)
            return std::nullopt;
        const auto content = bytes.subspan(path_size, content_size);
        bundle.files.push_back({std::string(reinterpret_cast<const char*>(bytes.data()), path_size),
                                {content.begin(), content.end()}});
        bytes = bytes.subspan(path_size + content_size);
    }
    if (bytes.size() != 3 * static_cast<std::size_t>(root_count)) return std::nullopt;
    for (std::size_t i = 0; i < root_count; ++i) {
        const auto flags = bytes[2];
        if (flags & ~(bhs_game_script | bhs_run_during_pause)) return std::nullopt;
        const auto index = read_value<std::uint16_t>(bytes.data());
        bundle.roots.push_back({index == wire_bhs_native_slot ? BhsRoot::native_slot : index,
                                (flags & bhs_game_script) != 0, (flags & bhs_run_during_pause) != 0});
        bytes = bytes.subspan(3);
    }
    if (!valid_bhs_bundle(bundle)) return std::nullopt;
    return bundle;
}

bool valid_format(command_framing::PacketFormat format) noexcept {
    using command_framing::Encoding;
    using command_framing::Padding;
    // The writer accepts only representations produced by the native recording paths.
    if (format.encoding == Encoding::plaintext)
        return format.padding == Padding::none && format.seed == 0;
    return format.encoding == Encoding::network_recording && command_framing::is_network_padding(format.padding);
}

bool valid_digest(std::string_view digest) noexcept {
    return digest.size() == digest_length && std::ranges::all_of(digest, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

std::string_view digest_at(std::span<const std::uint8_t> header, std::size_t offset) noexcept {
    return {reinterpret_cast<const char*>(header.data() + offset), digest_length};
}

bool valid_input(RoNFixesModFileSource source, std::uint32_t size, std::string_view digest) noexcept {
    return (source == RF_MOD_SCENARIO_READ || source == RF_MOD_BHS_READ) && size && valid_digest(digest);
}

Handle open_pinned(const std::filesystem::path& path, DWORD flags = 0) {
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN | flags, nullptr));
    if (!file || GetFileType(file.get()) != FILE_TYPE_DISK)
        throw std::runtime_error("Cannot open stable replay file");
    return file;
}

std::uint64_t length(HANDLE file) {
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0)
        throw std::runtime_error("Cannot read replay file size");
    return static_cast<std::uint64_t>(size.QuadPart);
}

void seek(HANDLE file, std::uint64_t offset) {
    LARGE_INTEGER value{};
    value.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(file, value, nullptr, FILE_BEGIN))
        throw std::runtime_error("Cannot position replay stream");
}

bool read_exact(HANDLE file, std::span<std::uint8_t> bytes) {
    while (!bytes.empty()) {
        DWORD received{};
        if (!ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &received, nullptr))
            throw std::runtime_error("Cannot read replay stream");
        if (!received) return false;
        bytes = bytes.subspan(received);
    }
    return true;
}

void write_exact(HANDLE file, std::span<const std::uint8_t> bytes) {
    while (!bytes.empty()) {
        DWORD written{};
        if (!WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) || !written)
            throw std::runtime_error("Cannot write replay stream");
        bytes = bytes.subspan(written);
    }
}

void require_empty(HANDLE output) {
    if (GetFileType(output) != FILE_TYPE_DISK || length(output) != 0)
        throw std::invalid_argument("Replay output must be an empty disk file");
    seek(output, 0);
}

void copy(HANDLE source, HANDLE output, std::uint64_t bytes) {
    std::array<std::uint8_t, 64 * 1024> buffer{};
    while (bytes) {
        auto chunk = std::span{buffer}.first(static_cast<std::size_t>(std::min<std::uint64_t>(bytes, buffer.size())));
        if (!read_exact(source, chunk))
            throw std::runtime_error("Replay stream ended during copy");
        write_exact(output, chunk);
        bytes -= chunk.size();
    }
}

unsigned schema_key(std::uint8_t kind, std::uint8_t version) noexcept { return unsigned{kind} * 256 + version; }

}

Playback::Playback(Handle file, std::uint64_t offset, std::uint64_t size, std::string digest,
                   std::vector<Schema> schemas, command_framing::PacketFormat format, std::string manifest_digest,
                   std::string selected_packages_digest, std::vector<ObservedInput> observed_inputs,
                   std::optional<object_capacity::Layout> object_layout,
                   std::optional<map_size_profiles::RecordedStart> map_start,
                   std::optional<BhsBundle> bhs_bundle) noexcept
    : source_(std::move(file)), offset_(offset), length_(size), digest_(std::move(digest)),
      schemas_(std::move(schemas)), format_(format), manifest_digest_(std::move(manifest_digest)),
      selected_packages_digest_(std::move(selected_packages_digest)), observed_inputs_(std::move(observed_inputs)),
      object_layout_(object_layout), map_start_(map_start), bhs_bundle_(std::move(bhs_bundle)) {}

std::vector<std::uint8_t> encode_bhs_bundle(const BhsBundle& bundle) {
    if (!valid_bhs_bundle(bundle)) throw std::invalid_argument("Invalid BHS source bundle");
    std::vector<std::uint8_t> bytes;
    append_bhs_bundle(bytes, bundle);
    return bytes;
}

std::optional<BhsBundle> decode_bhs_bundle(std::span<const std::uint8_t> bytes) {
    if (bytes.size() > max_bhs_bundle_size) return std::nullopt;
    return read_bhs_bundle(bytes);
}

StagedBhsBundle::StagedBhsBundle(const std::filesystem::path& directory, const BhsBundle& bundle) {
    namespace fs = std::filesystem;
    if (!directory.is_absolute() || directory != directory.lexically_normal() || !valid_bhs_bundle(bundle))
        throw std::invalid_argument("Invalid BHS bundle staging request");
    paths_.reserve(bundle.files.size());
    sources_.reserve(bundle.files.size());
    std::set<fs::path> created;
    const auto make_directory = [&](const fs::path& path) {
        if (!created.emplace(path).second) return;
        // Keep ownership even if taking the directory pin fails.
        directories_.push_back(path);
        if (!CreateDirectoryW(path.c_str(), nullptr)) {
            directories_.pop_back();
            throw std::runtime_error("Cannot create a private BHS directory");
        }
        Handle pin(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if (!pin || !GetFileInformationByHandle(pin.get(), &info) ||
            !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            throw std::runtime_error("Cannot pin a private BHS directory");
        directory_pins_.push_back(std::move(pin));
    };
    try {
        make_directory(directory);
        for (const auto& file : bundle.files) {
            const auto relative = fs::path(std::u8string(file.relative_path.begin(), file.relative_path.end()));
            auto parent = directory;
            for (const auto& part : relative.parent_path()) {
                parent /= part;
                make_directory(parent);
            }
            const auto output = parent / relative.filename();
            paths_.push_back(output);
            {
                const Handle writer(CreateFileW(output.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
                if (!writer) {
                    paths_.pop_back();
                    throw std::runtime_error("Cannot create a private BHS copy");
                }
                DWORD written{};
                if (!WriteFile(writer.get(), file.bytes.data(), static_cast<DWORD>(file.bytes.size()), &written, nullptr) ||
                    written != file.bytes.size()) throw std::runtime_error("Cannot write the complete BHS source");
            }
            auto pin = open_pinned(output, FILE_FLAG_OPEN_REPARSE_POINT);
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(pin.get(), &info) ||
                (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
                length(pin.get()) != file.bytes.size() || file_handle_sha256(pin.get()) != sha256(file.bytes))
                throw std::runtime_error("The staged BHS source changed before it could be pinned");
            sources_.push_back(std::move(pin));
        }
    } catch (...) {
        clear();
        throw;
    }
}

StagedBhsBundle::~StagedBhsBundle() { clear(); }

void StagedBhsBundle::clear() noexcept {
    sources_.clear();
    for (const auto& path : paths_) DeleteFileW(path.c_str());
    directory_pins_.clear();
    for (const auto& path : directories_ | std::views::reverse) RemoveDirectoryW(path.c_str());
}

Handle Playback::stage(const std::filesystem::path& output) const {
    if (!source_) throw std::logic_error("Replay payload is no longer available");
    {
        const Handle staging(CreateFileW(output.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                        FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!staging) throw std::runtime_error("Cannot create a private replay copy");
        seek(source_.get(), offset_);
        copy(source_.get(), staging.get(), length_);
    }
    auto pinned = open_pinned(output);
    // Recheck the staged revision after taking its lock, including the writer-close gap.
    if (length(pinned.get()) != length_ || file_handle_sha256(pinned.get()) != digest_)
        throw std::runtime_error("Staged replay changed before playback");
    seek(pinned.get(), 0);
    return pinned;
}

std::expected<Playback, Rejection> admit(const std::filesystem::path& path, const Session& local,
                                         std::span<const host_commands::Registration> installed, SimulationCheck check,
                                         GameplayInputCheck input_check, ReadPurpose purpose,
                                         ObjectLayoutCheck layout_check, MapStartCheck map_check,
                                         BhsBundleCheck bhs_check) {
    try {
        auto source = open_pinned(path);
        const auto size = length(source.get());
        std::array<std::uint8_t, magic.size()> prefix{};
        const auto prefix_length = static_cast<std::size_t>(std::min<std::uint64_t>(size, prefix.size()));
        if (!prefix_length || !read_exact(source.get(), std::span{prefix}.first(prefix_length)) ||
            !std::equal(prefix.begin(), prefix.begin() + prefix_length, magic.begin()))
            return std::unexpected(Rejection::not_archive);
        if (prefix_length != prefix.size())
            return std::unexpected(Rejection::invalid_archive);
        std::vector<std::uint8_t> header(fixed_header);
        std::ranges::copy(magic, header.begin());
        if (!read_exact(source.get(), std::span{header}.subspan(version_offset, sizeof(std::uint16_t))))
            return std::unexpected(Rejection::invalid_archive);
        const auto version = read_value<std::uint16_t>(header.data() + version_offset);
        if (version < archive_version || version > bhs_bundle_version)
            return std::unexpected(Rejection::unsupported_version);
        const bool package_bound = version >= package_bound_version;
        const bool bundle_bound = version == bhs_bundle_version;
        const bool has_map_fields = version >= generated_map_version;
        const auto schema_offset = bundle_bound ? bundle_header_end : has_map_fields ? map_start_end
                                              : version == object_layout_version ? layout_end
                                              : version == input_bound_version ? layout_offset
                                              : package_bound ? inputs_count_offset : fixed_header;
        header.resize(schema_offset);
        if (size < schema_offset || !read_exact(source.get(), std::span{header}.subspan(count_offset)))
            return std::unexpected(Rejection::invalid_archive);
        const auto count = read_value<std::uint16_t>(header.data() + count_offset);
        const auto native_bytes = read_value<std::uint64_t>(header.data() + size_offset);
        const auto input_count = version >= input_bound_version
            ? read_value<std::uint16_t>(header.data() + inputs_count_offset) : 0u;
        if (input_count > max_observed_inputs || (version == input_bound_version && !input_count))
            return std::unexpected(Rejection::invalid_archive);
        std::optional<object_capacity::Layout> object_layout;
        if (version >= object_layout_version) {
            const auto units = read_value<std::uint16_t>(header.data() + layout_offset);
            const auto buildings = read_value<std::uint16_t>(header.data() + layout_offset + sizeof(std::uint16_t));
            if (version == object_layout_version || units || buildings) {
                object_layout = object_capacity::Layout{units, buildings};
                if (!object_layout->valid() || *object_layout == object_capacity::Layout{})
                    return std::unexpected(Rejection::invalid_archive);
            }
        }
        std::optional<map_size_profiles::RecordedStart> map_start;
        if (has_map_fields) {
            const map_size_profiles::RecordedStart start{header[map_start_offset], header[map_start_offset + 1],
                read_value<std::uint16_t>(header.data() + map_start_offset + 2)};
            if (!bundle_bound || start != map_size_profiles::RecordedStart{}) {
                if (!start.valid()) return std::unexpected(Rejection::invalid_archive);
                map_start = start;
            }
        }
        const auto bundle_size = bundle_bound ? read_value<std::uint32_t>(header.data() + bundle_size_offset) : 0u;
        if (bundle_bound && (!bundle_size || bundle_size > max_bhs_bundle_size))
            return std::unexpected(Rejection::invalid_archive);
        const auto input_offset = schema_offset + 2 * count;
        const auto bundle_offset = input_offset + input_count * input_record_size;
        const auto offset = bundle_offset + bundle_size + digest_length;
        if ((!count && !object_layout && !map_start && !bundle_bound) || !native_bytes ||
            native_bytes > largest_payload || size != offset + native_bytes)
            return std::unexpected(Rejection::invalid_archive);
        header.resize(bundle_offset + bundle_size);
        if (!read_exact(source.get(), std::span{header}.subspan(schema_offset)))
            return std::unexpected(Rejection::invalid_archive);
        std::array<std::uint8_t, digest_length> manifest_digest{};
        if (!read_exact(source.get(), manifest_digest) || sha256(header) != digest_at(manifest_digest, 0))
            return std::unexpected(Rejection::invalid_archive);

        const command_framing::PacketFormat format{
            static_cast<command_framing::Encoding>(header[encoding_offset]),
            static_cast<command_framing::Padding>(header[padding_offset]),
            read_value<std::uint32_t>(header.data() + seed_offset)};
        if (!valid_format(format)) return std::unexpected(Rejection::invalid_archive);

        std::bitset<65536> supported;
        for (const auto& entry : installed)
            if (entry.kind && entry.version && entry.has_handler() && entry.has_validator())
                supported.set(schema_key(entry.kind, entry.version));
        unsigned previous = 0;
        bool all_supported = true;
        std::vector<Schema> required;
        required.reserve(count);
        for (std::size_t i = schema_offset; i < input_offset; i += 2) {
            const auto schema = schema_key(header[i], header[i + 1]);
            if (!header[i] || !header[i + 1] || schema <= previous)
                return std::unexpected(Rejection::invalid_archive);
            previous = schema;
            all_supported &= supported[schema];
            required.push_back({header[i], header[i + 1]});
        }
        const auto exe = digest_at(header, exe_offset);
        const auto simulation = digest_at(header, simulation_offset);
        const auto expected_payload = digest_at(header, content_digest_offset);
        if (!valid_digest(exe) || !valid_digest(simulation) || !valid_digest(expected_payload))
            return std::unexpected(Rejection::invalid_archive);
        const auto packages = package_bound ? digest_at(header, fixed_header) : std::string_view{};
        if (package_bound && !valid_digest(packages))
            return std::unexpected(Rejection::invalid_archive);
        std::vector<ObservedInput> inputs;
        inputs.reserve(input_count);
        std::uint32_t after_packets = 0;
        for (auto i = input_offset; i < bundle_offset; i += input_record_size) {
            const auto source_kind = static_cast<RoNFixesModFileSource>(header[i]);
            const auto bytes = read_value<std::uint32_t>(header.data() + i + input_size_offset);
            const auto boundary = read_value<std::uint32_t>(header.data() + i + input_packet_offset);
            const auto digest = digest_at(header, i + input_digest_offset);
            if (boundary < after_packets || !valid_input(source_kind, bytes, digest))
                return std::unexpected(Rejection::invalid_archive);
            inputs.push_back({source_kind, bytes, boundary, std::string(digest)});
            after_packets = boundary;
        }
        std::optional<BhsBundle> bundle;
        if (bundle_bound) {
            bundle = decode_bhs_bundle(std::span{header}.subspan(bundle_offset, bundle_size));
            if (!bundle) return std::unexpected(Rejection::invalid_archive);
        }
        if (exe != local.executable_sha256) return std::unexpected(Rejection::different_executable);
        if (!check.verify && simulation != local.simulation_sha256) return std::unexpected(Rejection::different_simulation);
        if (!all_supported) return std::unexpected(Rejection::unsupported_command);
        if (file_handle_sha256(source.get()) != expected_payload)
            return std::unexpected(Rejection::invalid_archive);
        Playback playback(std::move(source), offset, native_bytes, std::string(expected_payload), std::move(required),
                          format, std::string(digest_at(manifest_digest, 0)), std::string(packages), std::move(inputs),
                          object_layout, map_start, std::move(bundle));
        if (object_layout && purpose == ReadPurpose::playback &&
            (!layout_check.accept || !layout_check.accept(layout_check.context, *object_layout)))
            return std::unexpected(Rejection::unchecked_object_layout);
        if (input_count && purpose == ReadPurpose::playback &&
            (!input_check.accept || !input_check.accept(input_check.context, playback.required_inputs())))
            return std::unexpected(Rejection::unchecked_gameplay_inputs);
        const bool verify_map = map_start && purpose == ReadPurpose::playback;
        if (verify_map && !map_check.accept) return std::unexpected(Rejection::unchecked_map_start);
        const bool verify_bhs = bundle_bound && purpose == ReadPurpose::playback;
        if (verify_bhs && !bhs_check.accept) return std::unexpected(Rejection::unchecked_bhs_bundle);
        if (check.verify && !check.verify(check.context, playback, simulation))
            return std::unexpected(Rejection::different_simulation);
        if (verify_map && !map_check.accept(map_check.context, playback, *map_start))
            return std::unexpected(Rejection::unchecked_map_start);
        if (verify_bhs && !bhs_check.accept(bhs_check.context, playback, *playback.bhs_bundle()))
            return std::unexpected(Rejection::unchecked_bhs_bundle);
        return playback;
    } catch (const std::exception&) {
        return std::unexpected(Rejection::file_error);
    }
}

namespace {

bool write_pinned(HANDLE source, HANDLE output, const Session& recorded, std::span<const Schema> required,
                  command_framing::PacketFormat format, std::string_view expected_payload = {}) {
    if (!valid_digest(recorded.executable_sha256) || !valid_digest(recorded.simulation_sha256) ||
        (!recorded.selected_packages_sha256.empty() && !valid_digest(recorded.selected_packages_sha256)) ||
        (required.empty() && !recorded.object_layout && !recorded.map_start && !recorded.bhs_bundle) ||
        required.size() > 255 * 255 || !valid_format(format))
        throw std::invalid_argument("Invalid replay compatibility requirements");
    const bool package_bound = !recorded.selected_packages_sha256.empty();
    const auto inputs = recorded.observed_inputs;
    const bool input_bound = !inputs.empty();
    const bool layout_bound = recorded.object_layout.has_value();
    const bool map_bound = recorded.map_start.has_value();
    const bool bundle_bound = recorded.bhs_bundle != nullptr;
    if (bundle_bound && (!package_bound || !valid_bhs_bundle(*recorded.bhs_bundle)))
        throw std::invalid_argument("Invalid replay BHS bundle");
    if (map_bound && (!package_bound || !recorded.map_start->valid()))
        throw std::invalid_argument("Invalid generated map start");
    if (layout_bound && (!package_bound || !recorded.object_layout->valid() ||
                         *recorded.object_layout == object_capacity::Layout{}))
        throw std::invalid_argument("Invalid replay object limits");
    if (input_bound && (!package_bound || inputs.size() > max_observed_inputs))
        throw std::invalid_argument("Invalid replay input requirements");
    std::uint32_t after_packets = 0;
    for (const auto& input : inputs) {
        if (input.after_packets < after_packets || !valid_input(input.source, input.size, input.sha256))
            throw std::invalid_argument("Invalid replay input record");
        after_packets = input.after_packets;
    }
    std::vector<Schema> ordered(required.begin(), required.end());
    const auto key = [](const Schema& value) { return schema_key(value.kind, value.version); };
    std::ranges::sort(ordered, {}, key);
    unsigned previous = 0;
    for (const auto& value : ordered) {
        const auto current = key(value);
        if (!value.kind || !value.version || current <= previous)
            throw std::invalid_argument("Invalid or duplicate replay command schema");
        previous = current;
    }
    const auto size = length(source);
    if (!size || size > largest_payload)
        throw std::invalid_argument("Invalid native replay size");
    require_empty(output);
    seek(source, 0);
    const auto payload_digest = file_handle_sha256(source);
    if (!expected_payload.empty() && payload_digest != expected_payload) return false;

    const auto schema_offset = bundle_bound ? bundle_header_end : map_bound ? map_start_end
                                          : layout_bound ? layout_end : input_bound ? layout_offset
                                          : package_bound ? inputs_count_offset : fixed_header;
    const auto input_offset = schema_offset + ordered.size() * 2;
    std::vector<std::uint8_t> header(input_offset + inputs.size() * input_record_size);
    std::ranges::copy(magic, header.begin());
    put_value(header.data() + version_offset, bundle_bound ? bhs_bundle_version :
              map_bound ? generated_map_version : layout_bound ? object_layout_version :
              input_bound ? input_bound_version : package_bound ? package_bound_version : archive_version);
    put_value(header.data() + count_offset, static_cast<std::uint16_t>(ordered.size()));
    put_value(header.data() + size_offset, size);
    std::ranges::copy(recorded.executable_sha256, header.data() + exe_offset);
    std::ranges::copy(recorded.simulation_sha256, header.data() + simulation_offset);
    std::ranges::copy(payload_digest, header.data() + content_digest_offset);
    header[encoding_offset] = static_cast<std::uint8_t>(format.encoding);
    header[padding_offset] = static_cast<std::uint8_t>(format.padding);
    put_value(header.data() + seed_offset, format.seed);
    if (package_bound)
        std::ranges::copy(recorded.selected_packages_sha256, header.data() + fixed_header);
    if (input_bound || layout_bound || map_bound || bundle_bound)
        put_value(header.data() + inputs_count_offset, static_cast<std::uint16_t>(inputs.size()));
    if (layout_bound) {
        put_value(header.data() + layout_offset, static_cast<std::uint16_t>(recorded.object_layout->units));
        put_value(header.data() + layout_offset + sizeof(std::uint16_t),
                  static_cast<std::uint16_t>(recorded.object_layout->buildings));
    }
    if (map_bound) {
        header[map_start_offset] = recorded.map_start->style;
        header[map_start_offset + 1] = recorded.map_start->slot;
        put_value(header.data() + map_start_offset + 2, recorded.map_start->side);
    }
    for (std::size_t i = 0; i < ordered.size(); ++i) {
        header[schema_offset + i * 2] = ordered[i].kind;
        header[schema_offset + i * 2 + 1] = ordered[i].version;
    }
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        auto* const entry = header.data() + input_offset + i * input_record_size;
        entry[0] = static_cast<std::uint8_t>(inputs[i].source);
        put_value(entry + input_size_offset, inputs[i].size);
        put_value(entry + input_packet_offset, inputs[i].after_packets);
        std::ranges::copy(inputs[i].sha256, entry + input_digest_offset);
    }
    if (bundle_bound) {
        const auto bundle_offset = header.size();
        append_bhs_bundle(header, *recorded.bhs_bundle);
        put_value(header.data() + bundle_size_offset, static_cast<std::uint32_t>(header.size() - bundle_offset));
    }
    const auto manifest_digest = sha256(header);
    write_exact(output, header);
    write_exact(output, {reinterpret_cast<const std::uint8_t*>(manifest_digest.data()), manifest_digest.size()});
    seek(source, 0);
    copy(source, output, size);
    return true;
}

bool rename_archive(HANDLE file, const std::filesystem::path& destination) {
    const auto absolute = std::filesystem::absolute(destination).native();
    const auto bytes = absolute.size() * sizeof(wchar_t);
    if (bytes > 32767 * sizeof(wchar_t)) return false;
    std::vector<std::uint8_t> buffer(sizeof(FILE_RENAME_INFO) + bytes);
    auto* const info = reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
    info->ReplaceIfExists = FALSE;
    info->FileNameLength = static_cast<DWORD>(bytes);
    std::memcpy(info->FileName, absolute.data(), bytes);
    return SetFileInformationByHandle(file, FileRenameInfo, info, static_cast<DWORD>(buffer.size())) != FALSE;
}

void discard_archive(HANDLE file) noexcept {
    FILE_DISPOSITION_INFO info{TRUE};
    SetFileInformationByHandle(file, FileDispositionInfo, &info, sizeof(info));
}

}

void write(const std::filesystem::path& native_path, HANDLE output, const Session& recorded,
           std::span<const Schema> required, command_framing::PacketFormat format) {
    const auto source = open_pinned(native_path);
    write_pinned(source.get(), output, recorded, required, format);
}

bool publish(const std::filesystem::path& native_path, const mods::ArtifactFileRevision& revision,
             mods::ArtifactGzipTrailer trailer, std::string_view closed_digest,
             const Session& recorded, std::span<const Schema> required, command_framing::PacketFormat format,
             const std::filesystem::path& original_path) {
    const bool archive_required = !required.empty() || recorded.object_layout.has_value() ||
        recorded.map_start.has_value() || recorded.bhs_bundle;
    if (!archive_required && original_path.empty()) return false;
    if (!valid_digest(closed_digest)) return false;
    const auto source = open_pinned(native_path, FILE_FLAG_OPEN_REPARSE_POINT);
    if (mods::artifact_revision(source.get()) != revision ||
        !mods::artifact_has_gzip_trailer(source.get(), revision.bytes, trailer))
        return false;

    auto destination = original_path.empty() ? native_path : original_path;
    if (archive_required) destination.replace_extension(L".ronreplay");
    GUID nonce{};
    std::array<wchar_t, 40> id{};
    if (CoCreateGuid(&nonce) != S_OK || !StringFromGUID2(nonce, id.data(), static_cast<int>(id.size())))
        return false;
    auto temporary = destination;
    temporary += std::wstring(L".tmp-") + id.data();
    Handle output(CreateFileW(temporary.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!output) return false;
    try {
        bool ready;
        if (!archive_required) {
            // A fully checked recording that used stock commands can return to
            // the normal replay list, even when the spool is on another volume.
            seek(source.get(), 0);
            ready = file_handle_sha256(source.get()) == closed_digest;
            if (ready) {
                seek(source.get(), 0);
                copy(source.get(), output.get(), static_cast<std::uint64_t>(revision.bytes));
            }
        } else {
            ready = write_pinned(source.get(), output.get(), recorded, required, format, closed_digest);
        }
        if (ready && FlushFileBuffers(output.get()) && mods::artifact_revision(source.get()) == revision &&
            rename_archive(output.get(), destination))
            return true;
    } catch (...) {
        discard_archive(output.get());
        throw;
    }
    discard_archive(output.get());
    return false;
}

}
