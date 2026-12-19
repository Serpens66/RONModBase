#include "artifact.hpp"

#include "core/platform.hpp"
#include "mods/runtime_observation.hpp"
#include <RoNFixes/mod_events.h>
#include <windows.h>
#include <intrin.h>
#include <cerrno>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace rf::mod_observation {
namespace {

// EE 14787288 String::str reads a const buffer from the first word or the
// first pointer in the StringGuts object. The offset is measured in UTF-16
// code units. File::open stores the content-resolved String at File + 8.
struct NativeString {
    std::uintptr_t data;
    std::uint16_t constant_length;
    std::uint16_t offset;
    std::uint16_t length;
    std::uint8_t flags;
    std::uint8_t module;
};
static_assert(sizeof(NativeString) == 12 && offsetof(NativeString, length) == 8);

bool copy_native(std::uintptr_t source, void* destination, std::size_t count) noexcept {
    SIZE_T copied{};
    return source && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(source),
                                       destination, count, &copied) != FALSE && copied == count;
}

struct PreserveThreadState {
    alignas(16) unsigned char floating[512];
    DWORD last_error{};
    int crt_error{};

    PreserveThreadState() noexcept {
        _fxsave(floating);
        last_error = GetLastError();
        crt_error = errno;
    }
    ~PreserveThreadState() {
        errno = crt_error;
        SetLastError(last_error);
        _fxrstor(floating);
    }
};

struct GameCrt {
    std::uintptr_t base{};
    int (__cdecl* fileno)(void*){};
    std::intptr_t (__cdecl* os_handle)(int){};
    int (__cdecl* file_error)(void*){};
    int* (__cdecl* error_value)(){};
};
GameCrt crt;
mods::WantsReplayArtifact wants_replay_artifact{};
mods::ReplayArtifactFinished replay_artifact_finished{};

bool bind_game_crt(const BuildIdentity& identity) noexcept {
    if (crt.base) return true;
    if (identity.image_size < 0x6c5634) return false;
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    GameCrt resolved;
    if (!base || !copy_native(base + 0x6c5630, &resolved.fileno, sizeof(resolved.fileno)) ||
        !copy_native(base + 0x6c5620, &resolved.file_error, sizeof(resolved.file_error)) ||
        !copy_native(base + 0x6c5578, &resolved.error_value, sizeof(resolved.error_value))) return false;
    HMODULE module{};
    if (!resolved.fileno || !resolved.file_error || !resolved.error_value ||
        !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(resolved.fileno), &module)) return false;
    resolved.os_handle = reinterpret_cast<decltype(resolved.os_handle)>(GetProcAddress(module, "_get_osfhandle"));
    if (!resolved.os_handle) return false;
    resolved.base = base;
    crt = resolved;
    return true;
}

struct NativeOpenFile {
    std::uintptr_t gzip{};
    void* stdio{};
};
static_assert(sizeof(NativeOpenFile) == 8);

NativeOpenFile streams(std::uintptr_t file) noexcept {
    NativeOpenFile result;
    if (!copy_native(file, &result, sizeof(result))) return {};
    if (result.gzip) {
        if (result.stdio || !copy_native(result.gzip + 0x40, &result.stdio, sizeof(result.stdio))) return {};
    }
    return result;
}

std::optional<mods::ArtifactFileRevision> revision(const NativeOpenFile& stream, bool writer) noexcept {
    if (!crt.base || !stream.stdio) return {};
    auto* const native_errno = crt.error_value();
    const int old_errno = *native_errno;
    const auto file_number = !writer || !crt.file_error(stream.stdio) ? crt.fileno(stream.stdio) : -1;
    const auto handle = file_number >= 0 ? crt.os_handle(file_number) : -1;
    *native_errno = old_errno;
    if (handle == -1) return {};
    return mods::artifact_revision(reinterpret_cast<HANDLE>(handle));
}

struct PendingClose {
    RoNFixesModEventKind kind{};
    std::uintptr_t frame{};
    std::uintptr_t file{};
    std::uintptr_t gzip{};
    std::optional<mods::ArtifactFileRevision> opened_file;
    std::optional<mods::ArtifactGzipTrailer> trailer;
    bool closed{};
    std::string closed_digest;
};
thread_local PendingClose pending;

void before_file_close(safetyhook::Context& context) noexcept {
    if (!crt.base) return;
    // At File::close entry the sole stack word we need is its native return
    // address. Ignore all general engine file traffic before doing any I/O.
    const auto caller = *reinterpret_cast<const std::uintptr_t*>(context.esp) - crt.base;
    RoNFixesModEventKind kind{};
    bool writer{};
    switch (caller) {
    case 0x1a8612: case 0x3a79a4: kind = RF_MOD_SAVE_WRITER_FINISHED; writer = true; break;
    case 0x1a7605: case 0x1a7664: case 0x3a7c9f: kind = RF_MOD_SAVE_READER_FINISHED; break;
    case 0x552cfa: kind = RF_MOD_REPLAY_PROMOTED; writer = true; break;
    default: return;
    }
    if (!mods::artifact_outbox_enabled() &&
        (kind != RF_MOD_REPLAY_PROMOTED || !wants_replay_artifact || !wants_replay_artifact(context.ecx)))
        return;
    PreserveThreadState preserve;
    const auto stream = streams(context.ecx);
    // LoadGame closes the live ordinary save on its success path. The
    // unconditional cleanup later sees the same File with both streams null.
    // Keep the exact early-close result until the existing success anchor.
    if (caller == 0x1a7664 && !stream.stdio && !stream.gzip &&
        pending.kind == kind && pending.frame == context.ebp && pending.file == context.ecx)
        return;
    pending = PendingClose{kind, context.ebp, context.ecx, stream.gzip, {}, {}, false, {}};
    pending.opened_file = revision(stream, writer);
}

void after_plain_close(safetyhook::Context& context) noexcept {
    if (pending.opened_file && !pending.gzip && pending.file == context.edi && pending.frame == context.ebp)
        pending.closed = context.eax == 0;
}

void after_gzip_flush(safetyhook::Context& context) noexcept {
    if (!pending.opened_file || !pending.gzip || pending.gzip != context.esi ||
        pending.file != context.edi || pending.frame != context.ebp || context.eax != 0) return;
    PreserveThreadState preserve;
    mods::ArtifactGzipTrailer trailer{};
    if (copy_native(pending.gzip + 0x4c, &trailer.crc32, sizeof(trailer.crc32)) &&
        copy_native(pending.gzip + 0x08, &trailer.uncompressed_bytes, sizeof(trailer.uncompressed_bytes)))
        pending.trailer = trailer;
}

std::optional<std::wstring> native_path_at(std::uintptr_t native_string, std::uintptr_t argument_address = 0) {
    NativeString string{};
    if (!copy_native(native_string, &string, sizeof(string)) || !string.data ||
        !string.length || string.length > 32767) return std::nullopt;
    auto text = string.data;
    if (!(string.flags & 1) && !copy_native(string.data, &text, sizeof(text))) return std::nullopt;
    const auto displacement = static_cast<std::uintptr_t>(string.offset) * sizeof(wchar_t);
    if (!text || text > (std::numeric_limits<std::uintptr_t>::max)() - displacement) return std::nullopt;
    text += displacement;
    if (argument_address) {
        std::uintptr_t argument{};
        if (!copy_native(argument_address, &argument, sizeof(argument)) || argument != text) return std::nullopt;
    }

    std::wstring path(static_cast<std::size_t>(string.length) + 1, L'\0');
    if (!copy_native(text, path.data(), path.size() * sizeof(wchar_t)) || path.back() != L'\0') return std::nullopt;
    path.pop_back();
    if (path.find(L'\0') != path.npos) return std::nullopt;
    return path;
}

void after_gzip_close(safetyhook::Context& context) noexcept {
    if (!pending.opened_file || pending.gzip != context.esi || pending.frame != context.ebp) return;
    pending.closed = context.eax == 0 &&
        (pending.kind == RF_MOD_SAVE_READER_FINISHED || pending.trailer.has_value());
    if (!pending.closed || pending.kind != RF_MOD_REPLAY_PROMOTED ||
        !wants_replay_artifact || !wants_replay_artifact(pending.file))
        return;

    PreserveThreadState preserve;
    try {
        const auto temporary_path = native_path_at(pending.file + 8);
        if (!temporary_path) return;
        const Handle closed(CreateFileW(temporary_path->c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        const auto revision = mods::artifact_revision(closed.get());
        if (revision && pending.opened_file->same_file(*revision))
            pending.closed_digest = file_handle_sha256(closed.get());
    } catch (...) {
        pending.closed_digest.clear();
    }
}

PendingClose take_close(RoNFixesModEventKind kind, std::uintptr_t frame, std::uintptr_t file) noexcept {
    if (pending.kind != kind || pending.frame != frame || (file && pending.file != file)) return {};
    return std::exchange(pending, {});
}

void observe(RoNFixesModEventKind kind, std::uintptr_t native_string,
             std::uintptr_t native_argument_address = 0, const PendingClose& completion = {}) noexcept {
    PreserveThreadState preserve;
    try {
        const auto name = native_path_at(native_string, native_argument_address);
        if (!name) return;
        const auto* opened_file = completion.closed && completion.opened_file ? &*completion.opened_file : nullptr;
        mods::observe_artifact(kind, *name, opened_file, completion.trailer);
        if (kind == RF_MOD_REPLAY_PROMOTED && completion.file && replay_artifact_finished) {
            const mods::ReplayArtifactCompletion replay{completion.file, name->c_str(), opened_file,
                completion.trailer ? &*completion.trailer : nullptr, completion.closed_digest.c_str()};
            replay_artifact_finished(&replay);
        }
    } catch (...) {
        // Observation cannot change a native save, load or replay operation.
    }
}

template<RoNFixesModEventKind Kind, std::uint32_t NameOffset>
void observe_closed_save(safetyhook::Context& context) noexcept {
    // At all four sites ESI is the eventual native result. On the deferred
    // multiplayer overwrite branch the File name stays empty, so no event
    // is published until the later save invocation actually opens a file.
    const auto name = context.ebp - NameOffset;
    const auto completion = take_close(Kind, context.ebp, name - 8);
    if (!context.esi) observe(Kind, name, 0, completion);
}

void observe_replay_rename(safetyhook::Context& context) noexcept {
    // _wrename is cdecl, so its successful return is in EAX and its
    // destination argument is still at ESP+4 before caller cleanup.
    const auto completion = take_close(RF_MOD_REPLAY_PROMOTED, context.ebp, context.ebp - 0x5c);
    if (!context.eax)
        observe(RF_MOD_REPLAY_PROMOTED, context.ebx, context.esp + sizeof(std::uintptr_t), completion);
}

void observe_replay_header(safetyhook::Context& context) noexcept {
    // EDI still points to this RecordGame; its File begins at +0x40.
    PreserveThreadState preserve;
    PendingClose live;
    if (crt.base && mods::artifact_outbox_enabled()) live.opened_file = revision(streams(context.edi + 0x40), false);
    live.closed = live.opened_file.has_value();
    observe(RF_MOD_REPLAY_HEADER_ACCEPTED, context.edi + 0x48, 0, live);
}

}

void bind_replay_artifact(mods::WantsReplayArtifact wants, mods::ReplayArtifactFinished finished) noexcept {
    wants_replay_artifact = finished ? wants : nullptr;
    replay_artifact_finished = wants ? finished : nullptr;
}

std::vector<HookRequest> artifact_hooks(const BuildIdentity& identity, bool replay_only) {
    if (!is_ee2024(identity)) throw std::runtime_error("Unsupported save and replay observation build");
    if (!bind_game_crt(identity) && mods::artifact_outbox_enabled())
        runtime_event("MODARTIFACT native stream identity unavailable");
    // All spans contain only complete instructions and no image-base
    // relocations. HookManager validates the guarded bytes before activation.
    std::vector<HookRequest> requests{
        {"artifact_file_before_close", 0x62dc70, {0x56,0x57,0x8b,0xf9,0x8b,0x47,0x04}, HookKind::mid_hook,
            reinterpret_cast<void*>(before_file_close)},
        {"artifact_file_close_result", 0x62dc82, {0x83,0xc4,0x04,0xc7,0x47,0x04,0x00,0x00,0x00,0x00},
            HookKind::mid_hook, reinterpret_cast<void*>(after_plain_close)},
        {"artifact_gzip_flush_result", 0x62dca4, {0x85,0xc0,0x75,0x16,0x8b,0x56,0x4c}, HookKind::mid_hook,
            reinterpret_cast<void*>(after_gzip_flush)},
        {"artifact_gzip_close_result", 0x1090e4, {0x83,0xc4,0x04,0x85,0xc0}, HookKind::mid_hook,
            reinterpret_cast<void*>(after_gzip_close)},
        {"replay_promoted", 0x552d2a, {0x83,0xc4,0x08,0x8b,0xcb}, HookKind::mid_hook,
            reinterpret_cast<void*>(observe_replay_rename)},
    };
    if (replay_only) return requests;
    requests.insert(requests.end(), {
        {"save_writer_finished", 0x1a8627, {0xc6,0x45,0xfc,0x00,0x8d,0x4d,0x9c}, HookKind::mid_hook,
            reinterpret_cast<void*>(observe_closed_save<RF_MOD_SAVE_WRITER_FINISHED, 0x64>)},
        {"ctw_save_writer_finished", 0x3a79b9, {0xc6,0x45,0xfc,0x01,0x8d,0x4d,0x98}, HookKind::mid_hook,
            reinterpret_cast<void*>(observe_closed_save<RF_MOD_SAVE_WRITER_FINISHED, 0x68>)},
        {"save_reader_finished", 0x1a767f, {0xc7,0x45,0xfc,0xff,0xff,0xff,0xff}, HookKind::mid_hook,
            reinterpret_cast<void*>(observe_closed_save<RF_MOD_SAVE_READER_FINISHED, 0x60>)},
        {"ctw_save_reader_finished", 0x3a7cba, {0xc7,0x45,0xfc,0xff,0xff,0xff,0xff}, HookKind::mid_hook,
            reinterpret_cast<void*>(observe_closed_save<RF_MOD_SAVE_READER_FINISHED, 0x54>)},
        {"replay_header_accepted", 0x55378a, {0x5f,0x5e,0xb8,0x01,0x00,0x00,0x00}, HookKind::mid_hook,
            reinterpret_cast<void*>(observe_replay_header)},
    });
    return requests;
}

}
