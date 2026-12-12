#include "mods/artifact_sidecar.hpp"
#include "core/platform.hpp"
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <iterator>
#include <io.h>
#include <share.h>

namespace {

namespace fs = std::filesystem;
using namespace rf::mods;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

class Fixture {
public:
    fs::path directory;
    Fixture() : directory(fs::temp_directory_path() /
        (L"ronfixes-artifact-sidecar-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
         std::to_wstring(GetTickCount64()))) {
        check(fs::create_directory(directory), "Could not create fixture directory");
    }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(directory, error);
    }
};

void write(const fs::path& path, std::string_view contents) {
    std::ofstream output(path, std::ios::binary);
    output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    output.close();
    check(static_cast<bool>(output), "Could not write fixture");
}

fs::path sidecar_path(const fs::path& artifact) {
    auto result = artifact;
    result += fs::path(".ronfixes-" + rf::stable_file_sha256(artifact) + ".obs");
    return result;
}

ArtifactSidecarJob job(const fs::path& path, RoNFixesModEventKind kind) {
    const auto revision = artifact_revision(path);
    check(revision.has_value(), "Could not read stable fixture identity");
    return {path, *revision, {}, kind, "solo", {{RF_MOD_ORIGIN_LOCAL, RF_MOD_BHS_READ, "fixture", "script.bhs"}}};
}

}

int main() try {
    Fixture fixture;
    const auto save = fixture.directory / L"Test.svx";
    const auto replay = fixture.directory / L"Test.rcx";
    const auto replacement = fixture.directory / L"Replacement.svx";

    // Match the native CRT write-only opening mode used by ordinary Files.
    std::unique_ptr<FILE, decltype(&fclose)> output(_wfsopen(save.c_str(), L"wb", _SH_DENYNO), fclose);
    check(output != nullptr, "Could not open write-only CRT fixture");
    const auto borrowed = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(output.get())));
    const auto live = artifact_revision(borrowed);
    check(live.has_value(), "Could not obtain identity of a write-only native handle");
    check(fputs("native save", output.get()) >= 0 && fflush(output.get()) == 0, "Could not write native fixture");
    const auto observed_while_open = artifact_revision(save);
    check(observed_while_open && live->same_file(*observed_while_open), "Resolved path is not the native stream");
    output.reset();

    auto save_job = job(save, RF_MOD_SAVE_READER_FINISHED);
    check(process_artifact_sidecar(save_job) == ArtifactSidecarResult::missing, "Read created a sidecar");
    save_job.kind = RF_MOD_SAVE_WRITER_FINISHED;
    check(process_artifact_sidecar(save_job) == ArtifactSidecarResult::published, "Save sidecar was not written");
    const auto sidecar = sidecar_path(save);
    std::ifstream saved(sidecar, std::ios::binary);
    std::string contents((std::istreambuf_iterator<char>(saved)), {});
    check(contents.find("context\tsolo\n") != contents.npos && contents.find("fixture\tscript.bhs\n") != contents.npos,
          "Sidecar did not describe the observed context and file");
    save_job.kind = RF_MOD_SAVE_READER_FINISHED;
    check(process_artifact_sidecar(save_job) == ArtifactSidecarResult::present, "Save did not find its sidecar");
    rf::Handle exclusive(CreateFileW(save.c_str(), FILE_APPEND_DATA, 0, nullptr, OPEN_EXISTING,
                                     FILE_ATTRIBUTE_NORMAL, nullptr));
    check(static_cast<bool>(exclusive), "Could not open exclusive writer");
    check(artifact_revision(save) == save_job.revision, "Attributes-only observation conflicted with an exclusive writer");
    check(process_artifact_sidecar(save_job) == ArtifactSidecarResult::skipped, "Launcher hashed a live writer");
    DWORD written{};
    check(WriteFile(exclusive.get(), " changed", 8, &written, nullptr) && written == 8,
          "Sidecar interfered with native writer");
    exclusive = rf::Handle{};
    check(process_artifact_sidecar(save_job) == ArtifactSidecarResult::skipped, "Changed save reused the old revision");

    write(replacement, "native save");
    const auto replacement_identity = artifact_revision(replacement);
    check(replacement_identity && !live->same_file(*replacement_identity), "File identity ignored the native ID");

    constexpr char gzip_fixture[] =
        "\x1f\x8b\x08\x00\x00\x00\x00\x00\x00\x03\x03\x00\x00\x00\x00\x00\x00\x00\x00\x00";
    write(replay, {gzip_fixture, sizeof(gzip_fixture) - 1});
    auto replay_job = job(replay, RF_MOD_REPLAY_PROMOTED);
    replay_job.gzip = ArtifactGzipTrailer{1, 0};
    check(process_artifact_sidecar(replay_job) == ArtifactSidecarResult::skipped, "Unmatched gzip trailer accepted");
    check(!fs::exists(sidecar_path(replay)), "Unmatched gzip trailer left a sidecar");
    replay_job.gzip = ArtifactGzipTrailer{0, 0};
    check(process_artifact_sidecar(replay_job) == ArtifactSidecarResult::published, "Replay sidecar was not written");
    check(process_artifact_sidecar(replay_job) == ArtifactSidecarResult::present, "Replay write was not idempotent");
    replay_job.context = "campaign";
    check(process_artifact_sidecar(replay_job) == ArtifactSidecarResult::skipped,
          "Writer reused metadata from a different context after producing identical bytes");

    const auto moved = fixture.directory / L"Moved.rcx";
    fs::rename(replay, moved);
    write(replay, {gzip_fixture, sizeof(gzip_fixture) - 1});
    check(process_artifact_sidecar(replay_job) == ArtifactSidecarResult::skipped,
          "Path replacement with identical bytes passed as the recorded native operation");

    const auto queued = fixture.directory / L"Queued.svx";
    write(queued, "queued game file");
    const rf::Handle mapping(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                                sizeof(ArtifactOutbox), nullptr));
    check(static_cast<bool>(mapping), "Could not create artifact mapping");
    std::unique_ptr<ArtifactOutbox, decltype(&UnmapViewOfFile)> game(
        static_cast<ArtifactOutbox*>(MapViewOfFile(mapping.get(), FILE_MAP_WRITE, 0, 0, sizeof(ArtifactOutbox))),
        UnmapViewOfFile);
    std::unique_ptr<const ArtifactOutbox, decltype(&UnmapViewOfFile)> launcher(
        static_cast<const ArtifactOutbox*>(MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, sizeof(ArtifactOutbox))),
        UnmapViewOfFile);
    check(game && launcher, "Could not map both ends of artifact outbox");
    auto queued_job = job(queued, RF_MOD_SAVE_WRITER_FINISHED);
    check(enqueue_artifact_sidecar(*game, queued_job), "Could not enqueue an artifact report");
    auto oversized_job = queued_job;
    oversized_job.observed[0].file.assign(200000, 'x');
    check(!enqueue_artifact_sidecar(*game, oversized_job) && !game->writes[1].committed,
          "Partial outbox payload was committed");
    const auto queued_sidecar = sidecar_path(queued);
    check(!fs::exists(queued_sidecar), "The game end wrote a sidecar before drain");
    game.reset();
    drain_artifact_outbox(*launcher);
    check(fs::exists(queued_sidecar), "Launcher did not publish the committed report");
    check(process_artifact_sidecar(queued_job) == ArtifactSidecarResult::present, "Outbox changed the report");

    std::cout << "Artifact sidecar identity and association passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
