#include "artifact_sidecar.hpp"
#include "core/platform.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <format>
#include <limits>
#include <stdexcept>
#include <type_traits>

namespace rf::mods {
namespace {

static_assert(std::is_standard_layout_v<ArtifactOutbox> && std::is_trivial_v<ArtifactOutbox>);

namespace fs = std::filesystem;
constexpr DWORD observe_share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
constexpr std::string_view header = "ronfixes-artifact-observation-v1\nsha256\t";
std::atomic<ArtifactOutbox*> live_outbox{};
std::atomic<bool> reported_outbox_limit{};
std::atomic<unsigned> temporary_sequence{};

bool writing(RoNFixesModEventKind kind) noexcept {
    return kind == RF_MOD_SAVE_WRITER_FINISHED || kind == RF_MOD_REPLAY_PROMOTED;
}

bool reading(RoNFixesModEventKind kind) noexcept {
    return kind == RF_MOD_SAVE_READER_FINISHED || kind == RF_MOD_REPLAY_HEADER_ACCEPTED;
}

fs::path win32_path(const fs::path& path) {
    if (path.native().size() < MAX_PATH || path.native().starts_with(L"\\\\?\\"))
        return path;
    if (path.native().starts_with(L"\\\\"))
        return fs::path(L"\\\\?\\UNC\\" + path.native().substr(2));
    return fs::path(L"\\\\?\\" + path.native());
}

struct JobHeader {
    ArtifactFileRevision revision;
    ArtifactGzipTrailer trailer;
    std::uint32_t kind;
    std::uint32_t gzip;
    std::uint32_t observations;
};

class JobWriter {
    std::span<unsigned char> available_;
public:
    explicit JobWriter(std::span<unsigned char> available) : available_(available) {}

    template<class Item>
    bool value(const Item& item) noexcept {
        static_assert(std::is_trivially_copyable_v<Item>);
        if (available_.size() < sizeof(item)) return false;
        std::memcpy(available_.data(), &item, sizeof(item));
        available_ = available_.subspan(sizeof(item));
        return true;
    }

    template<class Char>
    bool string(std::basic_string_view<Char> text) noexcept {
        if (text.size() > (std::numeric_limits<std::uint32_t>::max)()) return false;
        const auto count = static_cast<std::uint32_t>(text.size());
        if (!value(count) || count > available_.size() / sizeof(Char)) return false;
        if (count) std::memcpy(available_.data(), text.data(), count * sizeof(Char));
        available_ = available_.subspan(count * sizeof(Char));
        return true;
    }

    std::size_t remaining() const noexcept { return available_.size(); }
};

class JobReader {
    std::span<const unsigned char> available_;
public:
    explicit JobReader(std::span<const unsigned char> available) : available_(available) {}

    template<class Item>
    Item value() {
        static_assert(std::is_trivially_copyable_v<Item>);
        if (available_.size() < sizeof(Item)) throw std::runtime_error("Truncated artifact job");
        Item result{};
        std::memcpy(&result, available_.data(), sizeof(result));
        available_ = available_.subspan(sizeof(result));
        return result;
    }

    template<class Char>
    std::basic_string<Char> string() {
        const auto count = value<std::uint32_t>();
        if (count > available_.size() / sizeof(Char)) throw std::runtime_error("Truncated artifact job text");
        std::basic_string<Char> result(count, Char{});
        if (count) std::memcpy(result.data(), available_.data(), count * sizeof(Char));
        available_ = available_.subspan(count * sizeof(Char));
        return result;
    }

    bool complete() const noexcept { return available_.empty(); }
};

ArtifactSidecarJob decode_job(std::span<const unsigned char> bytes, bool write) {
    JobReader source(bytes);
    const auto description = source.value<JobHeader>();
    const auto kind = static_cast<RoNFixesModEventKind>(description.kind);
    if ((write ? !writing(kind) : !reading(kind)) || description.gzip > 1 || description.observations > 16384 ||
        (!write && (description.gzip || description.observations)))
        throw std::runtime_error("Invalid artifact job");
    const auto path = source.string<wchar_t>();
    ArtifactSidecarJob job{fs::path(path), description.revision, {}, kind, source.string<char>(), {}};
    if (path.find(L'\0') != path.npos || !job.path.is_absolute()) throw std::runtime_error("Invalid artifact path");
    if (description.gzip) job.gzip = description.trailer;
    for (std::uint32_t i = 0; i < description.observations; ++i) {
        job.observed.push_back({source.value<RoNFixesModOrigin>(), source.value<RoNFixesModFileSource>(),
                                source.string<char>(), source.string<char>()});
    }
    if (!source.complete()) throw std::runtime_error("Unexpected artifact job data");
    return job;
}

template<std::size_t Size>
ArtifactOutboxSlot* reserve_slot(volatile LONG& next, std::array<ArtifactOutboxSlot, Size>& slots) noexcept {
    auto index = InterlockedCompareExchange(&next, 0, 0);
    while (index >= 0 && static_cast<std::size_t>(index) < Size) {
        const auto previous = InterlockedCompareExchange(&next, index + 1, index);
        if (previous == index) return &slots[static_cast<std::size_t>(index)];
        index = previous;
    }
    return nullptr;
}

std::string escaped(std::string_view value) {
    std::string result;
    for (const char ch : value) {
        switch (ch) {
        case '\\': result += "\\\\"; break;
        case '\n': result += "\\n"; break;
        case '\r': result += "\\r"; break;
        case '\t': result += "\\t"; break;
        default: result += ch; break;
        }
    }
    return result;
}

bool read_at(HANDLE file, std::int64_t offset, std::span<unsigned char> data) noexcept {
    LARGE_INTEGER position{};
    position.QuadPart = offset;
    DWORD read{};
    return SetFilePointerEx(file, position, nullptr, FILE_BEGIN) &&
        ReadFile(file, data.data(), static_cast<DWORD>(data.size()), &read, nullptr) && read == data.size();
}

std::uint32_t little_u32(std::span<const unsigned char, 4> bytes) noexcept {
    return bytes[0] | (std::uint32_t{bytes[1]} << 8) | (std::uint32_t{bytes[2]} << 16) |
        (std::uint32_t{bytes[3]} << 24);
}

bool check_trailer(HANDLE file, std::int64_t size, ArtifactGzipTrailer expected) noexcept {
    std::array<unsigned char, 3> signature{};
    std::array<unsigned char, 8> footer{};
    return size >= 20 && read_at(file, 0, signature) &&
        signature == std::array<unsigned char, 3>{0x1f, 0x8b, 8} &&
        read_at(file, size - 8, footer) &&
        little_u32(std::span(footer).first<4>()) == expected.crc32 &&
        little_u32(std::span(footer).last<4>()) == expected.uncompressed_bytes;
}

bool has_sidecar(const fs::path& sidecar, std::string_view expected, bool exact) {
    const auto native_sidecar = win32_path(sidecar);
    Handle file(CreateFileW(native_sidecar.c_str(), GENERIC_READ, observe_share, nullptr, OPEN_EXISTING,
                            FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file || GetFileType(file.get()) != FILE_TYPE_DISK) return false;
    LARGE_INTEGER size{};
    if (exact && (!GetFileSizeEx(file.get(), &size) || size.QuadPart != static_cast<LONGLONG>(expected.size())))
        return false;
    std::vector<unsigned char> actual(expected.size());
    return read_at(file.get(), 0, actual) &&
        std::string_view(reinterpret_cast<const char*>(actual.data()), actual.size()) == expected;
}

bool publish(const fs::path& sidecar, std::string_view data) {
    auto temporary = sidecar;
    temporary += std::format(L".tmp.{}.{}", GetCurrentProcessId(), temporary_sequence.fetch_add(1));
    const auto native_temporary = win32_path(temporary);
    const auto native_sidecar = win32_path(sidecar);
    // Both names are in the same directory. Fail if another publisher wins
    // rather than replacing an unrelated or already published file.
    Handle output(CreateFileW(native_temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!output) {
        runtime_event(std::format("MODARTIFACT sidecar temporary file I/O code={}", GetLastError()));
        return false;
    }
    DWORD written{};
    const bool ready = data.size() <= MAXDWORD &&
        WriteFile(output.get(), data.data(), static_cast<DWORD>(data.size()), &written, nullptr) &&
        written == data.size() && FlushFileBuffers(output.get());
    const auto write_error = GetLastError();
    output = Handle{};
    if (ready && MoveFileExW(native_temporary.c_str(), native_sidecar.c_str(), MOVEFILE_WRITE_THROUGH)) return true;
    const auto error = ready ? GetLastError() : write_error;
    DeleteFileW(native_temporary.c_str());
    runtime_event(std::format("MODARTIFACT sidecar publish I/O code={}", error));
    return false;
}

void process_job(const ArtifactOutboxSlot& slot, bool write) noexcept {
    unsigned kind{};
    try {
        const auto length = slot.committed;
        if (length <= 0 || static_cast<std::size_t>(length) > slot.payload.size()) return;
        const auto job = decode_job(std::span(slot.payload).first(static_cast<std::size_t>(length)), write);
        kind = static_cast<unsigned>(job.kind);
        const auto result = process_artifact_sidecar(job);
        std::string_view outcome;
        switch (result) {
        case ArtifactSidecarResult::published: outcome = "sidecar published"; break;
        case ArtifactSidecarResult::present: outcome = "sidecar matched artifact digest"; break;
        case ArtifactSidecarResult::missing: outcome = "no sidecar for artifact digest"; break;
        case ArtifactSidecarResult::skipped: outcome = "sidecar skipped: artifact changed or unavailable"; break;
        }
        runtime_event(std::format("MODARTIFACT {} kind={}", outcome, kind));
    } catch (...) {
        // Avoid allocating on the error path. Each normal outcome above
        // carries its native event kind.
        const auto* reason = kind == RF_MOD_SAVE_READER_FINISHED ? "save reader" :
            kind == RF_MOD_REPLAY_HEADER_ACCEPTED ? "replay reader" :
            kind == RF_MOD_SAVE_WRITER_FINISHED ? "save writer" :
            kind == RF_MOD_REPLAY_PROMOTED ? "replay writer" : "invalid outbox slot";
        char message[96]{};
        std::snprintf(message, sizeof(message), "MODARTIFACT sidecar skipped: I/O failed (%s)", reason);
        runtime_event(message);
    }
}

}

bool ArtifactFileRevision::same_file_id(const ArtifactFileRevision& other) const noexcept {
    return volume == other.volume && file_id == other.file_id;
}

bool ArtifactFileRevision::same_file(const ArtifactFileRevision& other) const noexcept {
    return same_file_id(other) && created == other.created;
}

std::optional<ArtifactFileRevision> artifact_revision(HANDLE file) noexcept {
    FILE_ID_INFO id{};
    FILE_BASIC_INFO basic{};
    FILE_STANDARD_INFO standard{};
    if (!file || file == INVALID_HANDLE_VALUE || GetFileType(file) != FILE_TYPE_DISK ||
        !GetFileInformationByHandleEx(file, FileIdInfo, &id, sizeof(id)) ||
        !GetFileInformationByHandleEx(file, FileBasicInfo, &basic, sizeof(basic)) ||
        !GetFileInformationByHandleEx(file, FileStandardInfo, &standard, sizeof(standard)) ||
        standard.DeletePending || standard.Directory || standard.EndOfFile.QuadPart < 0 ||
        (basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return {};
    ArtifactFileRevision result{id.VolumeSerialNumber, {}, basic.CreationTime.QuadPart,
        basic.ChangeTime.QuadPart, basic.LastWriteTime.QuadPart, standard.EndOfFile.QuadPart};
    std::copy(std::begin(id.FileId.Identifier), std::end(id.FileId.Identifier), result.file_id.begin());
    if (result.file_id == std::array<unsigned char, 16>{} || result.changed == 0) return {};
    return result;
}

std::optional<ArtifactFileRevision> artifact_revision(const fs::path& path) noexcept {
    try {
        const auto native = win32_path(path);
        Handle file(CreateFileW(native.c_str(), FILE_READ_ATTRIBUTES, observe_share, nullptr, OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        return file ? artifact_revision(file.get()) : std::nullopt;
    } catch (...) { return {}; }
}

bool artifact_has_gzip_trailer(HANDLE file, std::int64_t size, ArtifactGzipTrailer expected) noexcept {
    return check_trailer(file, size, expected);
}

ArtifactSidecarResult process_artifact_sidecar(const ArtifactSidecarJob& job) {
    // Called after the launcher has waited for this game to exit. Open a
    // stable handle or skip rather than hash while an editor/writer is active.
    const bool write = writing(job.kind);
    const auto native = win32_path(job.path);
    Handle file(CreateFileW(native.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (!file || job.revision.bytes == 0 || artifact_revision(file.get()) != job.revision ||
        (job.gzip && !artifact_has_gzip_trailer(file.get(), job.revision.bytes, *job.gzip)) ||
        !SetFilePointerEx(file.get(), LARGE_INTEGER{}, nullptr, FILE_BEGIN))
        return ArtifactSidecarResult::skipped;

    const auto digest = file_handle_sha256(file.get());
    // Check both the hashed handle and the current path before publication.
    if (artifact_revision(file.get()) != job.revision || artifact_revision(job.path) != job.revision)
        return ArtifactSidecarResult::skipped;
    auto sidecar = job.path;
    sidecar += fs::path(".ronfixes-" + digest + ".obs");
    const auto binding = std::string(header) + digest + '\n';
    if (!write) return has_sidecar(sidecar, binding, false) ?
        ArtifactSidecarResult::present : ArtifactSidecarResult::missing;

    auto text = binding + std::format("kind\t{}\ncontext\t{}\n", static_cast<unsigned>(job.kind), escaped(job.context));
    for (const auto& file_observed : job.observed) {
        text += std::format("file\t{}\t{}\t{}\t{}\n", static_cast<unsigned>(file_observed.origin),
                            static_cast<unsigned>(file_observed.source), escaped(file_observed.package),
                            escaped(file_observed.file));
    }
    if (artifact_revision(file.get()) != job.revision || artifact_revision(job.path) != job.revision)
        return ArtifactSidecarResult::skipped;
    if (has_sidecar(sidecar, text, true)) return ArtifactSidecarResult::present;
    if (has_sidecar(sidecar, binding, false)) {
        runtime_event("MODARTIFACT sidecar has the same artifact digest and different observations");
        return ArtifactSidecarResult::skipped;
    }
    if (publish(sidecar, text)) return ArtifactSidecarResult::published;
    return has_sidecar(sidecar, text, true) ? ArtifactSidecarResult::present : ArtifactSidecarResult::skipped;
}

bool bind_artifact_outbox(HANDLE mapping) noexcept {
    const Handle duplicated(mapping);
    if (!duplicated) return false;
    auto* outbox = static_cast<ArtifactOutbox*>(MapViewOfFile(duplicated.get(), FILE_MAP_WRITE, 0, 0,
                                                            sizeof(ArtifactOutbox)));
    if (!outbox) return false;
    ArtifactOutbox* expected = nullptr;
    if (!live_outbox.compare_exchange_strong(expected, outbox, std::memory_order_release))
        UnmapViewOfFile(outbox);
    return true;
}

bool artifact_outbox_enabled() noexcept {
    return live_outbox.load(std::memory_order_acquire) != nullptr;
}

void unbind_artifact_outbox() noexcept {
    if (auto* outbox = live_outbox.exchange(nullptr, std::memory_order_acq_rel))
        UnmapViewOfFile(outbox);
}

bool enqueue_artifact_sidecar(ArtifactOutbox& outbox, const ArtifactSidecarJob& job) noexcept {
    const bool write = writing(job.kind);
    if (!write && !reading(job.kind)) return false;
    const auto& path = job.path.native();
    if (path.empty() || job.observed.size() > 16384) return false;
    auto* slot = write ? reserve_slot(outbox.next_write, outbox.writes) : reserve_slot(outbox.next_read, outbox.reads);
    if (!slot) return false;
    const JobHeader description{job.revision, job.gzip.value_or(ArtifactGzipTrailer{}),
        static_cast<std::uint32_t>(job.kind), job.gzip ? 1u : 0u, static_cast<std::uint32_t>(job.observed.size())};
    JobWriter destination(slot->payload);
    if (!destination.value(description) || !destination.string(std::wstring_view(path)) ||
        !destination.string(std::string_view(job.context))) return false;
    for (const auto& file : job.observed) {
        if (!destination.value(file.origin) || !destination.value(file.source) ||
            !destination.string(std::string_view(file.package)) || !destination.string(std::string_view(file.file)))
            return false;
    }
    InterlockedExchange(&slot->committed, static_cast<LONG>(slot->payload.size() - destination.remaining()));
    return true;
}

void drain_artifact_outbox(const ArtifactOutbox& outbox) noexcept {
    for (const auto& slot : outbox.writes) process_job(slot, true);
    for (const auto& slot : outbox.reads) process_job(slot, false);
}

void submit_artifact_sidecar(const ArtifactSidecarJob& job) noexcept {
    if (auto* outbox = live_outbox.load(std::memory_order_acquire)) {
        if (!enqueue_artifact_sidecar(*outbox, job) && !reported_outbox_limit.exchange(true))
            runtime_event("MODARTIFACT sidecar skipped: process outbox limit reached");
    }
}

}
