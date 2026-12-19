#pragma once

#include "core/platform.hpp"
#include "game/ee2024/command_framing.hpp"
#include "game/ee2024/object_capacity.hpp"
#include "game/ee2024/map_size_profiles.hpp"
#include "mods/artifact_sidecar.hpp"

#include <expected>
#include <RoNFixes/mod_events.h>

namespace rf::replay_archive {

using host_commands::Schema;

inline constexpr std::size_t max_observed_inputs = 4096;

struct ObservedInput {
    RoNFixesModFileSource source;
    std::uint32_t size;
    std::uint32_t after_packets;
    std::string sha256;

    bool operator==(const ObservedInput&) const = default;
};

struct BhsFile {
    // UTF-8 logical path with forward slashes, relative to the bundle root.
    std::string relative_path;
    std::vector<std::uint8_t> bytes;

    bool operator==(const BhsFile&) const = default;
};

struct BhsRoot {
    // The setup-selected script can keep its native source and still retain
    // its original position among additional BHS scripts.
    static constexpr std::uint32_t native_slot = UINT32_MAX;
    std::uint32_t file_index{};
    bool game_script{};
    bool run_during_pause{};

    bool operator==(const BhsRoot&) const = default;
};

struct BhsBundle {
    std::vector<BhsFile> files;
    // Effective execution order, including the resolved game-script slot if present.
    std::vector<BhsRoot> roots;

    bool operator==(const BhsBundle&) const = default;
};

inline constexpr std::size_t max_bhs_bundle_size = 32 * 1024 * 1024;
std::vector<std::uint8_t> encode_bhs_bundle(const BhsBundle& bundle);
std::optional<BhsBundle> decode_bhs_bundle(std::span<const std::uint8_t> bytes);

// The caller chooses a new directory inside its owned replay cache. On return
// every source is pinned for read-only access and stays available until destruction.
class StagedBhsBundle {
public:
    StagedBhsBundle(const std::filesystem::path& directory, const BhsBundle& bundle);
    ~StagedBhsBundle();
    StagedBhsBundle(const StagedBhsBundle&) = delete;
    StagedBhsBundle& operator=(const StagedBhsBundle&) = delete;
    const std::filesystem::path& path(std::size_t index) const { return paths_.at(index); }

private:
    void clear() noexcept;
    std::vector<std::filesystem::path> paths_, directories_;
    std::vector<Handle> sources_, directory_pins_;
};

struct Session {
    std::string_view executable_sha256;
    std::string_view simulation_sha256;
    // Recording evidence measured for the scenario and game packages. The
    // opener verifies this separately after resolving the native selection.
    std::string_view selected_packages_sha256{};
    std::span<const ObservedInput> observed_inputs{};
    std::optional<object_capacity::Layout> object_layout{};
    std::optional<map_size_profiles::RecordedStart> map_start{};
    const BhsBundle* bhs_bundle{};
};

enum class Rejection {
    file_error, not_archive, invalid_archive, unsupported_version, different_executable,
    different_simulation, unsupported_command, unchecked_gameplay_inputs, unchecked_object_layout, unchecked_map_start,
    unchecked_bhs_bundle
};

class Playback;

enum class ReadPurpose { playback, metadata };

// For solo playback the local simulation can depend on the verified native
// header. The caller must compare the exact recorded digest before admission.
struct SimulationCheck {
    void* context{};
    bool (*verify)(void*, const Playback&, std::string_view recorded_digest){};
};

// A caller that can enforce the recorded content and its packet boundaries
// must accept the fully verified list before the native payload is released.
struct GameplayInputCheck {
    void* context{};
    bool (*accept)(void*, std::span<const ObservedInput>){};
};

// Check the admission policy without mutating the world. The caller must bind the
// admitted limits to native initialization or load before it stages the payload.
struct ObjectLayoutCheck {
    void* context{};
    bool (*accept)(void*, object_capacity::Layout){};
};

// Before playback, the caller must check the verified native header against
// these fields and enforce the recorded size in its fresh-start adapter.
struct MapStartCheck {
    void* context{};
    bool (*accept)(void*, const Playback&, map_size_profiles::RecordedStart){};
};

// Required for playback with an archived BHS bundle. The caller must enforce
// the verified sources and order before starting the native replay.
struct BhsBundleCheck {
    void* context{};
    bool (*accept)(void*, const Playback&, const BhsBundle&){};
};

class Playback {
public:
    // Copies the verified native bytes to a new private path and pins that exact
    // revision for read-only native opens. Keep the returned handle until native close.
    // The caller owns cleanup of the private path, including after staging failure.
    [[nodiscard]] Handle stage(const std::filesystem::path& output) const;
    std::span<const Schema> required_schemas() const noexcept { return schemas_; }
    std::string_view manifest_sha256() const noexcept { return manifest_digest_; }
    std::string_view selected_packages_sha256() const noexcept { return selected_packages_digest_; }
    command_framing::PacketFormat packet_format() const noexcept { return format_; }
    std::span<const ObservedInput> required_inputs() const noexcept { return observed_inputs_; }
    std::optional<object_capacity::Layout> object_layout() const noexcept { return object_layout_; }
    std::optional<map_size_profiles::RecordedStart> map_start() const noexcept { return map_start_; }
    const BhsBundle* bhs_bundle() const noexcept { return bhs_bundle_ ? &*bhs_bundle_ : nullptr; }

private:
    friend std::expected<Playback, Rejection> admit(const std::filesystem::path&, const Session&,
                                                     std::span<const host_commands::Registration>, SimulationCheck,
                                                     GameplayInputCheck, ReadPurpose, ObjectLayoutCheck, MapStartCheck,
                                                     BhsBundleCheck);
    Playback(Handle file, std::uint64_t offset, std::uint64_t length, std::string digest,
             std::vector<Schema> schemas, command_framing::PacketFormat format, std::string manifest_digest,
             std::string selected_packages_digest, std::vector<ObservedInput> observed_inputs,
             std::optional<object_capacity::Layout> object_layout,
             std::optional<map_size_profiles::RecordedStart> map_start, std::optional<BhsBundle> bhs_bundle) noexcept;
    Handle source_;
    std::uint64_t offset_;
    std::uint64_t length_;
    std::string digest_;
    std::vector<Schema> schemas_;
    command_framing::PacketFormat format_;
    std::string manifest_digest_;
    std::string selected_packages_digest_;
    std::vector<ObservedInput> observed_inputs_;
    std::optional<object_capacity::Layout> object_layout_;
    std::optional<map_size_profiles::RecordedStart> map_start_;
    std::optional<BhsBundle> bhs_bundle_;
};

// Reads the metadata and the payload from one pinned, read-only file revision.
// Required versions need both a registered handler and a pure body validator.
std::expected<Playback, Rejection> admit(const std::filesystem::path& path, const Session& local,
                                         std::span<const host_commands::Registration> installed,
                                         SimulationCheck check = {}, GameplayInputCheck input_check = {},
                                         ReadPurpose purpose = ReadPurpose::playback, ObjectLayoutCheck layout_check = {},
                                         MapStartCheck map_check = {}, BhsBundleCheck bhs_check = {});

// Source must be a completed recording. Output is an unpublished empty file that
// the caller may publish only on success. Never write into the native replay path.
void write(const std::filesystem::path& native_path, HANDLE output, const Session& recorded,
           std::span<const Schema> required, command_framing::PacketFormat format);

// Publishes this exact promoted gzip revision under the original recording's name,
// using .ronreplay for captures that require host schemas, expanded object limits,
// a selected map profile or bundled BHS sources.
// An ordinary native copy
// needs an explicit destination. Existing recordings are never replaced.
bool publish(const std::filesystem::path& native_path, const mods::ArtifactFileRevision& revision,
             mods::ArtifactGzipTrailer trailer, std::string_view closed_digest,
             const Session& recorded, std::span<const Schema> required,
             command_framing::PacketFormat format, const std::filesystem::path& original_path = {});

}
