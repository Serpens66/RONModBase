#pragma once

#include <RoNFixes/mod_events.h>
#include <windows.h>
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace rf::mods {

struct ArtifactFileRevision {
    std::uint64_t volume;
    std::array<unsigned char, 16> file_id;
    std::int64_t created;
    std::int64_t changed;
    std::int64_t written;
    std::int64_t bytes;

    bool same_file_id(const ArtifactFileRevision& other) const noexcept;
    bool same_file(const ArtifactFileRevision& other) const noexcept;
    bool operator==(const ArtifactFileRevision& other) const = default;
};

struct ArtifactGzipTrailer {
    std::uint32_t crc32;
    std::uint32_t uncompressed_bytes;
};

struct ArtifactObservation {
    RoNFixesModOrigin origin;
    RoNFixesModFileSource source;
    std::string package;
    std::string file;
};

struct ArtifactSidecarJob {
    std::filesystem::path path;
    ArtifactFileRevision revision;
    std::optional<ArtifactGzipTrailer> gzip;
    RoNFixesModEventKind kind;
    std::string context;
    std::vector<ArtifactObservation> observed;
};

enum class ArtifactSidecarResult { skipped, published, present, missing };

struct ArtifactOutboxSlot {
    volatile LONG committed;
    std::array<unsigned char, 128 * 1024> payload;
};

// A fixed-layout shared mapping. The launcher drains it only after the
// process has exited. No pointers or library-owned state cross processes.
struct ArtifactOutbox {
    volatile LONG next_write;
    volatile LONG next_read;
    std::array<ArtifactOutboxSlot, 48> writes;
    std::array<ArtifactOutboxSlot, 16> reads;
};

std::optional<ArtifactFileRevision> artifact_revision(HANDLE file) noexcept;
std::optional<ArtifactFileRevision> artifact_revision(const std::filesystem::path& path) noexcept;
// The caller owns a read handle to a stable revision.
bool artifact_has_gzip_trailer(HANDLE file, std::int64_t size, ArtifactGzipTrailer expected) noexcept;
ArtifactSidecarResult process_artifact_sidecar(const ArtifactSidecarJob& job);
bool bind_artifact_outbox(HANDLE mapping) noexcept;
// Only after bootstrap hook rollback, before game callbacks can run.
void unbind_artifact_outbox() noexcept;
bool artifact_outbox_enabled() noexcept;
bool enqueue_artifact_sidecar(ArtifactOutbox& outbox, const ArtifactSidecarJob& job) noexcept;
void drain_artifact_outbox(const ArtifactOutbox& outbox) noexcept;
void submit_artifact_sidecar(const ArtifactSidecarJob& job) noexcept;

}
