#include "mods/artifact_sidecar.hpp"
#include "mods/replay_archive.hpp"
#include "core/platform.hpp"
#include <algorithm>
#include <exception>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <iterator>
#include <utility>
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

rf::Handle new_file(const fs::path& path) {
    rf::Handle handle(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    check(static_cast<bool>(handle), "Could not create unpublished replay fixture");
    return handle;
}

void verify_cbp_command_framing() {
    namespace framing = rf::command_framing;
    using framing::Encoding;
    using framing::Padding;
    constexpr std::uint32_t seed = 0x5100;
    // The audited CBP generator yields 0, 1, 0, 1 padding bytes for this seed.
    // 0xff is not a valid stock command and makes a misplaced pad observable.
    const std::array<std::uint8_t, 6> plaintext{0x0c, 0x0c, 0xff, 0x0c, 0x0c, 0xff};
    constexpr framing::PacketFormat cbp_plain{Encoding::plaintext, Padding::cbp_alpha11, seed};
    check(framing::validate_packet(plaintext, cbp_plain, {}, {}) &&
          !framing::validate_packet(plaintext, {Encoding::plaintext, Padding::vanilla, seed}, {}, {}) &&
          !framing::validate_packet(plaintext, {Encoding::plaintext, Padding::mixed_multiply_high, seed}, {}, {}),
          "CBP and stock RNG modes did not distinguish record boundaries");

    // Protect the complete words in the same native wire representation.
    const std::array<std::uint8_t, 6> wire{0x5d, 0x0c, 0xae, 0x0c, 0x5d, 0xff};
    constexpr framing::PacketFormat cbp_wire{Encoding::network_recording, Padding::cbp_alpha11, seed};
    check(framing::recorded_schemas(wire, cbp_wire, {}).has_value(),
          "CBP network recording did not validate before publication");

    auto outgoing = wire;
    check(!framing::prepare_network_send(outgoing, outgoing.size(), cbp_wire, Padding::vanilla, seed, {}, {}) &&
          outgoing == wire &&
          !framing::prepare_network_send(outgoing, outgoing.size(), cbp_wire, Padding::cbp_alpha11, seed + 1, {}, {}) &&
          outgoing == wire,
          "Replay sending accepted a mismatched live RNG mode or seed");
    check(framing::prepare_network_send(outgoing, outgoing.size(), cbp_wire, Padding::cbp_alpha11, seed, {}, {}) ==
          plaintext.size() && outgoing == plaintext,
          "CBP replay sending did not restore the padded plaintext for the native sender");

    std::array<std::uint8_t, 6> from_solo{0x0c, 0x0c, 0x0c, 0x0c};
    constexpr framing::PacketFormat solo{Encoding::plaintext, Padding::none, 0};
    check(framing::prepare_network_send(from_solo, 4, solo, Padding::cbp_alpha11, seed, {}, {}) == plaintext.size() &&
          (from_solo == std::array<std::uint8_t, 6>{0x0c, 0x0c, 0, 0x0c, 0x0c, 0}),
          "Solo forwarding did not generate the live CBP pad sequence");
    namespace host = rf::host_commands;
    constexpr std::array<std::uint8_t, 1> body{0x42};
    const auto handler = +[](const host::Context&, std::span<const std::uint8_t>) noexcept -> bool {
        std::terminate();
    };
    const auto validator = +[](std::span<const std::uint8_t> bytes) noexcept {
        return bytes.size() == 1 && bytes.front() == 0x42;
    };
    const std::array installed{host::Registration{3, 1, handler, validator}};
    const std::array declared{host::Schema{3, 1}};
    constexpr auto host_size = host::header_size + body.size();
    std::array<std::uint8_t, host_size + 5> host_packet{0x0c};
    check(host::encode(3, 1, body, std::span{host_packet}.subspan(1)) == host_size,
          "Could not encode the fixture's registered command");
    host_packet[host_size + 1] = 0xff;
    host_packet[host_size + 2] = 0x0c;
    host_packet[host_size + 3] = 0x0c;
    host_packet[host_size + 4] = 0xff;
    const auto recorded = framing::recorded_schemas(host_packet, cbp_plain, installed);
    check(recorded && recorded->count == 1 && recorded->entries[0].kind == 3 && recorded->entries[0].version == 1 &&
          framing::validate_packet(host_packet, cbp_plain, installed, declared) &&
          !framing::validate_packet(host_packet, cbp_plain, installed, {}),
          "CBP framing did not discover and gate the registered command at its record boundary");
    check(!framing::validate_packet(plaintext, {Encoding::plaintext, static_cast<Padding>(255), seed}, {}, {}),
          "Unknown padding identifiers must fail closed");
}

void verify_replay_admission(const fs::path& directory) {
    namespace replay = rf::replay_archive;
    const std::string executable(64, 'a'), simulation(64, 'b'), other(64, 'c');
    const replay::Session recorded{executable, simulation};
    using rf::command_framing::Encoding;
    using rf::command_framing::Padding;
    constexpr rf::command_framing::PacketFormat format{Encoding::network_recording, Padding::mixed_multiply_high,
                                                       0x12345678};
    const auto recording = directory / L"Source.rcx";
    const auto archive = directory / L"Archive.ronreplay";
    const auto copied = directory / L"Staged.rcx";
    const auto damaged = directory / L"Damaged.ronreplay";
    std::string native_bytes(100000, '\0');
    for (std::size_t i = 0; i < native_bytes.size(); ++i)
        native_bytes[i] = static_cast<char>(i % 251);
    write(recording, native_bytes);
    const auto handler = +[](const rf::host_commands::Context&, std::span<const std::uint8_t>) noexcept { return true; };
    const auto validate = +[](std::span<const std::uint8_t>) noexcept { return true; };
    const std::array installed{rf::host_commands::Registration{1, 1, handler, validate},
                               rf::host_commands::Registration{1, 2, handler, validate},
                               rf::host_commands::Registration{2, 1, handler, validate}};
    const std::array required{replay::Schema{2, 1}, replay::Schema{1, 2}};
    check(replay::admit(recording, recorded, installed) == std::unexpected(replay::Rejection::not_archive),
          "A native replay was classified as a RONModBase archive");
    {
        const auto output = new_file(archive);
        replay::write(recording, output.get(), recorded, required, format);
    }
    const auto renamed = directory / L"Renamed.rcx";
    fs::copy_file(archive, renamed);

    check(replay::admit(renamed, {other, simulation}, installed) == std::unexpected(replay::Rejection::different_executable) &&
          replay::admit(renamed, {executable, other}, installed) == std::unexpected(replay::Rejection::different_simulation),
          "Replay compatibility fields must still apply after a rename");
    auto missing = installed;
    missing[1].handler = nullptr;
    check(replay::admit(renamed, recorded, missing) == std::unexpected(replay::Rejection::unsupported_command),
          "A version entry with no registered handler admitted an extended replay");
    missing = installed;
    missing[1].validate_body = nullptr;
    check(replay::admit(renamed, recorded, missing) == std::unexpected(replay::Rejection::unsupported_command),
          "An extended replay was admitted without a pure body validator");
    auto playback = replay::admit(renamed, recorded, installed);
    check(playback.has_value() && playback->required_schemas().size() == 2 &&
          playback->required_schemas().front().kind == 1 && playback->required_schemas().front().version == 2,
          "Replay archive did not publish its canonical required schema list");
    check(playback->packet_format() == format && playback->manifest_sha256().size() == 64,
          "The recorded packet format did not round-trip");
    const auto other_format = directory / L"OtherFormat.ronreplay";
    {
        const auto output = new_file(other_format);
        replay::write(recording, output.get(), recorded, required, {Encoding::network_recording, Padding::vanilla, format.seed});
    }
    const auto other_playback = replay::admit(other_format, recorded, installed);
    check(other_playback && other_playback->manifest_sha256() != playback->manifest_sha256(),
          "Changing the packet format did not change replay agreement identity");
    const auto cbp_archive = directory / L"CBPAlpha11.ronreplay";
    constexpr rf::command_framing::PacketFormat cbp_format{
        Encoding::network_recording, Padding::cbp_alpha11, format.seed};
    {
        const auto output = new_file(cbp_archive);
        replay::write(recording, output.get(), recorded, required, cbp_format);
    }
    const auto cbp_playback = replay::admit(cbp_archive, recorded, installed);
    check(cbp_playback && cbp_playback->packet_format() == cbp_format &&
          cbp_playback->manifest_sha256() != playback->manifest_sha256() &&
          cbp_playback->manifest_sha256() != other_playback->manifest_sha256(),
          "CBP padding mode did not round-trip as a distinct replay identity");
    const auto bound_archive = directory / L"SelectedPackages.ronreplay";
    {
        const auto output = new_file(bound_archive);
        replay::write(recording, output.get(), {executable, simulation, other}, required, format);
    }
    {
        const auto bound = replay::admit(bound_archive, recorded, installed);
        check(bound && bound->selected_packages_sha256() == other &&
              bound->manifest_sha256() != playback->manifest_sha256() && playback->selected_packages_sha256().empty(),
              "An explicit package digest did not round-trip or bind the replay manifest");
    }
    {
        auto changed = rf::read_file(bound_archive);
        changed[218] ^= 1; // First byte of the v3 package digest.
        write(damaged, {reinterpret_cast<const char*>(changed.data()), changed.size()});
        check(replay::admit(damaged, recorded, installed) == std::unexpected(replay::Rejection::invalid_archive),
              "Changed package binding passed archive admission");
    }
    const auto inputs_archive = directory / L"ObservedInputs.ronreplay";
    const std::array expected_inputs{replay::ObservedInput{RF_MOD_SCENARIO_READ, 120, 0, std::string(64, 'd')},
                                     replay::ObservedInput{RF_MOD_BHS_READ, 54, 0, std::string(64, 'e')},
                                     replay::ObservedInput{RF_MOD_BHS_READ, 20, 7, std::string(64, 'f')}};
    {
        const auto output = new_file(inputs_archive);
        replay::write(recording, output.get(), {executable, simulation, other, expected_inputs}, required, format);
    }
    const auto requires_inputs = replay::admit(inputs_archive, recorded, installed);
    check(requires_inputs == std::unexpected(replay::Rejection::unchecked_gameplay_inputs),
          "An archive with mandatory input checks admitted a caller without one");
    auto available_inputs = expected_inputs;
    const replay::GameplayInputCheck compare_inputs{&available_inputs,
        [](void* context, std::span<const replay::ObservedInput> recorded_inputs) {
            return std::ranges::equal(*static_cast<decltype(available_inputs)*>(context), recorded_inputs);
        }};
    const auto checked = replay::admit(inputs_archive, recorded, installed, {}, compare_inputs);
    check(checked && std::ranges::equal(checked->required_inputs(), expected_inputs) &&
          checked->selected_packages_sha256() == other && checked->manifest_sha256() != playback->manifest_sha256(),
          "Replay input source, order, packet boundary and checksum did not round-trip");
    const auto inputs_stage = directory / L"InputsStaged.rcx";
    {
        const auto pinned = checked->stage(inputs_stage);
        check(pinned && rf::stable_file_sha256(inputs_stage) == rf::stable_file_sha256(recording),
              "Input manifest bytes leaked into the staged native replay");
    }
    std::swap(available_inputs[0], available_inputs[1]);
    check(replay::admit(inputs_archive, recorded, installed, {}, compare_inputs) ==
              std::unexpected(replay::Rejection::unchecked_gameplay_inputs),
          "Changed read order passed the input check");
    available_inputs = expected_inputs;
    ++available_inputs[2].after_packets;
    check(replay::admit(inputs_archive, recorded, installed, {}, compare_inputs) ==
              std::unexpected(replay::Rejection::unchecked_gameplay_inputs),
          "A shifted read boundary passed the input check");

    const auto layout_archive = directory / L"ExpandedObjects.ronreplay";
    rf::object_capacity::Layout expected_layout{15000, 3000};
    const replay::ObjectLayoutCheck compare_layout{&expected_layout,
        [](void* context, rf::object_capacity::Layout recorded_layout) {
            return recorded_layout == *static_cast<const rf::object_capacity::Layout*>(context);
        }};
    {
        const auto output = new_file(layout_archive);
        replay::write(recording, output.get(), {executable, simulation, other, {}, expected_layout}, {}, format);
    }
    check(replay::admit(layout_archive, recorded, {}) == std::unexpected(replay::Rejection::unchecked_object_layout),
          "An expanded replay with no registered commands still needs layout admission");
    const auto layout_playback = replay::admit(layout_archive, recorded, {}, {}, {},
                                               replay::ReadPurpose::playback, compare_layout);
    check(layout_playback && layout_playback->required_schemas().empty() &&
          layout_playback->object_layout() == expected_layout && !playback->object_layout(),
          "Both expanded limits must round-trip without affecting prior archives");
    const auto metadata = replay::admit(layout_archive, recorded, {}, {}, {}, replay::ReadPurpose::metadata);
    check(metadata && metadata->object_layout() == expected_layout, "Metadata must describe even a replay not admitted for playback");
    expected_layout = {14000, 4000};
    check(replay::admit(layout_archive, recorded, {}, {}, {}, replay::ReadPurpose::playback, compare_layout) ==
              std::unexpected(replay::Rejection::unchecked_object_layout),
          "An identical total with a different unit boundary must be refused");
    constexpr std::size_t layout_offset = 218 + 64 + 2;
    auto damaged_layout = rf::read_file(layout_archive);
    damaged_layout[layout_offset] = damaged_layout[layout_offset + 1] = 0;
    const auto layout_digest = rf::sha256(std::span(damaged_layout).first(layout_offset + 4));
    std::ranges::copy(layout_digest, damaged_layout.begin() + layout_offset + 4);
    write(damaged, {reinterpret_cast<const char*>(damaged_layout.data()), damaged_layout.size()});
    check(replay::admit(damaged, recorded, {}, {}, {}, replay::ReadPurpose::metadata) ==
              std::unexpected(replay::Rejection::invalid_archive),
          "An impossible partition must fail even with a valid manifest checksum");

    const auto map_archive = directory / L"GeneratedMap.ronreplay";
    rf::map_size_profiles::RecordedStart map_start{16, 6, 495};
    const replay::MapStartCheck compare_map{&map_start,
        [](void* context, const replay::Playback& verified, rf::map_size_profiles::RecordedStart actual) {
            return verified.selected_packages_sha256().size() == 64 &&
                actual == *static_cast<const rf::map_size_profiles::RecordedStart*>(context);
        }};
    {
        const auto output = new_file(map_archive);
        replay::write(recording, output.get(), {executable, simulation, other, {}, {}, map_start}, {}, format);
    }
    check(replay::admit(map_archive, recorded, {}) == std::unexpected(replay::Rejection::unchecked_map_start),
          "An archive with map size evidence must require an enforcing playback caller");
    const auto map_playback = replay::admit(map_archive, recorded, {}, {}, {}, replay::ReadPurpose::playback,
                                            {}, compare_map);
    check(map_playback && map_playback->map_start() == map_start && !map_playback->object_layout() &&
          map_playback->required_schemas().empty() && !layout_playback->map_start(),
          "The generated map size must round-trip without object metadata or command schemas");
    const auto map_metadata = replay::admit(map_archive, recorded, {}, {}, {}, replay::ReadPurpose::metadata);
    check(map_metadata && map_metadata->map_start() == map_start,
          "The metadata-only reader must describe a map before enforcing its playback");
    --map_start.slot;
    check(replay::admit(map_archive, recorded, {}, {}, {}, replay::ReadPurpose::playback, {}, compare_map) ==
              std::unexpected(replay::Rejection::unchecked_map_start),
          "An identical effective size with a different native slot must be rejected");
    ++map_start.slot;
    --map_start.side;
    check(replay::admit(map_archive, recorded, {}, {}, {}, replay::ReadPurpose::playback, {}, compare_map) ==
              std::unexpected(replay::Rejection::unchecked_map_start),
          "An identical slot with a different effective size must be rejected");
    ++map_start.side;

    const auto combined_archive = directory / L"GeneratedMapWithOtherEvidence.ronreplay";
    available_inputs = expected_inputs;
    expected_layout = {15000, 3000};
    {
        const auto output = new_file(combined_archive);
        replay::write(recording, output.get(),
                      {executable, simulation, other, expected_inputs, expected_layout, map_start}, required, format);
    }
    const auto combined = replay::admit(combined_archive, recorded, installed, {}, compare_inputs,
                                        replay::ReadPurpose::playback, compare_layout, compare_map);
    check(combined && combined->map_start() == map_start && combined->object_layout() == expected_layout &&
          std::ranges::equal(combined->required_inputs(), expected_inputs) && combined->required_schemas().size() == required.size(),
          "Version 6 must preserve all existing evidence alongside the generated map start");

    constexpr auto map_offset = layout_offset + 4;
    auto bad_map = rf::read_file(map_archive);
    for (const auto& [offset, value] : std::array{std::pair{map_offset, std::uint8_t{23}},
            std::pair{map_offset + 1, std::uint8_t{7}}, std::pair{map_offset + 3, std::uint8_t{0xff}}}) {
        const auto previous = std::exchange(bad_map[offset], value);
        const auto digest = rf::sha256(std::span(bad_map).first(map_offset + 4));
        std::ranges::copy(digest, bad_map.begin() + map_offset + 4);
        write(damaged, {reinterpret_cast<const char*>(bad_map.data()), bad_map.size()});
        check(replay::admit(damaged, recorded, {}, {}, {}, replay::ReadPurpose::metadata) ==
                  std::unexpected(replay::Rejection::invalid_archive),
              "Invalid generated map fields must be refused even with a valid manifest hash");
        bad_map[offset] = previous;
    }

    auto bad_inputs = rf::read_file(inputs_archive);
    constexpr std::size_t first_input = 218 + 64 + 2 + 2 * required.size();
    constexpr std::size_t record_bytes = 1 + 4 + 4 + 64;
    const auto seal_manifest = [&] {
        const auto bytes = first_input + expected_inputs.size() * record_bytes;
        const auto digest = rf::sha256(std::span(bad_inputs).first(bytes));
        std::ranges::copy(digest, bad_inputs.begin() + bytes);
        write(damaged, {reinterpret_cast<const char*>(bad_inputs.data()), bad_inputs.size()});
    };
    bad_inputs[first_input] = RF_MOD_XML_PARSED;
    seal_manifest();
    check(replay::admit(damaged, recorded, installed, {}, compare_inputs) ==
              std::unexpected(replay::Rejection::invalid_archive),
          "A manifest with an unsupported replay input source was accepted");
    bad_inputs[first_input] = RF_MOD_SCENARIO_READ;
    bad_inputs[first_input + 5] = 1;
    seal_manifest();
    check(replay::admit(damaged, recorded, installed, {}, compare_inputs) ==
              std::unexpected(replay::Rejection::invalid_archive),
          "A backwards packet boundary passed a valid manifest hash");
    bad_inputs[218 + 64] = 0xff;
    bad_inputs[218 + 64 + 1] = 0xff;
    seal_manifest();
    check(replay::admit(damaged, recorded, installed, {}, compare_inputs) ==
              std::unexpected(replay::Rejection::invalid_archive),
          "An oversized input count passed its header bound");

    {
        const rf::Handle changed(CreateFileW(renamed.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        check(!changed && GetLastError() == ERROR_SHARING_VIOLATION, "Admitted source was no longer pinned read-only");
        const auto pinned = playback->stage(copied);
        const rf::Handle changed_stage(CreateFileW(copied.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                                 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        check(pinned && !changed_stage && GetLastError() == ERROR_SHARING_VIOLATION,
              "The staged revision was writable before native playback");
        std::unique_ptr<FILE, decltype(&fclose)> native(_wfsopen(copied.c_str(), L"rb", _SH_DENYNO), fclose);
        check(native && fgetc(native.get()) == 0 && fgetc(native.get()) == 1,
              "A native-style read-only CRT open could not access the pinned payload");
    }
    check(rf::stable_file_sha256(copied) == rf::stable_file_sha256(recording),
          "The staged replay differs from the native bytes of the admitted revision");

    const auto data = rf::read_file(archive);
    auto changed = data;
    changed.back() ^= 1;
    write(damaged, {reinterpret_cast<const char*>(changed.data()), changed.size()});
    check(replay::admit(damaged, recorded, installed) == std::unexpected(replay::Rejection::invalid_archive),
          "Replay payload corruption passed admission");
    changed = data;
    changed[20] ^= 1; // First byte of the recorded executable digest.
    write(damaged, {reinterpret_cast<const char*>(changed.data()), changed.size()});
    check(replay::admit(damaged, recorded, installed) == std::unexpected(replay::Rejection::invalid_archive),
          "Changed compatibility metadata passed the manifest integrity check");
    changed = data;
    changed[214] ^= 1; // First byte of the packet seed.
    write(damaged, {reinterpret_cast<const char*>(changed.data()), changed.size()});
    check(replay::admit(damaged, recorded, installed) == std::unexpected(replay::Rejection::invalid_archive),
          "Changed packet seed passed the manifest integrity check");
    changed = data;
    changed[8] = 1;
    write(damaged, {reinterpret_cast<const char*>(changed.data()), 12});
    check(replay::admit(damaged, recorded, installed) == std::unexpected(replay::Rejection::unsupported_version),
          "A previous archive without a packet format was not rejected by version");
    write(damaged, {reinterpret_cast<const char*>(data.data()), data.size() - 1});
    check(replay::admit(damaged, recorded, installed) == std::unexpected(replay::Rejection::invalid_archive),
          "Truncated archive passed admission");

    const auto invalid_output = directory / L"Unpublished.ronreplay";
    {
        const auto output = new_file(invalid_output);
        const std::array duplicates{required.front(), required.front()};
        bool refused = false;
        try { replay::write(recording, output.get(), recorded, duplicates, format); }
        catch (const std::invalid_argument&) { refused = true; }
        check(refused, "Writer accepted duplicate command versions");
        refused = false;
        try { replay::write(recording, output.get(), recorded, required, {Encoding::network_words, Padding::none, 0}); }
        catch (const std::invalid_argument&) { refused = true; }
        check(refused, "Writer accepted a packet format unavailable to native recordings");
    }
    check(fs::file_size(invalid_output) == 0, "Writer emitted data before compatibility validation finished");

    constexpr char gzip[] = "\x1f\x8b\x08\x00\x00\x00\x00\x00\x00\x03"
                            "\x03\x00\x00\x00\x00\x00\x00\x00\x00\x00";
    const auto finished = directory / L"Finished.rcx";
    const auto finished_archive = directory / L"Finished.ronreplay";
    write(finished, {gzip, sizeof(gzip) - 1});
    const auto finished_revision = artifact_revision(finished);
    check(finished_revision.has_value(), "Could not read promoted revision");
    const auto closed_digest = rf::stable_file_sha256(finished);
    check(!replay::publish(finished, *finished_revision, {1, 0}, closed_digest, recorded, required, format),
          "Publication accepted a different native gzip footer");
    check(!replay::publish(finished, *finished_revision, {0, 0}, other, recorded, required, format),
          "Publication accepted a different compressed digest");
    check(!replay::publish(finished, *artifact_revision(recording), {0, 0}, closed_digest, recorded, required, format),
          "Publication accepted a different source revision");
    check(!fs::exists(finished_archive), "Failed validation left a published archive");
    check(replay::publish(finished, *finished_revision, {0, 0}, closed_digest, recorded, required, format),
          "Could not atomically publish the archive");
    check(!replay::publish(finished, *finished_revision, {0, 0}, closed_digest, recorded, required, format),
          "A repeated promotion overwrote the published archive");
    const auto completed = replay::admit(finished_archive, recorded, installed);
    check(completed && completed->required_schemas().size() == 2 && completed->packet_format() == format &&
          rf::stable_file_sha256(finished) == closed_digest,
          "Publication altered the source or lost the captured requirements");
    const auto normal = directory / L"Stock restored.rcx";
    check(replay::publish(finished, *finished_revision, {0, 0}, closed_digest, recorded, {}, format, normal) &&
          rf::stable_file_sha256(normal) == closed_digest,
          "The verified stock recording was not restored to its native name");
    check(!replay::publish(finished, *finished_revision, {0, 0}, closed_digest, recorded, {}, format, normal),
          "Stock publication overwrote an existing native replay");
    const auto hidden_original = directory / L"Extended original.rcx";
    auto extended = hidden_original;
    extended.replace_extension(L".ronreplay");
    check(replay::publish(finished, *finished_revision, {0, 0}, closed_digest, recorded, required, format, hidden_original) &&
          fs::exists(extended) && !fs::exists(hidden_original),
          "The extended recording appeared under the native replay name");
    const auto map_original = directory / L"Generated original.rcx";
    auto map_published = map_original;
    map_published.replace_extension(L".ronreplay");
    check(replay::publish(finished, *finished_revision, {0, 0}, closed_digest,
                          {executable, simulation, other, {}, {}, map_start}, {}, format, map_original) &&
          !fs::exists(map_original) &&
          replay::admit(map_published, recorded, {}) == std::unexpected(replay::Rejection::unchecked_map_start),
          "A recording with only the generated map requirement must publish as a checked archive");
    check(std::ranges::none_of(fs::directory_iterator(directory), [](const auto& entry) {
              return entry.path().filename().wstring().starts_with(L"Finished.ronreplay.tmp-");
          }), "Publication left an unpublished temporary file");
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

    verify_cbp_command_framing();
    verify_replay_admission(fixture.directory);
    std::cout << "Artifact sidecar identity and replay archive admission passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
