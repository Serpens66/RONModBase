#include "replay_playback.hpp"

#include "selection_call.hpp"
#include "replay_selection.hpp"
#include "random_ranges.hpp"
#include "replay_header.hpp"
#include "fixes/multiplayer_fingerprint/native_lobby.hpp"
#include "mods/game_language.hpp"
#include "hooks/preserve_thread_state.hpp"
#include <algorithm>
#include <format>
#include <iterator>
#include <chrono>
#include <future>

#include <memory>
#include <limits>
#include <stdexcept>
#include <utility>
#include <objbase.h>

namespace rf::replay_playback {
namespace {

constexpr unsigned read_call_rva = 0x186edb;
constexpr unsigned read_header_rva = 0x553710;
constexpr unsigned open_call_rva = 0x62de76;
constexpr unsigned gzip_open_rva = 0x108b00;
constexpr unsigned eof_close_rva = 0x552f13;
constexpr unsigned replay_close_rva = 0x5539c1;
constexpr unsigned file_close_rva = 0x62dc70;
constexpr unsigned file_open_rva = 0x62dcd0;
constexpr unsigned file_read_rva = 0x62d060;
constexpr unsigned metadata_open_rva = 0x55316c;
constexpr unsigned metadata_close_rva = 0x5531ce;
constexpr unsigned network_header_call_rva = 0x53eee1;
constexpr unsigned network_check_call_rva = 0x184725;
constexpr unsigned network_check_rva = 0x543220;
constexpr unsigned prefs2_get_rva = 0x62b0d0;
constexpr unsigned internal_strings_slot_rva = 0x806378;
constexpr unsigned playback_preference_offset = 0x2e7c;
constexpr unsigned empty_string_rva = 0xab437c;
constexpr unsigned string_close_rva = 0x61cf40;
constexpr unsigned string_assign_rva = 0x61eeb0;
constexpr unsigned current_replay_name_offset = 0x2c;
constexpr unsigned resolve_name_rva = 0x61d690;
constexpr unsigned network_select_call_rva = 0x5432b2;
constexpr unsigned network_select_rva = 0x53ee70;
constexpr unsigned network_ui_rva = 0x5432bc;
constexpr unsigned network_cleanup_rva = 0x5432e5;
constexpr unsigned run_resume_rva = 0x184731;
constexpr unsigned run_abort_rva = 0x184df8;
constexpr unsigned game_slot_rva = 0x8061ec;
constexpr unsigned network_playback_flag_rva = 0xaa51c4;
constexpr unsigned frame_check_rva = 0x552e10;
constexpr unsigned frame_resume_rva = 0x552e1b;
constexpr unsigned record_wait_rva = 0x552e38;
constexpr unsigned record_success_rva = 0x552ef9;
constexpr unsigned record_epilogue_rva = 0x552efe;
constexpr unsigned record_eof_rva = 0x552f07;
constexpr unsigned record_bytes_rva = 0xae12e4;
constexpr unsigned cloud_read_rva = 0x63a650;
constexpr unsigned cloud_seek_rva = 0x63a560;
constexpr unsigned cloud_tell_rva = 0x63a5a0;
constexpr std::uintptr_t file_offset = 0x40;
constexpr unsigned game_seed_offset = 0x10;
constexpr unsigned game_setup_script_offset = 0x500;
constexpr unsigned scenario_script_flags_rva = 0x8c21b0;
constexpr unsigned game_setup_path_offset = 0x514;
constexpr unsigned game_setup_directory_offset = 0x528;
constexpr unsigned game_save_name_offset = 0x53c;
constexpr unsigned setup_script_decision_rva = 0x1ad7ba;
constexpr unsigned setup_script_compile_call_rva = 0x1ad83a;
constexpr unsigned script_compile_rva = 0x5bf160;
constexpr unsigned setup_script_cache_decision_rva = 0x5bf2d3;
constexpr unsigned script_file_table_rva = 0x88cbb0;
constexpr unsigned setup_script_flag = 0x80;
constexpr unsigned package_seat_offset = 4;
constexpr unsigned package_size_offset = 0x10;
constexpr unsigned package_data_offset = package_size_offset + sizeof(std::uint16_t);
constexpr int package_capacity = command_framing::packet_capacity;
constexpr int malformed = std::numeric_limits<int>::min();
constexpr char feature[] = "replay_archive";

std::uintptr_t image;
std::uintptr_t gzip_open_address;
std::uintptr_t game_slot;
std::uintptr_t get_preference;
std::uintptr_t network_ui;
std::uintptr_t network_cleanup;
std::uintptr_t run_resume;
std::uintptr_t run_abort;
std::uintptr_t frame_resume;
std::uintptr_t record_wait;
std::uintptr_t record_epilogue;
std::uintptr_t record_eof;
std::uintptr_t record_bytes;
CurrentSession current_session;
NetworkAgreement network_agreed;
bool gameplay_input_observation_enabled;
bool setup_script_restore_enabled;
bool bhs_restore_enabled;
PackageEnvironment package_environment;
std::vector<host_commands::Registration> registrations;
multiplayer_fingerprint::ConsumeReplayLobby consume_network_start;

using multiplayer_fingerprint::ReplayOffer;

struct NativeString {
    std::uintptr_t data{};
    std::uint16_t constant_length{};
    std::uint16_t offset{};
    std::uint16_t length{};
    std::uint8_t flags{};
    std::uint8_t module{};
    std::uint32_t hash{};
    std::uint32_t insensitive_hash{};
};
static_assert(sizeof(NativeString) == 20);

struct GameString {
    NativeString value;
    ~GameString() {
        using Close = void (__thiscall *)(NativeString*);
        reinterpret_cast<Close>(image + string_close_rva)(&value);
    }
};

std::wstring_view string_view(const NativeString& name) noexcept {
    if (!name.data || !name.length) return {};
    const auto text = name.flags & 1 ? reinterpret_cast<const wchar_t*>(name.data)
                                     : *reinterpret_cast<const wchar_t* const*>(name.data);
    return text ? std::wstring_view(text + name.offset, name.length) : std::wstring_view{};
}

__declspec(naked) void __cdecl read_preference(NativeString*, const NativeString*, const NativeString*) {
    __asm {
        mov ecx, [esp + 4]
        mov edx, [esp + 8]
        mov eax, [esp + 12]
        push 0
        push 0
        push eax
        call dword ptr [get_preference]
        add esp, 12
        ret
    }
}

std::filesystem::path configured_network_replay() {
    const auto table = *reinterpret_cast<const std::uintptr_t*>(image + internal_strings_slot_rva);
    if (!table) throw std::runtime_error("Replay preference table is unavailable");
    const auto keys = *reinterpret_cast<const std::uintptr_t*>(table + 0x10);
    if (!keys) throw std::runtime_error("Replay preference name is unavailable");

    GameString requested;
    const auto key = reinterpret_cast<const NativeString*>(keys + playback_preference_offset);
    const auto fallback = reinterpret_cast<const NativeString*>(image + empty_string_rva);
    // Prefs::get reads the same per-profile preference as the native start.
    // Passing zero suppresses its write-back of the value during a lobby poll.
    read_preference(&requested.value, key, fallback);
    if (!requested.value.length) return {};

    GameString resolved;
    using Resolve = NativeString* (__thiscall *)(const NativeString*, NativeString*, int, const char*, int);
    reinterpret_cast<Resolve>(image + resolve_name_rva)(&requested.value, &resolved.value, 0, "file.cpp", 0xb7);
    const auto name = string_view(resolved.value);
    if (name.empty() || name.find(L'\0') != name.npos)
        throw std::runtime_error("Replay preference did not resolve to a file");
    return std::filesystem::absolute(name).lexically_normal();
}

bool archive_extension(const std::filesystem::path& path) {
    return CompareStringOrdinal(path.extension().c_str(), -1, L".ronreplay", -1, TRUE) == CSTR_EQUAL;
}

struct OfferKey {
    std::filesystem::path path;
    mods::ArtifactFileRevision revision;
    std::string executable;
    std::string simulation;
    bool operator==(const OfferKey&) const = default;
};

struct CheckedOffer {
    OfferKey key;
    ReplayOffer policy{ReplayOffer::refused};
    std::string manifest;
    command_framing::PacketFormat format{};
};

thread_local std::optional<CheckedOffer> cached_offer;
thread_local std::future<CheckedOffer> checking_offer;
thread_local bool expects_archive;
thread_local bool opened_network_archive;

CheckedOffer inspect_offer(OfferKey key, std::vector<host_commands::Registration> installed) {
    CheckedOffer result{std::move(key), ReplayOffer::refused, {}};
    const auto& file = result.key;
    auto playback = replay_archive::admit(file.path, {file.executable, file.simulation}, installed);
    if (mods::artifact_revision(file.path) != file.revision) return result;
    if (playback) {
        result.manifest = playback->manifest_sha256();
        result.format = playback->packet_format();
        result.policy = ReplayOffer::verified;
    } else if (playback.error() == replay_archive::Rejection::not_archive && !archive_extension(file.path)) {
        result.policy = ReplayOffer::ordinary;
    }
    return result;
}

bool accepts_network_padding(command_framing::PacketFormat format) noexcept {
    using enum command_framing::Padding;
    const auto live = random_ranges::network_padding(image);
    return command_framing::is_network_padding(live) && (format.padding == none || format.padding == live);
}

ReplayOffer __stdcall offer_network_replay(const char* simulation, char* manifest) noexcept {
    expects_archive = false;
    if (!simulation || !manifest || !current_session) return ReplayOffer::refused;
    try {
        const auto path = configured_network_replay();
        if (path.empty()) {
            cached_offer.reset();
            return ReplayOffer::ordinary;
        }
        const auto revision = mods::artifact_revision(path);
        if (!revision) return ReplayOffer::refused;

        OfferKey request{path, *revision, std::string(current_session().executable_sha256), simulation};
        if (checking_offer.valid() && checking_offer.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            cached_offer = checking_offer.get();
        if (cached_offer && cached_offer->key == request) {
            if (cached_offer->policy == ReplayOffer::verified) {
                if (!accepts_network_padding(cached_offer->format)) return ReplayOffer::refused;
                expects_archive = true;
                std::memcpy(manifest, cached_offer->manifest.data(), cached_offer->manifest.size());
            }
            return cached_offer->policy;
        }
        if (!checking_offer.valid())
            checking_offer = std::async(std::launch::async, inspect_offer, std::move(request), registrations);
        return ReplayOffer::pending;
    } catch (const std::exception&) {
        return ReplayOffer::refused;
    }
}

struct SoloEvidence {
    replay_header::Selection selection;
    std::string simulation;
    std::string selected_packages;
};

struct PinnedSetupScript {
    std::wstring name;
    std::filesystem::path path;
    std::filesystem::path compiler_path;
    Handle file;
};

struct SetupScriptTrace {
    const char* status{"not checked"};
    DWORD open_error{};
};

struct SetupCompileTrace {
    const char* status{"native compiler arguments refused"};
    int reload{};
    DWORD file_error{};
    bool compiler_called{};
    bool cache_gate_seen{};
    std::string paths;
};

bool same_text(std::wstring_view first, std::wstring_view second) noexcept {
    return first.size() == second.size() && (first.empty() ||
        CompareStringOrdinal(first.data(), static_cast<int>(first.size()), second.data(),
                             static_cast<int>(second.size()), TRUE) == CSTR_EQUAL);
}

constexpr std::uint32_t max_setup_script_size = 16 * 1024 * 1024;
constexpr wchar_t setup_script_directory[] = L"scenario\\scripts";

std::filesystem::path builtin_setup_script_path(std::wstring_view name) {
    // EE 2024's native built-in script list stores the basename in the replay header.
    if (same_text(name, L"no_nukes")) return LR"(scenario\scripts\No_Nukes\no_nukes.bhs)";
    if (same_text(name, L"auto_pause")) return LR"(scenario\scripts\Auto_Pause\auto_pause.bhs)";
    return {};
}

std::optional<PinnedSetupScript> pin_setup_script(const replay_header::Selection& selection,
    const replay_header::WorldStart& start, const std::filesystem::path& root,
    const replay_archive::ObservedInput& expected, SetupScriptTrace& trace, std::filesystem::path compiler_path = {}) {
    const auto& name = selection.scenario_script;
    trace.status = "header constraints refused";
    if (start.starts_from_save || start.alternate_start || selection.scenario.id ||
        !selection.scenario.directory.empty() || !selection.scenario_path.empty() || name.empty() ||
        name.size() > 200 || name.find_first_of(L"\\/:*?\"<>|") != name.npos || name.back() == L'.' ||
        name.back() == L' ' || !expected.size || expected.size > max_setup_script_size)
        return std::nullopt;

    if (compiler_path.empty()) {
        auto file_name = std::filesystem::path(name);
        if (!same_text(file_name.extension().native(), L".bhs")) file_name += L".bhs";
        compiler_path = std::filesystem::path(setup_script_directory) / file_name;
    }
    std::error_code error;
    auto path = std::filesystem::absolute(root / compiler_path, error);
    trace.status = "setup root path unavailable";
    if (error) return std::nullopt;
    path = path.lexically_normal();
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file) {
        trace = {"setup file open failed", GetLastError()};
        return std::nullopt;
    }
    BY_HANDLE_FILE_INFORMATION info{};
    trace.status = "setup file type refused";
    if (GetFileType(file.get()) != FILE_TYPE_DISK || !GetFileInformationByHandle(file.get(), &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return std::nullopt;
    trace.status = "setup file size differs";
    if (info.nFileSizeHigh || info.nFileSizeLow != expected.size) return std::nullopt;
    trace.status = "setup file hash differs";
    if (file_handle_sha256(file.get()) != expected.sha256) return std::nullopt;
    trace.status = "setup file pinned";
    return PinnedSetupScript{name, std::move(path), std::move(compiler_path), std::move(file)};
}

class StagedFile {
    std::filesystem::path directory_;
    std::filesystem::path path_;
    std::filesystem::path prefix_path_;
    Handle pinned_;
    bool network_;
    bool metadata_only_{};
    command_framing::PacketFormat format_{};
    std::vector<host_commands::Schema> schemas_;
    std::optional<SoloEvidence> expected_solo_;
    std::optional<object_capacity::Layout> object_layout_;
    std::uintptr_t bound_game_{};
    std::shared_ptr<const replay_archive::BhsBundle> bhs_bundle_;
    bool bhs_ready_{};
    std::optional<map_size_profiles::ReplayStart> map_start_;
    std::optional<map_size_profiles::LiveStart> applied_start_;
    std::vector<replay_archive::ObservedInput> required_inputs_;
    std::size_t next_input_{};
    std::uint32_t packet_count_{};
    bool input_failed_{};
    bool header_named_setup_script_{};
    SetupScriptTrace setup_trace_;
    std::optional<PinnedSetupScript> setup_script_;
    std::uint32_t* owned_setup_script_flags_{};

    void report_initial_bhs(const replay_archive::ObservedInput& expected,
                            const std::uint8_t* bytes, std::uint32_t count,
                            std::string_view digest = {}) const {
        if (network_ || next_input_ || packet_count_ || expected.source != RF_MOD_BHS_READ || !bound_game_ ||
            *reinterpret_cast<const std::uintptr_t*>(game_slot) != bound_game_) return;
        constexpr unsigned maximum_diagnostic_hash_bytes = 16 * 1024 * 1024;
        const auto calculated = digest.empty() && bytes && count && count <= maximum_diagnostic_hash_bytes
            ? sha256({bytes, count}) : std::string{};
        const auto read_digest = calculated.empty() ? digest : std::string_view(calculated);
        const auto script = reinterpret_cast<const NativeString*>(bound_game_ + game_setup_script_offset);
        const auto flags = *reinterpret_cast<const std::uint32_t*>(image + scenario_script_flags_rva);
        runtime_event(std::format("REPLAY initial BHS: header named setup script {}, live name length {}, "
                                  "native load flags 0x{:08x}, expected sha256 {}, actual sha256 {}, "
                                  "setup status: {}, setup open error {}",
                                  header_named_setup_script_, script->length, flags, expected.sha256,
                                  read_digest.empty() ? std::string_view("unavailable") : read_digest,
                                  setup_trace_.status, setup_trace_.open_error));
    }

public:
    explicit StagedFile(bool network) : network_(network) {
        GUID nonce{};
        std::array<wchar_t, 40> id{};
        if (CoCreateGuid(&nonce) != S_OK || !StringFromGUID2(nonce, id.data(), static_cast<int>(id.size())))
            throw std::runtime_error("Cannot create a replay staging name");
        directory_ = std::filesystem::temp_directory_path() / (std::wstring(L"RONModBase-replay-") + id.data());
        path_ = directory_ / L"playback.rcx";
        prefix_path_ = directory_ / L"metadata.rcx";
        if (!std::filesystem::create_directory(directory_))
            throw std::runtime_error("Cannot create a private replay directory");
    }
    ~StagedFile() {
        release_setup_script_flags();
        pinned_ = {};
        std::error_code error;
        std::filesystem::remove(path_, error);
        std::filesystem::remove(prefix_path_, error);
        std::filesystem::remove(directory_, error);
    }
    void pin(const replay_archive::Playback& playback) {
        format_ = playback.packet_format();
        object_layout_ = playback.object_layout();
        const auto schemas = playback.required_schemas();
        schemas_.assign(schemas.begin(), schemas.end());
        const auto inputs = playback.required_inputs();
        required_inputs_.assign(inputs.begin(), inputs.end());
        pinned_ = playback.stage(path_);
    }
    void stage_metadata(std::span<const std::uint8_t> bytes) {
        if (bytes.empty()) throw std::runtime_error("Missing native replay metadata");
        const auto expected = sha256(bytes);
        {
            Handle output(CreateFileW(prefix_path_.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                      FILE_ATTRIBUTE_NORMAL, nullptr));
            DWORD written{};
            if (!output || !WriteFile(output.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) ||
                written != bytes.size())
                throw std::runtime_error("Cannot stage native replay metadata");
        }
        Handle prefix(CreateFileW(prefix_path_.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!prefix || file_handle_sha256(prefix.get()) != expected)
            throw std::runtime_error("Staged replay metadata changed");
        // The native metadata reader gets only the decoded GameInfo prefix.
        // Keep it locked independently of the temporary full replay stream.
        pinned_ = std::move(prefix);
        std::error_code error;
        std::filesystem::remove(path_, error);
        metadata_only_ = true;
    }
    std::optional<std::size_t> prepare(std::span<std::uint8_t> buffer, std::size_t size) const noexcept {
        if (!network_) {
            if (command_framing::validate_packet(buffer.first(size), format_, registrations, schemas_)) return size;
            return std::nullopt;
        }
        const auto game = *reinterpret_cast<const std::uintptr_t*>(game_slot);
        if (!game) return std::nullopt;
        std::uint32_t seed;
        std::memcpy(&seed, reinterpret_cast<const void*>(game + game_seed_offset), sizeof(seed));
        return command_framing::prepare_network_send(buffer, size, format_, random_ranges::network_padding(image), seed,
                                                     registrations, schemas_);
    }
    void observe_input(RoNFixesModFileSource source, const std::uint8_t* bytes, std::uint32_t count) noexcept {
        if (required_inputs_.empty() || input_failed_) return;
        try {
            if (!bytes || next_input_ == required_inputs_.size()) {
                if (!bytes && next_input_ < required_inputs_.size())
                    report_initial_bhs(required_inputs_[next_input_], nullptr, 0);
                runtime_event(std::format("REPLAY {} gameplay read after packet {} (source {}, {} bytes)",
                                          bytes ? "unexpected" : "incomplete", packet_count_,
                                          static_cast<unsigned>(source), count));
            } else {
                const auto& expected = required_inputs_[next_input_];
                const auto digest = expected.source == source && expected.size == count &&
                    expected.after_packets == packet_count_ ? sha256({bytes, count}) : std::string{};
                if (!digest.empty() && expected.sha256 == digest) {
                    ++next_input_;
                    return;
                }
                report_initial_bhs(expected, bytes, count, digest);
                runtime_event(std::format("REPLAY gameplay read {} differed: got source {}, {} bytes, after packet {}; "
                                          "expected source {}, {} bytes, after packet {}",
                                          next_input_, static_cast<unsigned>(source), count, packet_count_,
                                          static_cast<unsigned>(expected.source), expected.size, expected.after_packets));
            }
        } catch (const std::exception&) {
        }
        input_failed_ = true;
    }
    bool ready_for_packet() const noexcept {
        return (!bhs_bundle_ || bhs_ready_) && !input_failed_ &&
            (next_input_ == required_inputs_.size() || required_inputs_[next_input_].after_packets > packet_count_);
    }
    void report_missing_input() const noexcept {
        if (bhs_bundle_ && !bhs_ready_) runtime_event("REPLAY original BHS scripts could not start");
        if (input_failed_ || next_input_ == required_inputs_.size()) return;
        const auto& expected = required_inputs_[next_input_];
        try {
            report_initial_bhs(expected, nullptr, 0);
            runtime_event(std::format("REPLAY missing gameplay read {} at packet boundary {}: "
                                      "expected source {}, {} bytes, after packet {}",
                                      next_input_, packet_count_, static_cast<unsigned>(expected.source),
                                      expected.size, expected.after_packets));
        } catch (const std::exception&) {
        }
    }
    SetupScriptTrace& setup_trace() noexcept { return setup_trace_; }
    void admit_setup_script(PinnedSetupScript script) { setup_script_ = std::move(script); }
    void begin_setup_script(std::uintptr_t game) noexcept {
        if (!setup_script_) return;
        if (owned_setup_script_flags_ || next_input_ || input_failed_) return;
        setup_trace_.status = "native game binding differs";
        if (!game || game != bound_game_) return;
        // Setup::build_game's first argument controls the splash screen.
        // Game::run distinguishes a saved start by the native save name.
        setup_trace_.status = "live replay has a save name";
        const auto* save = reinterpret_cast<const NativeString*>(game + game_save_name_offset);
        if (save->length) return;
        setup_trace_.status = "native playback mode refused";
        if (!(*reinterpret_cast<const std::uint8_t*>(game + 0x820) & 0x10) ||
            (*reinterpret_cast<const std::uint8_t*>(game + 0x822) & 2)) return;
        const auto* name = reinterpret_cast<const NativeString*>(game + game_setup_script_offset);
        const auto* path = reinterpret_cast<const NativeString*>(game + game_setup_path_offset);
        const auto* directory = reinterpret_cast<const NativeString*>(game + game_setup_directory_offset);
        setup_trace_.status = "live scenario path or directory is set";
        if (path->length || directory->length) return;
        setup_trace_.status = name->length ? "live setup name differs" : "live setup name is empty";
        if (!same_text(string_view(*name), setup_script_->name)) return;
        auto& flags = *reinterpret_cast<std::uint32_t*>(image + scenario_script_flags_rva);
        setup_trace_.status = "native setup flags already set";
        if (flags) return;
        owned_setup_script_flags_ = &flags;
        flags = setup_script_flag;
        setup_trace_.status = "native setup activated";
    }
    bool owns_setup_script_start() const noexcept { return owned_setup_script_flags_ && setup_script_; }
    NativeString* setup_compile_name(NativeString* native, NativeString& restored, SetupCompileTrace& trace) const {
        const auto text = string_view(*native);
        const auto file = setup_script_->path.filename();
        if (text.empty() || text.front() != L'\\' || !same_text(text.substr(1), file.native())) return native;

        // The fresh replay header has no live scenario_dir. Restore the search category for its exact pinned basename.
        trace.status = "could not restore the relative setup script path";
        const auto& relative = setup_script_->compiler_path;
        using AssignWide = NativeString* (__thiscall *)(NativeString*, const wchar_t*);
        reinterpret_cast<AssignWide>(image + wide_string_assign_rva)(&restored, relative.c_str());
        return same_text(string_view(restored), relative.native()) ? &restored : nullptr;
    }
    bool matches_resolved_setup_script(const NativeString& native, SetupCompileTrace& trace) const {
        const auto resolved = string_view(native);
        trace.status = "native resolver returned an empty path";
        if (resolved.empty()) return false;
        std::error_code error;
        trace.status = "native path could not be made absolute";
        const auto path = std::filesystem::absolute(std::filesystem::path(resolved), error).lexically_normal();
        if (error) {
            trace.file_error = static_cast<DWORD>(error.value());
            return false;
        }
        if (!same_text(path.native(), setup_script_->path.native())) {
            trace.status = "native path differs from the pinned path";
            try {
                trace.paths = std::format(", resolved {:?}, pinned {:?}", utf8(path.native()),
                                          utf8(setup_script_->path.native()));
            } catch (const std::exception&) {
            }
            return false;
        }
        Handle current(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        BY_HANDLE_FILE_INFORMATION pinned{}, now{};
        if (!current) {
            trace.status = "native path could not be opened";
            trace.file_error = GetLastError();
            return false;
        }
        if (!GetFileInformationByHandle(setup_script_->file.get(), &pinned) ||
            !GetFileInformationByHandle(current.get(), &now)) {
            trace.status = "setup file identity unavailable";
            trace.file_error = GetLastError();
            return false;
        }
        trace.status = "setup file identity differs or is a reparse point";
        return !(now.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
            pinned.dwVolumeSerialNumber == now.dwVolumeSerialNumber &&
            pinned.nFileIndexHigh == now.nFileIndexHigh && pinned.nFileIndexLow == now.nFileIndexLow;
    }
    bool finish_setup_script(int result, const SetupCompileTrace& trace) noexcept {
        if (result || input_failed_ || !next_input_) {
            const auto prior_input_failed = input_failed_;
            input_failed_ = true;
            release_setup_script_flags();
            setup_script_.reset();
            try {
                const auto* status = result ? trace.status : prior_input_failed ?
                    "gameplay read rejected during setup compilation" : "compiler produced no verified setup BHS read";
                runtime_event(std::format("REPLAY could not verify the native setup script before running it: {} "
                                          "(reload {}, file error {}, compiler called {}, compiler return {}, "
                                          "cache gate {}, matched reads {}, read rejected {}{})",
                                          status, trace.reload, trace.file_error, trace.compiler_called, result,
                                          trace.cache_gate_seen, next_input_, prior_input_failed, trace.paths));
            } catch (const std::exception&) {
                runtime_event("REPLAY could not verify the native setup script before running it");
            }
            return false;
        }
        // Keep the flag through the replay. The first read now has its own verified evidence.
        setup_script_.reset();
        setup_trace_.status = "native setup verified";
        return true;
    }
    void release_setup_script_flags() noexcept {
        if (owned_setup_script_flags_ && *owned_setup_script_flags_ == setup_script_flag)
            *owned_setup_script_flags_ = 0;
        owned_setup_script_flags_ = nullptr;
    }
    void admit_map_start(map_size_profiles::ReplayStart start) noexcept { map_start_ = start; }
    void admit_bhs(const replay_archive::BhsBundle& bundle) {
        bhs_bundle_ = std::make_shared<const replay_archive::BhsBundle>(bundle);
    }
    std::shared_ptr<const replay_archive::BhsBundle> bhs_bundle(std::uintptr_t game) const noexcept {
        return game == bound_game_ ? bhs_bundle_ : nullptr;
    }
    void confirm_bhs_start(std::uintptr_t game) noexcept {
        if (game == bound_game_ && bhs_bundle_) bhs_ready_ = true;
    }
    bool has_setup_script() const noexcept { return setup_script_.has_value(); }
    bool bind_game(std::uintptr_t game) noexcept {
        if ((object_layout_ || map_start_ || bhs_bundle_) && !game) return false;
        if (bhs_bundle_ && reinterpret_cast<const NativeString*>(game + game_save_name_offset)->length)
            return false;
        if (map_start_) {
            const auto* fields = reinterpret_cast<const std::uint8_t*>(game);
            if (fields[0x25] != map_start_->start.style || fields[0x26] != map_start_->start.slot ||
                ((fields[0x821] & 2) != 0) != map_start_->half_world || (fields[0x822] & 2) != 0) return false;
        }
        bound_game_ = game;
        return true;
    }
    std::optional<object_capacity::Layout> object_layout(std::uintptr_t game) const noexcept {
        return game && game == bound_game_ ? object_layout_ : std::nullopt;
    }
    std::optional<map_size_profiles::ReplayStart> map_start(std::uintptr_t game) const noexcept {
        return game && game == bound_game_ ? map_start_ : std::nullopt;
    }
    bool matches_world_layout() const noexcept {
        const auto* owner = object_capacity::FreshInitialization::for_image(image);
        if (!owner) return !object_layout_;
        if (*reinterpret_cast<const std::uintptr_t*>(game_slot) != bound_game_) return false;
        const auto live = owner->live_layout(reinterpret_cast<const void*>(bound_game_));
        return live && (!object_layout_ || live == object_layout_);
    }
    bool matches_map_start() noexcept {
        if (!map_start_) return true;
        const auto live = map_size_profiles::Dispatch::observe_recording(image, reinterpret_cast<const void*>(bound_game_));
        if (!live.consistent || !live.applied || live.applied->start != map_start_->start ||
            live.applied->half_world != map_start_->half_world || (applied_start_ && applied_start_ != live.applied))
            return false;
        applied_start_ = live.applied;
        return true;
    }
    void accept_packet() noexcept { ++packet_count_; }
    bool consumed_all_inputs() const noexcept { return !input_failed_ && next_input_ == required_inputs_.size(); }
    const wchar_t* name() const noexcept { return metadata_only_ ? prefix_path_.c_str() : path_.c_str(); }
    std::span<const host_commands::Schema> schemas() const noexcept { return schemas_; }
    void expect_solo(SoloEvidence expected) {
        header_named_setup_script_ = !expected.selection.scenario_script.empty() && expected.selection.scenario_path.empty();
        expected_solo_ = std::move(expected);
    }
    bool confirm_loaded_solo() noexcept {
        if (!expected_solo_) return true;
        try {
            const auto& expected = *expected_solo_;
            if (current_gameplay_fingerprint(image, package_environment) != expected.simulation ||
                selected_packages_fingerprint(image, package_environment, expected.selection,
                                              !expected.selected_packages.empty()) != expected.selected_packages)
                return false;
            expected_solo_.reset();
            return true;
        } catch (const std::exception&) {
            return false;
        }
    }
};

// Only the tracked replay File is admitted here. Unrelated File::open calls
// use the native function with all original arguments.
thread_local std::uintptr_t opening_file;
thread_local std::uintptr_t playing_file;
thread_local std::unique_ptr<StagedFile> staged;
thread_local bool opening_network;
thread_local bool opening_metadata;
thread_local std::uintptr_t metadata_file;
thread_local std::unique_ptr<StagedFile> metadata_stage;
thread_local bool network_header_ok;
thread_local bool network_request_refused;

void restore_setup_script_at_native_gate(safetyhook::Context&) noexcept {
    if (!staged || !playing_file || opening_file) return;
    const PreserveThreadState preserve;
    staged->begin_setup_script(*reinterpret_cast<const std::uintptr_t*>(game_slot));
}

struct SetupCompileScope;
thread_local SetupCompileScope* setup_compile_scope;

struct SetupCompileScope {
    const StagedFile* replay;
    const void* compiler;
    const NativeString* name;
    SetupCompileScope* previous;

    SetupCompileScope(const StagedFile* replay, const void* compiler, const NativeString* name) noexcept
        : replay(replay), compiler(compiler), name(name), previous(std::exchange(setup_compile_scope, this)) {}
    ~SetupCompileScope() { setup_compile_scope = previous; }
};

void reload_setup_script_at_native_cache_gate(safetyhook::Context& context) noexcept {
    const auto scope = setup_compile_scope;
    if (!scope || !scope->name || staged.get() != scope->replay ||
        context.ebx != reinterpret_cast<std::uintptr_t>(scope->compiler) ||
        *reinterpret_cast<const NativeString* const*>(context.ebp + 8) != scope->name) return;
    scope->name = nullptr;
    // The native negative-index branch recompiles using the original input and reload type.
    context.eax = static_cast<std::uintptr_t>(-1);
}

int __fastcall compile_setup_script(void* compiler, void*, NativeString* name, int reload) noexcept {
    using Compile = int (__thiscall *)(void*, NativeString*, int);
    const auto compile = reinterpret_cast<Compile>(image + script_compile_rva);
    if (!staged || !staged->owns_setup_script_start()) return compile(compiler, name, reload);

    const auto* const selected = staged.get();
    const auto selected_file = playing_file;
    int result = 1;
    SetupCompileTrace trace;
    trace.reload = reload;
    try {
        GameString restored{};
        auto* compile_name = name;
        bool verified = false;
        if (name && reload == 1) {
            const PreserveThreadState preserve;
            compile_name = selected->setup_compile_name(name, restored.value, trace);
            if (compile_name) {
                GameString resolved{};
                using Resolve = NativeString* (__thiscall *)(NativeString*, NativeString*, int, const char*, int);
                trace.status = "native path resolver did not return";
                reinterpret_cast<Resolve>(image + resolve_name_rva)(compile_name, &resolved.value, 0, "script\\compiler.cpp", 100);
                verified = selected->matches_resolved_setup_script(resolved.value, trace);
            }
        }
        if (verified) {
            SetupCompileScope scope(selected, compiler, compile_name);
            trace.status = "native compiler did not return";
            trace.compiler_called = true;
            result = compile(compiler, compile_name, reload);
            trace.cache_gate_seen = !scope.name;
            trace.status = "native compiler returned failure";
        }
    } catch (const std::exception&) {
    }
    if (staged.get() != selected || playing_file != selected_file || !staged->finish_setup_script(result, trace)) return 1;
    return 0;
}

void end_playback(std::uintptr_t file) noexcept {
    if (playing_file != file) return;
    playing_file = 0;
    host_commands::end_replay();
    staged.reset();
}

__declspec(naked) void* invoke_gzip(const wchar_t*, const wchar_t*, const char*, const wchar_t*) {
    __asm {
        mov ecx, [esp + 4]
        mov edx, [esp + 8]
        push dword ptr [esp + 16]
        push dword ptr [esp + 16]
        call dword ptr [gzip_open_address]
        add esp, 8
        ret
    }
}

// File::read and File::close use only these two stream members. The native
// replay header never receives this probe or its decompressed byte cursor.
struct ReplayProbeFile {
    void* gzip;
    void* plain{};
    ~ReplayProbeFile() {
        using Close = void (__thiscall *)(ReplayProbeFile*);
        reinterpret_cast<Close>(image + file_close_rva)(this);
    }
};
static_assert(sizeof(ReplayProbeFile) == 8 && offsetof(ReplayProbeFile, plain) == 4);

std::optional<replay_header::Selection> read_native_selection(const wchar_t* name, const wchar_t* wide_mode,
                                                               const char* mode,
                                                               std::vector<std::uint8_t>* metadata = nullptr,
                                                               replay_header::WorldStart* start = nullptr) {
    auto* stream = invoke_gzip(name, wide_mode, mode, name);
    if (!stream) return std::nullopt;
    struct Probe {
        ReplayProbeFile file;
        std::vector<std::uint8_t>* metadata;
    } probe{{stream}, metadata};
    return replay_header::read_selection(&probe, [](void* source, std::span<std::uint8_t> target) noexcept {
        auto& probe = *static_cast<Probe*>(source);
        using Read = int (__thiscall *)(ReplayProbeFile*, void*, int);
        const auto size = static_cast<int>(target.size());
        if (reinterpret_cast<Read>(image + file_read_rva)(&probe.file, target.data(), size) != size) return false;
        if (probe.metadata) {
            try { probe.metadata->insert(probe.metadata->end(), target.begin(), target.end()); }
            catch (const std::exception&) { return false; }
        }
        return true;
    }, start);
}

struct SoloAdmission {
    const wchar_t* wide_mode;
    const char* mode;
    std::vector<std::uint8_t>* metadata;
    std::unique_ptr<StagedFile> stage;
    std::optional<replay_header::WorldStart> native_start;
    bool needs_setup_script{};

    static bool accept_map_start(void* context, const replay_archive::Playback&, map_size_profiles::RecordedStart start) {
        auto& self = *static_cast<SoloAdmission*>(context);
        if (!self.stage || !self.native_start || self.native_start->starts_from_save ||
            self.native_start->alternate_start || self.native_start->map_style != start.style ||
            self.native_start->map_size_slot != start.slot) return false;
        const map_size_profiles::ReplayStart candidate{start, self.native_start->half_world};
        if (!map_size_profiles::Dispatch::permits_replay(image, candidate)) return false;
        self.stage->admit_map_start(candidate);
        return true;
    }

    static bool accept_bhs(void* context, const replay_archive::Playback& playback,
                           const replay_archive::BhsBundle& bundle) {
        auto& self = *static_cast<SoloAdmission*>(context);
        if (!self.stage || !self.native_start || self.native_start->starts_from_save ||
            self.native_start->alternate_start ||
            std::ranges::all_of(bundle.roots, &replay_archive::BhsRoot::game_script)) return false;
        const auto game_root = std::ranges::find_if(bundle.roots, &replay_archive::BhsRoot::game_script);
        if (self.needs_setup_script && (game_root == bundle.roots.end() || !self.stage->has_setup_script())) {
            runtime_event("REPLAY could not verify the selected game script before restoring additional BHS");
            return false;
        }
        if (game_root != bundle.roots.end() && game_root->file_index != replay_archive::BhsRoot::native_slot) {
            const auto reads = playback.required_inputs();
            const auto& file = bundle.files[game_root->file_index];
            if (reads.empty() || !self.stage->has_setup_script() || reads.front().size != file.bytes.size() ||
                reads.front().sha256 != sha256(file.bytes)) {
                runtime_event("REPLAY could not verify the original game script before restoring additional BHS");
                return false;
            }
        }
        self.stage->admit_bhs(bundle);
        return true;
    }

    static bool verify(void* context, const replay_archive::Playback& playback, std::string_view recorded_digest) {
        auto& self = *static_cast<SoloAdmission*>(context);
        self.stage = std::make_unique<StagedFile>(false);
        self.stage->pin(playback);
        const auto inputs = playback.required_inputs();
        const bool setup_candidate = setup_script_restore_enabled && !self.metadata && !inputs.empty() &&
            inputs.front().source == RF_MOD_BHS_READ && !inputs.front().after_packets;
        auto& setup_trace = self.stage->setup_trace();
        setup_trace.status = !setup_script_restore_enabled ? "restore hooks unavailable" : "no eligible initial BHS read";
        const auto* const bundle = self.metadata ? nullptr : playback.bhs_bundle();
        if ((playback.map_start() || setup_candidate || bundle) && !self.metadata) self.native_start.emplace();
        auto selection = read_native_selection(self.stage->name(), self.wide_mode, self.mode, self.metadata,
                                               self.native_start ? &*self.native_start : nullptr);
        if (!selection && setup_candidate && !playback.map_start() && !bundle) {
            self.native_start.reset();
            selection = read_native_selection(self.stage->name(), self.wide_mode, self.mode);
        }
        if (!selection) {
            if (!self.metadata) runtime_event("REPLAY could not read the native package selection");
            return false;
        }

        const auto& inventory = *package_environment.gameplay_inventory;
        const mods::ActiveXmlLoader loader{package_environment.game_exe.parent_path(),
            std::string(game_language::active_or_english()), package_environment.xml_patches, inventory.native_features, true, package_environment.additive_mods};
        const auto projected = multiplayer_fingerprint::project_replay_packages(
            static_cast<std::uint32_t>(image), package_environment.game_exe, inventory.packages,
            *selection, package_environment.additive_mods);
        const auto expected_packages = playback.selected_packages_sha256();
        if (expected_packages.empty()) {
            if (projected.selected.game || projected.selected.scenario) {
                if (!self.metadata) runtime_event("REPLAY archive has no fingerprint for the selected package");
                return false;
            }
        } else if (multiplayer_fingerprint::replay_packages_fingerprint(projected.selected, loader) != expected_packages) {
            if (!self.metadata) runtime_event("REPLAY selected package differs from the archive");
            return false;
        }
        const auto contents = mods::active_packages_fingerprint(projected.effective.active, nullptr, &loader);
        if (mods::effective_gameplay_fingerprint(inventory, projected.effective.registration, contents) != recorded_digest) {
            if (!self.metadata) runtime_event("REPLAY projected gameplay fingerprint differs from the archive");
            return false;
        }
        if (setup_candidate) {
            setup_trace.status = "native world header unavailable";
            if (self.native_start) {
                setup_trace.status = "verified game package unavailable";
                if (projected.selected.game && !projected.selected.scenario && !expected_packages.empty()) {
                    if (auto script = pin_setup_script(*selection, *self.native_start, projected.selected.game->root,
                                                      inputs.front(), setup_trace))
                        self.stage->admit_setup_script(std::move(*script));
                } else if (!projected.selected.game && !projected.selected.scenario && !expected_packages.empty() &&
                           !selection->game.id && selection->game.directory.empty() && !selection->scenario.id &&
                           selection->scenario.directory.empty() && selection->scenario_path.empty()) {
                    setup_trace.status = "verified built-in setup script unavailable";
                    auto relative = builtin_setup_script_path(selection->scenario_script);
                    if (!relative.empty()) {
                        if (auto script = pin_setup_script(*selection, *self.native_start, package_environment.game_exe.parent_path(),
                                                          inputs.front(), setup_trace, std::move(relative)))
                            self.stage->admit_setup_script(std::move(*script));
                    }
                }
            }
        }
        self.needs_setup_script = !selection->scenario_script.empty() && selection->scenario_path.empty();
        self.stage->expect_solo({std::move(*selection), std::string(recorded_digest), std::string(expected_packages)});
        return true;
    }
};

void* __cdecl open_stream(std::uintptr_t file, const wchar_t* name, const wchar_t* wide_mode,
                          const char* mode, const wchar_t* stack_name) noexcept {
    if (!opening_file || file != opening_file)
        return invoke_gzip(name, wide_mode, mode, stack_name);
    try {
        if (!name || !current_session) return nullptr;
        auto session = current_session();
        const bool bound_network = opening_network && consume_network_start;
        if (bound_network && expects_archive && cached_offer) {
            session.executable_sha256 = cached_offer->key.executable;
            session.simulation_sha256 = cached_offer->key.simulation;
        }
        std::vector<std::uint8_t> metadata;
        auto* const header = opening_metadata ? &metadata : nullptr;
        SoloAdmission solo{wide_mode, mode, header};
        const auto check = !opening_network && package_environment.gameplay_inventory
            ? replay_archive::SimulationCheck{&solo, SoloAdmission::verify} : replay_archive::SimulationCheck{};
        // Network forwarding needs a separate agreement on when every client consumes these inputs.
        const auto input_check = gameplay_input_observation_enabled && !opening_network && !opening_metadata
            ? replay_archive::GameplayInputCheck{nullptr, +[](void*, std::span<const replay_archive::ObservedInput>) {
                  return true; // StagedFile will enforce the verified list at each packet boundary.
              }}
            : replay_archive::GameplayInputCheck{};
        const auto purpose = opening_metadata ? replay_archive::ReadPurpose::metadata : replay_archive::ReadPurpose::playback;
        const auto layout_check = !opening_network && !opening_metadata
            ? replay_archive::ObjectLayoutCheck{nullptr, +[](void*, object_capacity::Layout) {
                  return object_capacity::FreshInitialization::for_image(image) != nullptr;
              }}
            : replay_archive::ObjectLayoutCheck{};
        const auto map_check = check.verify && !opening_metadata
            ? replay_archive::MapStartCheck{&solo, SoloAdmission::accept_map_start} : replay_archive::MapStartCheck{};
        const auto bhs_check = bhs_restore_enabled && input_check.accept && check.verify && !opening_metadata
            ? replay_archive::BhsBundleCheck{&solo, SoloAdmission::accept_bhs} : replay_archive::BhsBundleCheck{};
        auto replay = replay_archive::admit(name, session, registrations, check, input_check, purpose,
                                            layout_check, map_check, bhs_check);
        if (!replay) {
            if (replay.error() != replay_archive::Rejection::not_archive ||
                (bound_network && expects_archive) || archive_extension(name)) {
                if (!opening_metadata) {
                    const std::string message = "REPLAY archive admission failed, reason " +
                        std::to_string(static_cast<unsigned>(replay.error()));
                    runtime_event(message);
                }
                return nullptr;
            }
            const auto stream = invoke_gzip(name, wide_mode, mode, stack_name);
            if (stream && !opening_metadata) {
                playing_file = file;
                host_commands::begin_replay({});
            }
            return stream;
        }

        // A replay of network packets still uses the native padded reader in Solo playback.
        // Metadata browsing does not run that reader.
        if ((opening_network || (!opening_metadata &&
             replay->packet_format().padding != command_framing::Padding::none)) &&
            !accepts_network_padding(replay->packet_format())) return nullptr;
        if (opening_network) {
            const auto digest = replay->manifest_sha256();
            if (bound_network) {
                if (!expects_archive || !cached_offer || cached_offer->manifest != digest)
                    return nullptr;
            } else if (!network_agreed || !network_agreed(digest, replay->required_schemas())) {
                return nullptr;
            }
        }
        auto file_stage = std::move(solo.stage);
        if (!file_stage) {
            file_stage = std::make_unique<StagedFile>(opening_network);
            file_stage->pin(*replay);
            const auto selection = read_native_selection(file_stage->name(), wide_mode, mode, header);
            const auto expected = replay->selected_packages_sha256();
            if (!selection || selected_packages_fingerprint(image, package_environment, *selection, !expected.empty()) != expected)
                return nullptr;
        }
        if (bound_network) {
            const auto digest = replay->manifest_sha256();
            if (!consume_network_start(digest.data(), static_cast<std::uint32_t>(digest.size()))) return nullptr;
        }
        if (header) file_stage->stage_metadata(*header);
        const auto stream = invoke_gzip(file_stage->name(), wide_mode, mode, file_stage->name());
        if (!stream && !opening_metadata) runtime_event("REPLAY native reader could not open the staged archive");
        if (stream && opening_metadata) {
            metadata_file = file;
            metadata_stage = std::move(file_stage);
        } else if (stream) {
            playing_file = file;
            // The native header can reload data and service UI work. Admit no host commands until it returns.
            host_commands::begin_replay({});
            staged = std::move(file_stage);
            if (opening_network) opened_network_archive = true;
        }
        return stream;
    } catch (const std::exception&) {
        if (!opening_metadata) runtime_event("REPLAY archive staging or verification failed");
        return nullptr;
    }
}

__declspec(naked) void open_bridge() {
    __asm {
        push dword ptr [esp + 8]
        push dword ptr [esp + 8]
        push edx
        push ecx
        push edi
        call open_stream
        add esp, 20
        ret
    }
}

void __fastcall close_stream(std::uintptr_t file, void*) noexcept {
    using Native = void (__thiscall *)(std::uintptr_t);
    reinterpret_cast<Native>(image + file_close_rva)(file);
    end_playback(file);
    if (metadata_file == file) {
        metadata_file = 0;
        metadata_stage.reset();
    }
}

void __fastcall close_eof_stream(std::uintptr_t file, void*) noexcept {
    if (playing_file == file && staged && !staged->consumed_all_inputs()) {
        staged->report_missing_input();
        runtime_event("REPLAY gameplay inputs differed from the archive");
    }
    close_stream(file, nullptr);
}

int __fastcall open_metadata(std::uintptr_t file, void*, const void* name, int flags) noexcept {
    // fill_game_info tests only zero (success). Do not disturb a live replay
    // on the same global File if the preview is entered out of sequence.
    if (playing_file || opening_file || metadata_file) return 1;
    opening_file = file;
    opening_metadata = true;
    using Native = int (__thiscall *)(std::uintptr_t, const void*, int);
    const auto result = reinterpret_cast<Native>(image + file_open_rva)(file, name, flags);
    opening_metadata = false;
    opening_file = 0;
    if (result && metadata_file == file) close_stream(file, nullptr);
    return result;
}

int read_record(std::uintptr_t record, bool network) noexcept {
    const auto file = record + file_offset;
    // The audited caller closes the previous replay before starting another.
    if (playing_file || opening_file || metadata_file)
        return 0;
    opening_file = file;
    opening_network = network;
    using Native = int (__thiscall *)(std::uintptr_t);
    const auto result = reinterpret_cast<Native>(image + read_header_rva)(record);
    opening_file = 0;
    opening_network = false;
    if (result && playing_file != file) {
        close_stream(file, nullptr);
        return 0;
    }
    if (!result) {
        if (playing_file == file) close_stream(file, nullptr);
        return result;
    }
    if (staged) {
        if (!staged->confirm_loaded_solo() || !staged->bind_game(*reinterpret_cast<const std::uintptr_t*>(game_slot))) {
            runtime_event("REPLAY could not bind the loaded game to the archive");
            close_stream(file, nullptr);
            // Clear the active name as RecordGame::close does, without finalizing a recording.
            using Assign = NativeString* (__thiscall *)(NativeString*, const NativeString*);
            reinterpret_cast<Assign>(image + string_assign_rva)(
                reinterpret_cast<NativeString*>(record + current_replay_name_offset),
                reinterpret_cast<const NativeString*>(image + empty_string_rva));
            return 0;
        }
        host_commands::begin_replay(staged->schemas(), true);
    }
    return result;
}

int __fastcall read_header(std::uintptr_t record, void*) noexcept { return read_record(record, false); }

int __fastcall read_network_header(std::uintptr_t record, void*) noexcept {
    const auto result = read_record(record, true);
    network_header_ok = result != 0;
    return result;
}

int __fastcall select_network(std::uintptr_t manager, void*, const void* name) noexcept {
    network_header_ok = false;
    using Native = void (__thiscall *)(std::uintptr_t, const void*);
    reinterpret_cast<Native>(image + network_select_rva)(manager, name);
    if (network_header_ok) return 1;
    // Stock sets this before reading the header and otherwise ignores rejection.
    *reinterpret_cast<std::uint8_t*>(image + network_playback_flag_rva) = 0;
    network_request_refused = true;
    return 0;
}

int __fastcall check_network(std::uintptr_t manager, void*) noexcept {
    network_request_refused = false;
    opened_network_archive = false;
    using Native = void (__thiscall *)(std::uintptr_t);
    reinterpret_cast<Native>(image + network_check_rva)(manager);
    const bool lost_archive = consume_network_start && expects_archive && !opened_network_archive;
    if (lost_archive) *reinterpret_cast<std::uint8_t*>(image + network_playback_flag_rva) = 0;
    expects_archive = false;
    return network_request_refused || lost_archive ? 0 : 1;
}

__declspec(naked) void network_select_bridge() {
    __asm {
        call select_network
        test eax, eax
        jz refused
        mov eax, dword ptr [game_slot]
        mov eax, dword ptr [eax]
        jmp dword ptr [network_ui]
    refused:
        jmp dword ptr [network_cleanup]
    }
}

__declspec(naked) void network_check_bridge() {
    __asm {
        call check_network
        test eax, eax
        jz refused
        test byte ptr [edi + 0x820], 0x10
        jmp dword ptr [run_resume]
    refused:
        jmp dword ptr [run_abort]
    }
}

int reject_package(std::uintptr_t package) noexcept {
    constexpr std::uint32_t invalid = 0;
    constexpr std::uint16_t size = 0;
    std::memcpy(reinterpret_cast<void*>(package + 8), &invalid, sizeof(invalid));
    std::memcpy(reinterpret_cast<void*>(package + package_size_offset), &size, sizeof(size));
    return malformed;
}

bool __stdcall partial_frame(std::uintptr_t file, std::uintptr_t package, int received) noexcept {
    if (file != playing_file || received == 0 || received == 4) return false;
    reject_package(package);
    return true;
}

int __stdcall read_field(std::uintptr_t file, void* output, int size, std::uintptr_t package) noexcept {
    const bool managed = file == playing_file;
    if (managed && (size < 1 || size > package_capacity)) return reject_package(package);

    using Native = int (__thiscall *)(std::uintptr_t, void*, int);
    const auto received = reinterpret_cast<Native>(image + cloud_read_rva)(file, output, size);
    if (!managed) return received;
    if (received != size) return reject_package(package);

    // Bound the declared body before the original reader reaches its body read.
    const auto address = reinterpret_cast<std::uintptr_t>(output);
    if (address == package + package_seat_offset) {
        std::uint32_t seat{};
        std::memcpy(&seat, output, sizeof(seat));
        if (seat >= 8) return reject_package(package);
    }
    if (address == package + package_size_offset) {
        std::uint16_t length{};
        std::memcpy(&length, output, sizeof(length));
        if (length > package_capacity) return reject_package(package);
    }
    return received;
}

bool __stdcall prepare_record(std::uintptr_t file, std::uintptr_t package) noexcept {
    if (file != playing_file || !staged) return true;
    if (!staged->matches_world_layout()) {
        runtime_event("REPLAY live object limits unavailable or different from the archive");
        reject_package(package);
        return false;
    }
    if (!staged->matches_map_start()) {
        runtime_event("REPLAY live map size or world epoch differs from the archive");
        reject_package(package);
        return false;
    }
    std::uint16_t size;
    auto* size_field = reinterpret_cast<void*>(package + package_size_offset);
    std::memcpy(&size, size_field, sizeof(size));
    if (!staged->ready_for_packet() || size > package_capacity) {
        if (size <= package_capacity) staged->report_missing_input();
        reject_package(package);
        return false;
    }
    const auto prepared = staged->prepare({reinterpret_cast<std::uint8_t*>(package + package_data_offset),
                                           package_capacity}, size);
    if (!prepared) {
        reject_package(package);
        return false;
    }
    size = static_cast<std::uint16_t>(*prepared);
    std::memcpy(size_field, &size, sizeof(size));
    staged->accept_packet();
    return true;
}

__declspec(naked) void replay_success_bridge() {
    __asm {
        push edi
        push esi
        call prepare_record
        test al, al
        jz invalid_record
        mov eax, 1
        jmp dword ptr [record_epilogue]
    invalid_record:
        mov dword ptr [ebp + 0x14], 0
        jmp dword ptr [record_eof]
    }
}

int __stdcall rewind_record(std::uintptr_t file, int offset, int mode, std::uintptr_t package) noexcept {
    const bool managed = file == playing_file;
    if (managed && offset < 0) return reject_package(package);
    using Seek = int (__thiscall *)(std::uintptr_t, int, int);
    const auto result = reinterpret_cast<Seek>(image + cloud_seek_rva)(file, offset, mode);
    if (!managed) return result;
    const auto gzip = *reinterpret_cast<const std::uintptr_t*>(file);
    using Tell = int (__thiscall *)(std::uintptr_t);
    if (result != (gzip ? offset : 0) || reinterpret_cast<Tell>(image + cloud_tell_rva)(file) != offset)
        return reject_package(package);
    return result;
}

__declspec(naked) void replay_frame_bridge() {
    __asm {
        push eax
        push eax
        push dword ptr [ebp + 8]
        push esi
        call partial_frame
        test al, al
        pop eax
        jnz invalid_frame
        test eax, eax
        jz no_frame
        mov ecx, dword ptr [record_bytes]
        add dword ptr [ecx], 4
        jmp dword ptr [frame_resume]
    no_frame:
        jmp dword ptr [record_wait]
    invalid_frame:
        mov dword ptr [ebp + 0x14], 0
        jmp dword ptr [record_eof]
    }
}

__declspec(naked) void replay_field_bridge() {
    __asm {
        push edi
        push dword ptr [esp + 12]
        push dword ptr [esp + 12]
        push ecx
        call read_field
        cmp eax, 0x80000000
        je invalid_field
        ret 8
    invalid_field:
        // Discard the intercepted CALL's return and two stack arguments before
        // entering the stock EOF branch with the original reader frame intact.
        add esp, 12
        mov dword ptr [ebp + 0x14], 0
        jmp dword ptr [record_eof]
    }
}

__declspec(naked) void replay_rewind_bridge() {
    __asm {
        push dword ptr [ebp + 8]
        push dword ptr [esp + 12]
        push dword ptr [esp + 12]
        push ecx
        call rewind_record
        cmp eax, 0x80000000
        je invalid_rewind
        ret 8
    invalid_rewind:
        add esp, 12
        mov dword ptr [ebp + 0x14], 0
        jmp dword ptr [record_eof]
    }
}

HookRequest replace_call(const char* name, unsigned site, unsigned original, std::uintptr_t replacement) {
    return {name, site, selection_call::bytes(image + site, image + original), HookKind::bytes, nullptr,
            nullptr, feature, "ronmodbase", selection_call::bytes(image + site, replacement)};
}

void replace_with_bridge(HookRequest& hook, std::span<const std::uint8_t> following, std::uintptr_t bridge) {
    hook.expected.insert(hook.expected.end(), following.begin(), following.end());
    hook.replacement = selection_call::bytes(image + hook.rva, bridge);
    hook.replacement.front() = 0xe9;
    hook.replacement.resize(hook.expected.size(), 0x90);
}

}

std::string selected_packages_fingerprint(std::uintptr_t base, const PackageEnvironment& packages,
                                          const replay_header::Selection& selection, bool measure) {
    const auto selected = multiplayer_fingerprint::resolve_replay_packages(
        static_cast<std::uint32_t>(base), packages.game_exe, selection, packages.additive_mods);
    if (!measure) return {};
    const auto language = game_language::active_or_english();
    const mods::ActiveXmlLoader loader{packages.game_exe.parent_path(), std::string(language), packages.xml_patches,
        packages.gameplay_inventory ? packages.gameplay_inventory->native_features : std::vector<std::string>{},
        static_cast<bool>(packages.gameplay_inventory), packages.additive_mods};
    return multiplayer_fingerprint::replay_packages_fingerprint(selected, loader);
}

std::string current_gameplay_fingerprint(std::uintptr_t base, const PackageEnvironment& packages) {
    const mods::ActiveXmlLoader loader{packages.game_exe.parent_path(), std::string(game_language::active_or_english()),
                                       packages.xml_patches, packages.gameplay_inventory->native_features, true, packages.additive_mods};
    return multiplayer_fingerprint::current_gameplay_fingerprint(
        static_cast<std::uint32_t>(base), *packages.gameplay_inventory, loader, packages.additive_mods);
}

std::optional<object_capacity::Layout> object_layout_for_world(std::uintptr_t base, const void* game) noexcept {
    if (base != image || !game || !playing_file || opening_file || !staged ||
        *reinterpret_cast<const std::uintptr_t*>(game_slot) != reinterpret_cast<std::uintptr_t>(game)) return std::nullopt;
    return staged->object_layout(reinterpret_cast<std::uintptr_t>(game));
}

std::optional<map_size_profiles::ReplayStart> map_start_for_world(std::uintptr_t base, const void* game) noexcept {
    if (base != image || !game || !playing_file || opening_file || !staged ||
        *reinterpret_cast<const void* const*>(game_slot) != game) return std::nullopt;
    return staged->map_start(reinterpret_cast<std::uintptr_t>(game));
}

bool is_playback_stream(std::uintptr_t base, const void* stream) noexcept {
    return base == image && playing_file && !opening_file && playing_file == reinterpret_cast<std::uintptr_t>(stream);
}

std::optional<object_capacity::Layout> object_layout_for_load(std::uintptr_t base, const void* stream) noexcept {
    if (!is_playback_stream(base, stream)) return std::nullopt;
    return object_layout_for_world(base, *reinterpret_cast<const void* const*>(game_slot));
}

void enable_gameplay_input_observation(bool enabled) noexcept { gameplay_input_observation_enabled = enabled; }

void enable_setup_script_restore(bool enabled) noexcept { setup_script_restore_enabled = enabled; }

void enable_bhs_restore(bool enabled) noexcept { bhs_restore_enabled = enabled; }

std::optional<BhsReplayStart> bhs_start_for_game(std::uintptr_t base, const void* game) noexcept {
    if (base != image || !game || !playing_file || opening_file ||
        *reinterpret_cast<const void* const*>(game_slot) != game) return std::nullopt;
    const auto* save = reinterpret_cast<const NativeString*>(
        reinterpret_cast<std::uintptr_t>(game) + game_save_name_offset);
    const bool saved = save->length != 0;
    return BhsReplayStart{saved, !saved && staged
        ? staged->bhs_bundle(reinterpret_cast<std::uintptr_t>(game)) : nullptr};
}

void confirm_bhs_start(std::uintptr_t base, const void* game) noexcept {
    if (base == image && game && playing_file && !opening_file && staged &&
        *reinterpret_cast<const void* const*>(game_slot) == game)
        staged->confirm_bhs_start(reinterpret_cast<std::uintptr_t>(game));
}

HookRequest wide_string_assign_guard() {
    return {"assign native replay strings", wide_string_assign_rva,
            {0x55,0x8b,0xec,0x56,0x57,0x8b,0x7d,0x08}, HookKind::guard, nullptr, nullptr, feature, "ronmodbase"};
}

std::array<HookRequest, 3> setup_script_plans(std::uintptr_t base) {
    std::vector<std::uint8_t> decision{0x83,0x3d,0,0,0,0,0};
    const auto flags = base + scenario_script_flags_rva;
    std::memcpy(decision.data() + 2, &flags, sizeof(flags));
    auto compile = replace_call("check the resolved replay setup script", setup_script_compile_call_rva, script_compile_rva,
                                reinterpret_cast<std::uintptr_t>(compile_setup_script));
    compile.feature_id = "replay_setup_script";
    std::vector<std::uint8_t> cache_decision{0x85,0xc0,0x78,0x36,0x8b,0x0d,0,0,0,0};
    const auto table = base + script_file_table_rva;
    std::memcpy(cache_decision.data() + 6, &table, sizeof(table));
    return {{
        {"restore the checked replay setup script", setup_script_decision_rva, std::move(decision),
         HookKind::mid_hook, reinterpret_cast<void*>(restore_setup_script_at_native_gate), nullptr,
         "replay_setup_script", "ronmodbase"},
        std::move(compile),
        {"reload the verified setup script on a cache hit", setup_script_cache_decision_rva, std::move(cache_decision),
         HookKind::mid_hook, reinterpret_cast<void*>(reload_setup_script_at_native_cache_gate), nullptr,
         "replay_setup_script", "ronmodbase"},
    }};
}

void observe_gameplay_input(RoNFixesModFileSource source, const std::uint8_t* bytes, std::uint32_t count) noexcept {
    // Recorder and player both start observing after their native header has finished.
    if (staged && playing_file && !opening_file) staged->observe_input(source, bytes, count);
}

bool bind_network_lobby(multiplayer_fingerprint::BindReplayLobby bind,
                        multiplayer_fingerprint::ConsumeReplayLobby consume) noexcept {
    if (!image || !current_session || !bind || !consume || consume_network_start)
        return false;
    if (bind(offer_network_replay) != 0) return false;
    consume_network_start = consume;
    return true;
}

void configure(std::span<const host_commands::Registration> installed, PackageEnvironment packages) {
    registrations.assign(installed.begin(), installed.end());
    if (packages.game_exe.empty()) packages.game_exe = module_path();
    package_environment = std::move(packages);
}

std::vector<HookRequest> plans(std::uintptr_t base, CurrentSession session,
                               std::span<const host_commands::Registration> installed,
                               NetworkAgreement network_agreement, PackageEnvironment packages) {
    if (!base || !session) throw std::invalid_argument("Missing replay session source");
    configure(installed, std::move(packages));
    setup_script_restore_enabled = false;
    bhs_restore_enabled = false;
    image = base;
    gzip_open_address = base + gzip_open_rva;
    get_preference = base + prefs2_get_rva;
    current_session = session;
    network_agreed = network_agreement;
    game_slot = base + game_slot_rva;
    network_ui = base + network_ui_rva;
    network_cleanup = base + network_cleanup_rva;
    run_resume = base + run_resume_rva;
    run_abort = base + run_abort_rva;
    frame_resume = base + frame_resume_rva;
    record_wait = base + record_wait_rva;
    record_epilogue = base + record_epilogue_rva;
    record_eof = base + record_eof_rva;
    record_bytes = base + record_bytes_rva;

    auto select = replace_call("admit network replay activation", network_select_call_rva, network_select_rva, 0);
    std::array<std::uint8_t, 5> load_game{0xa1, 0, 0, 0, 0};
    std::memcpy(load_game.data() + 1, &game_slot, sizeof(game_slot));
    replace_with_bridge(select, load_game, reinterpret_cast<std::uintptr_t>(network_select_bridge));
    auto check = replace_call("abort rejected network replay before game start", network_check_call_rva, network_check_rva, 0);
    constexpr std::array<std::uint8_t, 7> test_playback{0xf6, 0x87, 0x20, 0x08, 0x00, 0x00, 0x10};
    replace_with_bridge(check, test_playback, reinterpret_cast<std::uintptr_t>(network_check_bridge));
    std::vector<std::uint8_t> set_playback{0xc6, 0x05, 0, 0, 0, 0, 0x01};
    const auto flag = base + network_playback_flag_rva;
    std::memcpy(set_playback.data() + 2, &flag, sizeof(flag));
    auto frame_jump = selection_call::bytes(base + frame_check_rva, reinterpret_cast<std::uintptr_t>(replay_frame_bridge));
    frame_jump.front() = 0xe9;
    std::vector<std::uint8_t> frame_expected{0x85, 0xc0, 0x74, 0x24, 0x83, 0x05, 0, 0, 0, 0, 0x04};
    std::memcpy(frame_expected.data() + 6, &record_bytes, sizeof(record_bytes));
    frame_jump.resize(frame_expected.size(), 0x90);
    auto success_jump = selection_call::bytes(base + record_success_rva,
                                                reinterpret_cast<std::uintptr_t>(replay_success_bridge));
    success_jump.front() = 0xe9;

    auto metadata_close = replace_call("release replay metadata stream", metadata_close_rva, file_close_rva,
                                       reinterpret_cast<std::uintptr_t>(close_stream));
    metadata_close.expected.front() = 0xe9;
    metadata_close.replacement.front() = 0xe9;

    std::vector<HookRequest> result{
        replace_call("admit replay metadata", metadata_open_rva, file_open_rva, reinterpret_cast<std::uintptr_t>(open_metadata)),
        std::move(metadata_close),
        replace_call("admit offline replay header", read_call_rva, read_header_rva, reinterpret_cast<std::uintptr_t>(read_header)),
        replace_call("admit network replay header", network_header_call_rva, read_header_rva, reinterpret_cast<std::uintptr_t>(read_network_header)),
        std::move(select), std::move(check),
        {"native network playback state", 0x53eeca, std::move(set_playback), HookKind::guard, nullptr,
         nullptr, feature, "ronmodbase"},
        {"native game start cleanup", run_abort_rva, {0x6a, 0x01, 0x8b, 0xcf, 0xe8, 0x7f, 0xfd, 0x00, 0x00,
                                                       0xe9, 0x7d, 0x0e, 0x00, 0x00}, HookKind::guard,
         nullptr, nullptr, feature, "ronmodbase"},
        replace_call("open admitted replay stream", open_call_rva, gzip_open_rva, reinterpret_cast<std::uintptr_t>(open_bridge)),
        {"native replay probe file read", file_read_rva, {0x55,0x8b,0xec,0x8b,0x41,0x04,0x85,0xc0,0x74,0x16},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"native replay probe gzip read", 0x62d080,
         {0x8b,0x09,0x85,0xc9,0x74,0x12,0xff,0x75,0x0c,0x8b,0x55,0x08,0xe8,0xaf,0xc0,0xad,0xff,
          0x83,0xc4,0x04,0x5d,0xc2,0x08,0x00}, HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"replay gzip argument setup", 0x62de71, {0x51, 0x8d, 0x45, 0xd0, 0x50}, HookKind::guard, nullptr,
         nullptr, feature, "ronmodbase"},
        {"replay gzip stream store", 0x62de7b, {0x83, 0xc4, 0x08, 0x89, 0x07}, HookKind::guard, nullptr,
         nullptr, feature, "ronmodbase"},
        replace_call("release replay at EOF", eof_close_rva, file_close_rva, reinterpret_cast<std::uintptr_t>(close_eof_stream)),
        replace_call("release closed replay", replay_close_rva, file_close_rva, reinterpret_cast<std::uintptr_t>(close_stream)),
        {"check replay frame length", frame_check_rva, std::move(frame_expected), HookKind::bytes, nullptr,
         nullptr, feature, "ronmodbase", std::move(frame_jump)},
        {"prepare checked replay package", record_success_rva, {0xb8, 1, 0, 0, 0}, HookKind::bytes, nullptr,
         nullptr, feature, "ronmodbase", std::move(success_jump)},
        {"native replay reader epilogue", record_epilogue_rva, {0x5f, 0x5e, 0x5b, 0x8b, 0xe5, 0x5d, 0xc2, 0x10, 0x00},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    };
    result.push_back({"clear rejected replay's native name", string_assign_rva,
                      {0x55, 0x8b, 0xec, 0x56, 0x57, 0x8b, 0x7d, 0x08},
                      HookKind::guard, nullptr, nullptr, feature, "ronmodbase"});
    result.push_back(wide_string_assign_guard());
    for (const auto site : {0x552e4cu, 0x552e92u, 0x552ea7u, 0x552ebfu, 0x552ee3u})
        result.push_back(replace_call("check replay field and payload length", site, cloud_read_rva,
                                      reinterpret_cast<std::uintptr_t>(replay_field_bridge)));
    for (const auto site : {0x552e33u, 0x552e7au})
        result.push_back(replace_call("check replay stream rewind", site, cloud_seek_rva,
                                      reinterpret_cast<std::uintptr_t>(replay_rewind_bridge)));
    auto chooser = replay_selection::plans(base);
    result.insert(result.end(), std::make_move_iterator(chooser.begin()), std::make_move_iterator(chooser.end()));
    return result;
}

}
