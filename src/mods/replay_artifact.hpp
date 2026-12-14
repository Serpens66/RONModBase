#pragma once

#include <cstdint>

namespace rf::mods {

struct ArtifactFileRevision;
struct ArtifactGzipTrailer;

inline constexpr char bind_replay_artifact_export[] = "RoNModBasePluginBindReplayArtifactV1";

// All pointers are borrowed for the synchronous callback. The observer owns
// the native close hooks and RONModBase owns capture and archive publication.
struct ReplayArtifactCompletion {
    std::uintptr_t output;
    const wchar_t* path;
    const ArtifactFileRevision* opened_gzip;
    const ArtifactGzipTrailer* trailer;
    const char* closed_digest;
};

using WantsReplayArtifact = std::uint32_t (__stdcall *)(std::uintptr_t output) noexcept;
using ReplayArtifactFinished = void (__stdcall *)(const ReplayArtifactCompletion*) noexcept;
using BindReplayArtifact = void (__stdcall *)(WantsReplayArtifact, ReplayArtifactFinished) noexcept;

}
