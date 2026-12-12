#include "fixes/mod_observation/artifact.hpp"
#include "mods/runtime_observation.hpp"
#include <RoNFixes/mod_events.h>
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
std::wstring observed_path;
RoNFixesModEventKind observed_kind{};
std::size_t events{};

void check(bool passed, const char* message) {
    if (!passed) throw std::runtime_error(message);
}

struct NativeString {
    std::uintptr_t data;
    std::uint16_t constant_length;
    std::uint16_t offset;
    std::uint16_t length;
    std::uint8_t flags;
    std::uint8_t module;
};
static_assert(sizeof(NativeString) == 12);

std::uintptr_t address(const void* ptr) { return reinterpret_cast<std::uintptr_t>(ptr); }

void call_hook(const std::vector<rf::HookRequest>& hooks, std::string_view name, safetyhook::Context& context) {
    const auto hook = std::ranges::find(hooks, name, &rf::HookRequest::name);
    check(hook != hooks.end(), "Missing artifact hook");
    SetLastError(ERROR_RETRY);
    errno = EAGAIN;
    reinterpret_cast<safetyhook::MidHookFn>(hook->destination)(context);
    check(GetLastError() == ERROR_RETRY && errno == EAGAIN, "Artifact hook changed thread error state");
}
}

namespace rf::mods {
void observe_artifact(RoNFixesModEventKind kind, std::wstring_view path,
                      const ArtifactFileRevision*, std::optional<ArtifactGzipTrailer>) noexcept {
    try { observed_path = path; } catch (...) { std::terminate(); }
    observed_kind = kind;
    ++events;
    SetLastError(ERROR_BAD_COMMAND);
    errno = EINVAL;
}
}

int main() try {
    rf::BuildIdentity identity{rf::ee2024_hash, rf::ee2024_guid, 1, IMAGE_FILE_MACHINE_I386};
    const auto hooks = rf::mod_observation::artifact_hooks(identity);
    const std::wstring path = L"xDirectory\\Trial.svx";
    auto string = NativeString{address(path.c_str()), 0, 1, static_cast<std::uint16_t>(path.size() - 1), 1, 0};

    alignas(std::uintptr_t) std::array<std::byte, 0x80> frame{};
    safetyhook::Context context{};
    context.ebp = address(frame.data() + frame.size());
    const auto set_string = [&](std::size_t offset, const NativeString& value) {
        std::memcpy(frame.data() + frame.size() - offset, &value, sizeof(value));
    };

    call_hook(hooks, "save_writer_finished", context);
    check(!events, "An empty path from a deferred save emitted an event");
    set_string(0x64, string);
    context.esi = 2;
    call_hook(hooks, "save_writer_finished", context);
    check(!events, "A rejected save emitted an event");
    context.esi = 0;
    call_hook(hooks, "save_writer_finished", context);
    check(events == 1 && observed_kind == RF_MOD_SAVE_WRITER_FINISHED && observed_path == L"Directory\\Trial.svx",
          "A native save writer did not emit its resolved file name");

    const auto guts = address(path.c_str());
    string.flags = 0;
    string.data = address(&guts);
    set_string(0x68, string);
    call_hook(hooks, "ctw_save_writer_finished", context);
    set_string(0x60, string);
    call_hook(hooks, "save_reader_finished", context);
    set_string(0x54, string);
    call_hook(hooks, "ctw_save_reader_finished", context);
    check(events == 4 && observed_kind == RF_MOD_SAVE_READER_FINISHED && observed_path == L"Directory\\Trial.svx",
          "File name storage for native save readers or CTW writer was not decoded");

    alignas(std::uintptr_t) std::array<std::byte, 0x60> replay{};
    std::memcpy(replay.data() + 0x48, &string, sizeof(string));
    context.edi = address(replay.data());
    call_hook(hooks, "replay_header_accepted", context);
    check(events == 5 && observed_kind == RF_MOD_REPLAY_HEADER_ACCEPTED, "Replay header was not observed");

    std::array<std::uintptr_t, 2> args{0, address(path.c_str())};
    context.esp = address(args.data());
    context.ebx = address(&string);
    call_hook(hooks, "replay_promoted", context);
    check(events == 5, "Rename with a nonmatching destination was reported");
    args[1] = address(path.c_str() + 1);
    context.eax = static_cast<std::uintptr_t>(-1);
    call_hook(hooks, "replay_promoted", context);
    check(events == 5, "Failed rename was reported");
    context.eax = 0;
    call_hook(hooks, "replay_promoted", context);
    check(events == 6 && observed_kind == RF_MOD_REPLAY_PROMOTED, "Successful replay rename not observed");

    string.data = 1;
    set_string(0x64, string);
    call_hook(hooks, "save_writer_finished", context);
    check(events == 6, "Invalid native name produced an event");
    std::cout << "Save and replay observation contracts passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
