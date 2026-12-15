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

struct Session {
    std::string_view executable_sha256;
    std::string_view simulation_sha256;
    // Recording evidence measured for the scenario and game packages. The
    // opener verifies this separately after resolving the native selection.
    std::string_view selected_packages_sha256{};
    std::span<const ObservedInput> observed_inputs{};
    std::optional<object_capacity::Layout> object_layout{};
    std::optional<map_size_profiles::RecordedStart> map_start{};
};

enum class Rejection {
    file_error, not_archive, invalid_archive, unsupported_version, different_executable,
    different_simulation, unsupported_command, unchecked_gameplay_inputs, unchecked_object_layout, unchecked_map_start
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

private:
    friend std::expected<Playback, Rejection> admit(const std::filesystem::path&, const Session&,
                                                     std::span<const host_commands::Registration>, SimulationCheck,
                                                     GameplayInputCheck, ReadPurpose, ObjectLayoutCheck, MapStartCheck);
    Playback(Handle file, std::uint64_t offset, std::uint64_t length, std::string digest,
             std::vector<Schema> schemas, command_framing::PacketFormat format, std::string manifest_digest,
             std::string selected_packages_digest, std::vector<ObservedInput> observed_inputs,
             std::optional<object_capacity::Layout> object_layout,
             std::optional<map_size_profiles::RecordedStart> map_start) noexcept;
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
};

// Reads the metadata and the payload from one pinned, read-only file revision.
// Required versions need both a registered handler and a pure body validator.
std::expected<Playback, Rejection> admit(const std::filesystem::path& path, const Session& local,
                                         std::span<const host_commands::Registration> installed,
                                         SimulationCheck check = {}, GameplayInputCheck input_check = {},
                                         ReadPurpose purpose = ReadPurpose::playback, ObjectLayoutCheck layout_check = {},
                                         MapStartCheck map_check = {});

// Source must be a completed recording. Output is an unpublished empty file that
// the caller may publish only on success. Never write into the native replay path.
void write(const std::filesystem::path& native_path, HANDLE output, const Session& recorded,
           std::span<const Schema> required, command_framing::PacketFormat format);

// Publishes this exact promoted gzip revision under the original recording's name,
// using .ronreplay for captures that require host schemas, expanded object limits or a selected map profile.
// An ordinary native copy
// needs an explicit destination. Existing recordings are never replaced.
bool publish(const std::filesystem::path& native_path, const mods::ArtifactFileRevision& revision,
             mods::ArtifactGzipTrailer trailer, std::string_view closed_digest,
             const Session& recorded, std::span<const Schema> required,
             command_framing::PacketFormat format, const std::filesystem::path& original_path = {});

}
