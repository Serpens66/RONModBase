#pragma once

#include "artifact_sidecar.hpp"
#include <RoNFixes/mod_events.h>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rf::mods {

struct ObservedFile {
    RoNFixesModOrigin origin;
    std::string package;
    std::string file;
};

// Interpret an observed path only within a local package directory or a
// Steam Workshop app-folder layout. Never infer activation from disk contents.
std::optional<ObservedFile> identify_observed_mod(const std::filesystem::path& game_root,
                                                  const std::filesystem::path& absolute_file);

class ModObservation {
    struct Context {
        std::uint64_t instance;
        std::string name;
        std::map<std::filesystem::path, ArtifactObservation> observed_files;
    };

    std::filesystem::path game_root_;
    std::size_t capacity_;
    std::uint64_t sequence_{};
    std::uint64_t next_context_{1};
    std::vector<Context> contexts_;
    std::deque<RoNFixesModEventV1> events_;
    std::map<std::filesystem::path, ObservedFile> generated_rules_;
    mutable std::mutex mutex_;

    RoNFixesModEventV1 push_event(const Context& context, RoNFixesModEventKind kind,
                                RoNFixesModFileSource source = RF_MOD_SOURCE_NONE,
                                const ObservedFile* file = nullptr);

public:
    explicit ModObservation(std::filesystem::path game_root, std::size_t capacity = 1024);
    bool bind_generated_rules(const std::filesystem::path& generated, const std::filesystem::path& fragment);
    void forget_generated_rules(const std::filesystem::path& generated);
    RoNFixesModEventV1 enter(std::string_view mode);
    std::optional<RoNFixesModEventV1> leave();
    std::optional<RoNFixesModEventV1> file(const std::filesystem::path& absolute_file,
                                            RoNFixesModFileSource source);
    RoNFixesModEventV1 artifact(RoNFixesModEventKind kind, const std::filesystem::path& absolute_file,
                               ArtifactSidecarJob* sidecar = nullptr);
    RoNFixesModEventResult read(std::uint64_t after_sequence, RoNFixesModEventV1& event) const;
};

bool bind_observed_rules(const std::filesystem::path& generated, const std::filesystem::path& fragment) noexcept;
void forget_observed_rules(const std::filesystem::path& generated) noexcept;
void initialize_mod_observation(const std::filesystem::path& game_root);
// Only after bootstrap hook rollback, before game callbacks can run.
void abort_mod_observation() noexcept;
bool enter_observed_context(std::string_view mode) noexcept;
void leave_observed_context() noexcept;
void observe_opened_file(std::wstring_view path, RoNFixesModFileSource source) noexcept;
void observe_artifact(RoNFixesModEventKind kind, std::wstring_view path,
                      const ArtifactFileRevision* opened_file = nullptr,
                      std::optional<ArtifactGzipTrailer> gzip = {}) noexcept;
std::uint32_t read_mod_event(std::uint64_t after_sequence, RoNFixesModEventV1* event,
                             std::uint32_t size) noexcept;

}
