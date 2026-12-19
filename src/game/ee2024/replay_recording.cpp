#include "replay_recording.hpp"

#include "selection_call.hpp"
#include "random_ranges.hpp"
#include "replay_header.hpp"
#include "core/platform.hpp"

#include <algorithm>
#include <cstring>
#include <objbase.h>
#include <limits>
#include <stdexcept>
#include <utility>

namespace rf::replay_recording {
namespace {

using command_framing::Encoding;
using command_framing::PacketFormat;
using command_framing::Padding;
enum class Source { solo, incoming, drop, diagnostic };

constexpr unsigned header_rva = 0x552a50;
constexpr unsigned finalize_rva = 0x552b40;
constexpr unsigned game_walk_rva = 0x189600;
constexpr unsigned save_walk_table_rva = 0x735ac4;
constexpr unsigned save_walk_bytes_rva = 0x3d730;
constexpr unsigned save_walk_tag_rva = 0x3d840;
constexpr unsigned record_rva = 0xa8f7a8;
constexpr unsigned filename_offset = 0x18;
constexpr unsigned package_rva = 0x552fb0;
constexpr unsigned file_write_rva = 0x62cc10;
constexpr unsigned game_slot_rva = 0x8061ec;
constexpr unsigned streams_rva = 0xa8f7e8;
constexpr unsigned game_seed_offset = 0x10;
constexpr unsigned game_flags_offset = 0x820;
constexpr unsigned game_frame_offset = 0x550;
constexpr unsigned package_size_offset = 0x10;
constexpr unsigned package_data_offset = package_size_offset + sizeof(std::uint16_t);
constexpr char feature[] = "replay_recording";

std::uintptr_t image;
replay_playback::CurrentSession current_session;
replay_playback::PackageEnvironment package_environment;
multiplayer_fingerprint::ReadReplaySimulation network_simulation;
ReadBhsBundle bhs_sources;
std::vector<host_commands::Registration> registrations;
bool configured;

using Streams = std::array<std::uintptr_t, 2>;
struct Pending {
    Streams streams;
    std::uintptr_t game{};
    std::optional<PacketFormat> format;
    std::optional<object_capacity::Layout> object_layout;
    std::optional<map_size_profiles::LiveStart> map_start;
    std::string executable;
    std::string simulation;
    std::string selected_packages;
    std::vector<std::uint8_t> header_prefix;
    std::vector<host_commands::Schema> schemas;
    std::optional<Sha256> packet_hash;
    std::size_t packet_bytes{};
    std::uint32_t packet_count{};
    std::vector<replay_archive::ObservedInput> observed_inputs;
    std::shared_ptr<const replay_archive::BhsBundle> bhs_bundle;
    bool input_observation_failed{};
};

struct Verified {
    std::uintptr_t output;
    std::uint32_t raw_size;
    Capture capture;
};
struct NativeString {
    std::uintptr_t data;
    std::uint16_t constant_length;
    std::uint16_t offset;
    std::uint16_t length;
    std::uint8_t flags;
    std::uint8_t module;
};
static_assert(sizeof(NativeString) == 12);

std::wstring_view string_view(std::uintptr_t address) noexcept {
    const auto& value = *reinterpret_cast<const NativeString*>(address);
    if (!value.length || !value.data) return {};
    const auto text = value.flags & 1 ? reinterpret_cast<const wchar_t*>(value.data)
                                     : *reinterpret_cast<const wchar_t* const*>(value.data);
    return text ? std::wstring_view(text + value.offset, value.length) : std::wstring_view{};
}

struct PrivateRecording {
    std::filesystem::path original;
    std::filesystem::path directory;
    std::filesystem::path source;
    std::filesystem::path temporary;

    explicit PrivateRecording(std::wstring_view destination) {
        if (destination.empty() || destination.find(L'\0') != destination.npos)
            throw std::invalid_argument("Invalid native replay name");
        original = std::filesystem::absolute(destination).lexically_normal();
        GUID nonce{};
        std::array<wchar_t, 40> id{};
        if (CoCreateGuid(&nonce) != S_OK || !StringFromGUID2(nonce, id.data(), static_cast<int>(id.size())))
            throw std::runtime_error("Cannot create a replay spool name");
        directory = std::filesystem::temp_directory_path() / (std::wstring(L"RONModBase-recording-") + id.data());
        source = directory / L"recording.ronraw";
        temporary = directory / L"recordgame.tmp";
        if (source.native().size() >= MAX_PATH || temporary.native().size() >= MAX_PATH ||
            !std::filesystem::create_directory(directory))
            throw std::runtime_error("Cannot create replay spool directory");
    }

    ~PrivateRecording() { RemoveDirectoryW(directory.c_str()); }
};

thread_local std::optional<PrivateRecording> private_recording;
thread_local bool suppress_native_finalization;
thread_local std::optional<Pending> pending;
thread_local std::optional<Verified> verified;

Streams streams() noexcept {
    Streams result;
    std::memcpy(&result, reinterpret_cast<const void*>(image + streams_rva), sizeof(result));
    return result;
}

struct HeaderCapture;
thread_local HeaderCapture* writing_header;

struct HeaderCapture {
    HeaderCapture* const previous = std::exchange(writing_header, this);
    std::vector<std::uint8_t> bytes;
    bool complete{};
    bool failed{};

    ~HeaderCapture() { writing_header = previous; }

    void append(std::uintptr_t start, std::uintptr_t end) noexcept {
        constexpr std::size_t maximum_header = 2 * 1024 * 1024;
        if (failed || start == end) return;
        if (!start || end < start || end - start > maximum_header - bytes.size()) {
            failed = true;
            return;
        }
        try {
            const auto part = static_cast<std::size_t>(end - start);
            const auto offset = bytes.size();
            bytes.resize(offset + part);
            SIZE_T received{};
            failed = !ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(start),
                                        bytes.data() + offset, part, &received) || received != part;
        } catch (...) {
            failed = true;
        }
    }
};

struct SaveWalk {
    const std::uintptr_t* table;
    std::uint32_t input;
    std::uint32_t checksum;
    std::array<std::uint8_t, 0x1c> remaining_state;
    std::uintptr_t file;
};
static_assert(offsetof(SaveWalk, file) == 0x28);

void __fastcall observe_walk_bytes(SaveWalk* walk, void*, std::uintptr_t first, std::uintptr_t last) noexcept {
    writing_header->append(first, last);
    using Native = void (__thiscall *)(SaveWalk*, std::uintptr_t, std::uintptr_t);
    reinterpret_cast<Native>(image + save_walk_bytes_rva)(walk, first, last);
}

void __fastcall observe_walk_tag(SaveWalk* walk, void*, std::uintptr_t tag) noexcept {
    using Native = void (__thiscall *)(SaveWalk*, std::uintptr_t);
    reinterpret_cast<Native>(image + save_walk_tag_rva)(walk, tag);
    // SaveGame::walk_test writes the low byte of String::hash_value_insensitive
    // through a direct call, so that single byte bypasses the virtual byte observer.
    writing_header->append(tag + 0x10, tag + 0x11);
}

void __fastcall observe_game_header(std::uintptr_t game, void*, SaveWalk* walk) noexcept {
    using Native = void (__thiscall *)(std::uintptr_t, SaveWalk*);
    const auto native = reinterpret_cast<Native>(image + game_walk_rva);
    if (!writing_header || !walk || walk->input || walk->checksum || walk->file != image + streams_rva ||
        reinterpret_cast<std::uintptr_t>(walk->table) != image + save_walk_table_rva ||
        walk->table[0] != image + save_walk_bytes_rva || walk->table[1] != image + save_walk_tag_rva) {
        native(game, walk);
        return;
    }

    // Only the SaveGame on RecordGame::write_header's stack uses the copy.
    // Preserve the RTTI entry and all five virtual methods.
    std::array<std::uintptr_t, 6> methods;
    std::copy_n(walk->table - 1, methods.size(), methods.begin());
    methods[1] = reinterpret_cast<std::uintptr_t>(observe_walk_bytes);
    methods[2] = reinterpret_cast<std::uintptr_t>(observe_walk_tag);
    struct RestoreTable {
        SaveWalk& walk;
        const std::uintptr_t* original;
        ~RestoreTable() { walk.table = original; }
    };
    {
        const RestoreTable restore{*walk, std::exchange(walk->table, methods.data() + 1)};
        native(game, walk);
    }
    writing_header->complete = true;
}

void __fastcall begin(std::uintptr_t record, void*) noexcept {
    using Native = void (__thiscall *)(std::uintptr_t);
    if (!configured) {
        reinterpret_cast<Native>(image + header_rva)(record);
        return;
    }
    pending.reset();
    verified.reset();
    private_recording.reset();
    suppress_native_finalization = true;
    try {
        const auto address = image + record_rva + filename_offset;
        private_recording.emplace(string_view(address));
        using Assign = void* (__thiscall *)(void*, const wchar_t*);
        reinterpret_cast<Assign>(image + replay_playback::wide_string_assign_rva)(reinterpret_cast<void*>(address),
                                                            private_recording->source.c_str());
        if (string_view(address) != private_recording->source.native()) {
            private_recording.reset();
            return;
        }
    } catch (const std::exception&) {
        private_recording.reset();
        return;
    }
    suppress_native_finalization = false;
    HeaderCapture header;
    reinterpret_cast<Native>(image + header_rva)(record);
    const auto opened = streams();
    if (!opened[0] && !opened[1]) return;
    try {
        const auto session = current_session();
        pending.emplace();
        pending->streams = opened;
        pending->game = *reinterpret_cast<const std::uintptr_t*>(image + game_slot_rva);
        pending->executable = session.executable_sha256;
        pending->simulation = session.simulation_sha256;
        if (!header.complete || header.failed) return;
        const auto selection = replay_header::read_selection(header.bytes);
        if (!selection) return;
        const auto measured = replay_playback::selected_packages_fingerprint(image, package_environment, *selection);
        if (!session.selected_packages_sha256.empty() && measured != session.selected_packages_sha256) return;
        pending->selected_packages = measured;
        pending->header_prefix = std::move(header.bytes);
    } catch (const std::exception&) {
        // Package evidence is optional for native stock recordings.
    }
}

bool collect(Source source, std::uintptr_t package) {
    if (!package || pending->streams != streams() || source == Source::diagnostic) return false;
    const auto game = *reinterpret_cast<const std::uintptr_t*>(image + game_slot_rva);
    if (!game || (pending->game && pending->game != game)) return false;
    pending->game = game;
    if (bhs_sources) {
        std::shared_ptr<const replay_archive::BhsBundle> bundle;
        if (!bhs_sources(game, bundle) || (pending->format && pending->bhs_bundle != bundle)) return false;
        pending->bhs_bundle = std::move(bundle);
    }
    // The header can precede object initialization. The first accepted packet fixes the layout.
    std::optional<object_capacity::Layout> object_layout;
    if (const auto* owner = object_capacity::FreshInitialization::for_image(image)) {
        const auto live = owner->live_layout(reinterpret_cast<const void*>(game));
        if (!live) return false;
        if (*live != object_capacity::Layout{}) object_layout = live;
    }
    if (pending->format && pending->object_layout != object_layout) return false;
    pending->object_layout = object_layout;
    const auto map = map_size_profiles::Dispatch::observe_recording(image, reinterpret_cast<const void*>(game));
    if (!map.consistent || (pending->format && pending->map_start != map.applied)) return false;
    pending->map_start = map.applied;
    const auto flags = *reinterpret_cast<const std::uint8_t*>(game + game_flags_offset);
    const bool network = (flags & 4) != 0;
    if ((source == Source::solo && network) || (source == Source::incoming && !network))
        return false;

    PacketFormat recorded{Encoding::plaintext, Padding::none, 0};
    if (network) {
        recorded.encoding = Encoding::network_recording;
        recorded.padding = random_ranges::network_padding(image);
        if (!command_framing::is_network_padding(recorded.padding)) return false;
        std::memcpy(&recorded.seed, reinterpret_cast<const void*>(game + game_seed_offset), sizeof(recorded.seed));
        std::array<char, multiplayer_fingerprint::simulation_digest_size> digest{};
        const std::string_view simulation =
            network_simulation && network_simulation(game, digest.data(), static_cast<std::uint32_t>(digest.size())) == 1
            ? std::string_view(digest.data(), digest.size()) : std::string_view{};
        // A network recording uses the checked network entry even when the
        // ordinary session provider is available for Solo.
        if (pending->format && pending->simulation != simulation) return false;
        if (!pending->format) pending->simulation = simulation;
    } else if (!pending->format && package_environment.gameplay_inventory) {
        pending->simulation.clear();
        try {
            // Game::init has applied scenario and dropdown changes by the first packet.
            pending->simulation = replay_playback::current_gameplay_fingerprint(image, package_environment);
        } catch (const std::exception&) {
            // A stock recording can still use the native format.
        }
    }
    if (pending->format && *pending->format != recorded) return false;
    pending->format = recorded;

    std::uint16_t size;
    std::memcpy(&size, reinterpret_cast<const void*>(package + package_size_offset), sizeof(size));
    if (size > command_framing::packet_capacity) return false;
    const std::span wire{reinterpret_cast<const std::uint8_t*>(package + package_data_offset), size};
    auto packet_format = recorded;
    if (source == Source::incoming) {
        // A short encrypted packet that looks like a local drop cannot be
        // represented unambiguously by the native replay format.
        if (size && size <= 4 && wire.front() == 0x50 && static_cast<std::uint16_t>(recorded.seed >> 8)) return false;
        packet_format.encoding = Encoding::network_words;
    } else {
        packet_format.encoding = Encoding::plaintext;
        if (source == Source::drop && (size < 3 || size > 4 || wire.front() != 0x50)) return false;
    }

    const auto seen = command_framing::recorded_schemas(wire, packet_format, registrations);
    if (!seen) return false;
    for (const auto& schema : std::span{seen->entries}.first(seen->count)) {
        const auto matches = [&](const auto& item) { return item.kind == schema.kind && item.version == schema.version; };
        if (std::ranges::none_of(pending->schemas, matches)) pending->schemas.push_back(schema);
    }

    // Mirror RecordGame::write_package's serialization exactly. The native
    // writer returns void, so the final raw bytes must prove these writes.
    const std::array<std::uintptr_t, 4> fields{game + game_frame_offset, package + 4, package + 8, package};
    constexpr auto header_bytes = 4 * sizeof(std::uint32_t) + sizeof(std::uint16_t);
    if (pending->packet_bytes > std::numeric_limits<std::int32_t>::max() - header_bytes - size) return false;
    if (!pending->packet_hash) pending->packet_hash.emplace();
    for (const auto address : fields)
        pending->packet_hash->update({reinterpret_cast<const std::uint8_t*>(address), sizeof(std::uint32_t)});
    pending->packet_hash->update({reinterpret_cast<const std::uint8_t*>(package + package_size_offset),
                                  sizeof(std::uint16_t) + size});
    pending->packet_bytes += header_bytes + size;
    ++pending->packet_count;
    return true;
}

template<Source source>
void __fastcall observe(std::uintptr_t record, void*, std::uintptr_t package) noexcept {
    if (pending) {
        try {
            if (!collect(source, package)) pending.reset();
        } catch (const std::exception&) {
            pending.reset();
        }
    }
    using Native = void (__thiscall *)(std::uintptr_t, std::uintptr_t);
    reinterpret_cast<Native>(image + package_rva)(record, package);
}

std::optional<Capture> verify_raw(const std::uint8_t* bytes, std::uint32_t count) {
    if (!private_recording || !pending || !pending->format || !pending->packet_hash ||
        !bytes || count > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()) ||
        count <= pending->packet_bytes)
        return std::nullopt;
    const std::span raw{bytes, count};
    const auto header = raw.first(count - pending->packet_bytes);
    if (!pending->schemas.empty() || pending->object_layout || pending->map_start || pending->bhs_bundle) {
        const auto& prefix = pending->header_prefix;
        if (pending->input_observation_failed || pending->simulation.empty() || pending->selected_packages.empty() ||
            prefix.empty() ||
            prefix.size() > header.size() || !std::equal(prefix.begin(), prefix.end(), header.begin()))
            return std::nullopt;
        if (pending->format->encoding == Encoding::plaintext && package_environment.gameplay_inventory &&
            replay_playback::current_gameplay_fingerprint(image, package_environment) != pending->simulation)
            return std::nullopt;
        const auto selection = replay_header::read_selection(prefix);
        if (!selection ||
            replay_playback::selected_packages_fingerprint(image, package_environment, *selection) != pending->selected_packages)
            return std::nullopt;
        if (pending->object_layout || pending->map_start || pending->bhs_bundle) {
            const auto start = replay_header::read_world_start(header);
            if (!start || (pending->bhs_bundle && (start->starts_from_save || start->alternate_start)))
                return std::nullopt;
            if (pending->map_start) {
                const auto& measured = pending->map_start->start;
                if (start->starts_from_save || start->map_style != measured.style ||
                    start->map_size_slot != measured.slot || start->half_world != pending->map_start->half_world ||
                    start->alternate_start) return std::nullopt;
            }
        }
    }
    const auto packets = raw.last(pending->packet_bytes);
    if (sha256(packets) != pending->packet_hash->finish()) return std::nullopt;
    return Capture{std::move(pending->executable), std::move(pending->simulation), std::move(pending->selected_packages),
                   *pending->format,
                   std::move(pending->schemas), private_recording->source, private_recording->original,
                   std::move(pending->observed_inputs), pending->object_layout,
                   pending->map_start ? std::optional(pending->map_start->start) : std::nullopt,
                   std::move(pending->bhs_bundle)};
}

std::uint32_t __fastcall verify_compression(std::uintptr_t output, void*, const std::uint8_t* bytes,
                                            std::uint32_t count) noexcept {
    verified.reset();
    std::optional<Capture> capture;
    try {
        capture = verify_raw(bytes, count);
    } catch (const std::exception&) {
        // The native compression path still owns the original data.
    }
    pending.reset();
    using Native = std::uint32_t (__thiscall *)(std::uintptr_t, const std::uint8_t*, std::uint32_t);
    const auto written = reinterpret_cast<Native>(image + file_write_rva)(output, bytes, count);
    if (written == count && capture)
        verified.emplace(Verified{output, count, std::move(*capture)});
    return written;
}

void __fastcall finish(std::uintptr_t record, void*, int argument) noexcept {
    using Native = void (__thiscall *)(std::uintptr_t, int);
    const bool own_record = record == image + record_rva;
    if (!own_record || !suppress_native_finalization)
        reinterpret_cast<Native>(image + finalize_rva)(record, argument);
    if (own_record) {
        verified.reset();
        pending.reset();
        private_recording.reset();
        suppress_native_finalization = false;
    }
}

HookRequest replace_call(const char* name, unsigned site, unsigned original, std::uintptr_t entry) {
    return {name, site, selection_call::bytes(image + site, image + original), HookKind::bytes, nullptr,
            nullptr, feature, "ronmodbase", selection_call::bytes(image + site, entry)};
}

}

std::uint32_t __stdcall wants_promotion(std::uintptr_t output) noexcept {
    return image && verified && verified->output == output;
}

std::optional<Capture> take_verified_capture(std::uintptr_t output, std::uint32_t raw_size) noexcept {
    if (!wants_promotion(output)) return std::nullopt;
    auto result = std::exchange(verified, std::nullopt);
    if (result->raw_size != raw_size) return std::nullopt;
    return std::move(result->capture);
}

void __stdcall finish_promotion(const mods::ReplayArtifactCompletion* completion) noexcept {
    if (!completion || !wants_promotion(completion->output)) return;
    if (!completion->trailer) {
        verified.reset();
        return;
    }
    const auto capture = take_verified_capture(completion->output, completion->trailer->uncompressed_bytes);
    try {
        if (capture && completion->path && completion->opened_gzip && completion->closed_digest) {
            const std::filesystem::path promoted_path(completion->path);
            if (promoted_path.lexically_normal() == capture->private_path) {
                const auto promoted = mods::artifact_revision(promoted_path);
                // NTFS can inherit the deleted destination's creation time on rename.
                // The publisher also verifies the closed stream's SHA-256 and GZIP trailer.
                if (promoted && completion->opened_gzip->same_file_id(*promoted) &&
                    replay_archive::publish(promoted_path, *promoted, *completion->trailer, completion->closed_digest,
                                            capture->session(), capture->schemas, capture->format, capture->original_path)) {
                    // Retire only the temporary files owned by this recording.
                    if (private_recording && capture->private_path == private_recording->source) {
                        DeleteFileW(private_recording->source.c_str());
                        DeleteFileW(private_recording->temporary.c_str());
                    }
                    return;
                }
            }
        }
        runtime_event("REPLAY checked publication skipped");
    } catch (...) {
        // A failed copy cannot change the result of native replay finalization.
    }
}

void __stdcall observe_gameplay_input(RoNFixesModFileSource source, const std::uint8_t* bytes,
                                      std::uint32_t count) noexcept {
    if (!pending || pending->input_observation_failed || !pending->game ||
        (source != RF_MOD_SCENARIO_READ && source != RF_MOD_BHS_READ) ||
        pending->game != *reinterpret_cast<const std::uintptr_t*>(image + game_slot_rva) ||
        pending->streams != streams()) return;
    if (!bytes || !count || pending->observed_inputs.size() == replay_archive::max_observed_inputs) {
        pending->input_observation_failed = true;
        return;
    }
    try {
        pending->observed_inputs.push_back({source, count, pending->packet_count, sha256({bytes, count})});
    } catch (const std::exception&) {
        pending->input_observation_failed = true;
    }
}

void bind_network_simulation(multiplayer_fingerprint::ReadReplaySimulation reader) noexcept {
    network_simulation = reader;
}

void bind_bhs_sources(ReadBhsBundle reader) noexcept {
    bhs_sources = reader;
}

void configure(std::span<const host_commands::Registration> installed, replay_playback::PackageEnvironment packages) {
    registrations.assign(installed.begin(), installed.end());
    if (packages.game_exe.empty()) packages.game_exe = module_path();
    package_environment = std::move(packages);
    configured = true;
}

std::vector<HookRequest> plans(std::uintptr_t base, replay_playback::CurrentSession session,
                              std::span<const host_commands::Registration> installed,
                              replay_playback::PackageEnvironment packages) {
    auto hooks = reserve_plans(base, session);
    hooks.push_back(replay_playback::wide_string_assign_guard());
    rf::replay_recording::configure(installed, std::move(packages));
    return hooks;
}

std::vector<HookRequest> reserve_plans(std::uintptr_t base, replay_playback::CurrentSession session) {
    if (!base || !session) throw std::invalid_argument("Missing replay recording inputs");
    image = base;
    current_session = session;
    configured = false;
    return {
        replace_call("begin private replay capture", 0x553941, header_rva, reinterpret_cast<std::uintptr_t>(begin)),
        replace_call("observe native replay header serialization", 0x552af4, game_walk_rva,
                     reinterpret_cast<std::uintptr_t>(observe_game_header)),
        replace_call("retire private replay recording", 0x553994, finalize_rva, reinterpret_cast<std::uintptr_t>(finish)),
        replace_call("observe local replay package", 0x53f170, package_rva,
                     reinterpret_cast<std::uintptr_t>(observe<Source::solo>)),
        replace_call("observe received replay package", 0x53fa3f, package_rva,
                     reinterpret_cast<std::uintptr_t>(observe<Source::incoming>)),
        replace_call("invalidate diagnostic replay capture", 0x53fbb3, package_rva,
                     reinterpret_cast<std::uintptr_t>(observe<Source::diagnostic>)),
        replace_call("observe local replay drop", 0x559a38, package_rva,
                     reinterpret_cast<std::uintptr_t>(observe<Source::drop>)),
        replace_call("verify replay packets before native compression", 0x552ce9, file_write_rva,
                     reinterpret_cast<std::uintptr_t>(verify_compression)),
    };
}

}
