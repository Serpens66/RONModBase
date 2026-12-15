#include "replay_archive.hpp"

#include <algorithm>
#include <bit>
#include <bitset>
#include <cstring>
#include <limits>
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
constexpr std::size_t input_size_offset = 1;
constexpr std::size_t input_packet_offset = input_size_offset + sizeof(std::uint32_t);
constexpr std::size_t input_digest_offset = input_packet_offset + sizeof(std::uint32_t);
constexpr std::size_t input_record_size = input_digest_offset + digest_length;
constexpr std::uint64_t largest_payload = std::numeric_limits<std::int32_t>::max();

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
                   std::optional<map_size_profiles::RecordedStart> map_start) noexcept
    : source_(std::move(file)), offset_(offset), length_(size), digest_(std::move(digest)),
      schemas_(std::move(schemas)), format_(format), manifest_digest_(std::move(manifest_digest)),
      selected_packages_digest_(std::move(selected_packages_digest)), observed_inputs_(std::move(observed_inputs)),
      object_layout_(object_layout), map_start_(map_start) {}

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
                                         ObjectLayoutCheck layout_check, MapStartCheck map_check) {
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
        if (version < archive_version || version > generated_map_version)
            return std::unexpected(Rejection::unsupported_version);
        const bool package_bound = version >= package_bound_version;
        const bool map_bound = version == generated_map_version;
        const auto schema_offset = map_bound ? map_start_end : version == object_layout_version ? layout_end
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
            if (!map_bound || units || buildings) {
                object_layout = object_capacity::Layout{units, buildings};
                if (!object_layout->valid() || *object_layout == object_capacity::Layout{})
                    return std::unexpected(Rejection::invalid_archive);
            }
        }
        std::optional<map_size_profiles::RecordedStart> map_start;
        if (map_bound) {
            map_start = map_size_profiles::RecordedStart{header[map_start_offset], header[map_start_offset + 1],
                read_value<std::uint16_t>(header.data() + map_start_offset + 2)};
            if (!map_start->valid()) return std::unexpected(Rejection::invalid_archive);
        }
        const auto input_offset = schema_offset + 2 * count;
        header.resize(input_offset + input_count * input_record_size);
        const auto offset = header.size() + digest_length;
        if ((!count && !object_layout && !map_start) || !native_bytes || native_bytes > largest_payload || size != offset + native_bytes ||
            !read_exact(source.get(), std::span{header}.subspan(schema_offset)))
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
        for (auto i = input_offset; i < header.size(); i += input_record_size) {
            const auto source_kind = static_cast<RoNFixesModFileSource>(header[i]);
            const auto bytes = read_value<std::uint32_t>(header.data() + i + input_size_offset);
            const auto boundary = read_value<std::uint32_t>(header.data() + i + input_packet_offset);
            const auto digest = digest_at(header, i + input_digest_offset);
            if (boundary < after_packets || !valid_input(source_kind, bytes, digest))
                return std::unexpected(Rejection::invalid_archive);
            inputs.push_back({source_kind, bytes, boundary, std::string(digest)});
            after_packets = boundary;
        }
        if (exe != local.executable_sha256) return std::unexpected(Rejection::different_executable);
        if (!check.verify && simulation != local.simulation_sha256) return std::unexpected(Rejection::different_simulation);
        if (!all_supported) return std::unexpected(Rejection::unsupported_command);
        if (file_handle_sha256(source.get()) != expected_payload)
            return std::unexpected(Rejection::invalid_archive);
        Playback playback(std::move(source), offset, native_bytes, std::string(expected_payload), std::move(required),
                          format, std::string(digest_at(manifest_digest, 0)), std::string(packages), std::move(inputs),
                          object_layout, map_start);
        if (object_layout && purpose == ReadPurpose::playback &&
            (!layout_check.accept || !layout_check.accept(layout_check.context, *object_layout)))
            return std::unexpected(Rejection::unchecked_object_layout);
        if (input_count && purpose == ReadPurpose::playback &&
            (!input_check.accept || !input_check.accept(input_check.context, playback.required_inputs())))
            return std::unexpected(Rejection::unchecked_gameplay_inputs);
        const bool verify_map = map_start && purpose == ReadPurpose::playback;
        if (verify_map && !map_check.accept) return std::unexpected(Rejection::unchecked_map_start);
        if (check.verify && !check.verify(check.context, playback, simulation))
            return std::unexpected(Rejection::different_simulation);
        if (verify_map && !map_check.accept(map_check.context, playback, *map_start))
            return std::unexpected(Rejection::unchecked_map_start);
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
        (required.empty() && !recorded.object_layout && !recorded.map_start) ||
        required.size() > 255 * 255 || !valid_format(format))
        throw std::invalid_argument("Invalid replay compatibility requirements");
    const bool package_bound = !recorded.selected_packages_sha256.empty();
    const auto inputs = recorded.observed_inputs;
    const bool input_bound = !inputs.empty();
    const bool layout_bound = recorded.object_layout.has_value();
    const bool map_bound = recorded.map_start.has_value();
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

    const auto schema_offset = map_bound ? map_start_end : layout_bound ? layout_end : input_bound ? layout_offset
                                          : package_bound ? inputs_count_offset : fixed_header;
    const auto input_offset = schema_offset + ordered.size() * 2;
    std::vector<std::uint8_t> header(input_offset + inputs.size() * input_record_size);
    std::ranges::copy(magic, header.begin());
    put_value(header.data() + version_offset, map_bound ? generated_map_version : layout_bound ? object_layout_version :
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
    if (input_bound || layout_bound || map_bound)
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
    const bool archive_required = !required.empty() || recorded.object_layout.has_value() || recorded.map_start.has_value();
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
