#pragma once

#include "host_commands.hpp"

#include <optional>

namespace rf::command_framing {

inline constexpr std::size_t packet_capacity = 512;

// Returns the native command size before padding, or zero if its complete frame
// is unavailable. This does not resolve simulation-dependent object references.
std::size_t stock_record_size(std::span<const std::uint8_t> bytes) noexcept;

struct HostRecord {
    host_commands::Schema schema;
    std::span<const std::uint8_t> body;
    std::size_t size() const noexcept { return host_commands::header_size + body.size(); }
};

std::optional<HostRecord> host_record(std::span<const std::uint8_t> bytes) noexcept;

enum class Encoding : std::uint8_t { plaintext = 0, network_words = 1, network_recording = 2 };
// These values are persisted in the replay archive header.
enum class Padding : std::uint8_t { none = 0, vanilla = 1, mixed_multiply_high = 2, cbp_alpha11 = 3 };

constexpr bool is_network_padding(Padding padding) noexcept {
    return padding == Padding::vanilla || padding == Padding::mixed_multiply_high ||
           padding == Padding::cbp_alpha11;
}

struct PacketFormat {
    Encoding encoding;
    Padding padding;
    std::uint32_t seed;
    bool operator==(const PacketFormat&) const = default;
};

// The caller provides the audited format of this recording, not an inferred one.
// Neither command handlers nor the game's random generator run during validation.
bool validate_packet(std::span<const std::uint8_t> wire, PacketFormat format,
                     std::span<const host_commands::Registration> installed,
                     std::span<const host_commands::Schema> declared) noexcept;

struct RecordedSchemas {
    std::array<host_commands::Schema, packet_capacity / host_commands::header_size> entries;
    std::size_t count{};
};

// Discovers the schemas present in one complete packet without running commands.
std::optional<RecordedSchemas> recorded_schemas(std::span<const std::uint8_t> wire, PacketFormat format,
                                               std::span<const host_commands::Registration> installed) noexcept;

// Prepares the plaintext package that CommandPackage::send will encode. Mutates
// the caller's payload only after every record and the output size are checked.
std::optional<std::size_t> prepare_network_send(std::span<std::uint8_t> buffer, std::size_t recorded_size,
                     PacketFormat recorded, Padding live_padding, std::uint32_t live_seed,
                     std::span<const host_commands::Registration> installed,
                     std::span<const host_commands::Schema> declared) noexcept;

}
