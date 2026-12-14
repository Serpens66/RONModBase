#include "command_framing.hpp"

#include <algorithm>
#include <bit>
#include <cstring>

namespace rf::command_framing {
namespace {

static_assert(std::endian::native == std::endian::little);

constexpr std::uint8_t group = 0x00;
constexpr std::uint8_t spline = 0x33;
constexpr std::uint8_t chat = 0x44;
constexpr std::uint8_t rename_city = 0x4b;
constexpr std::uint8_t ungraceful_drop = 0x50;

// CommandPackage::process has one entry for each opcode 00..51. Zero marks a
// variable length. The 521-byte ConsoleCmd cannot fit in a native package.
constexpr std::array<std::uint16_t, 82> stock_sizes{
     0, 1, 5, 13, 17, 13, 17, 22, 26, 10, 10, 25, 1, 1, 5, 9,
    13, 21, 9, 9, 13, 5, 17, 21, 9, 25, 17, 1, 25, 1, 13, 13,
     9, 9, 25, 1, 1, 13, 13, 9, 9, 9, 9, 17, 17, 17, 13, 13,
    15, 11, 9, 0, 5, 1, 1, 1, 5, 65, 6, 5, 5, 5, 1, 1,
     1, 5, 5, 17, 0, 9, 5, 7, 10, 33, 11, 53, 2, 2, 521, 9,
     3, 2,
};

template<class T>
T read(std::span<const std::uint8_t> bytes, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}

bool terminated_utf16(std::span<const std::uint8_t> text) noexcept {
    for (std::size_t offset = 0; offset + 1 < text.size(); offset += 2)
        if (read<std::uint16_t>(text, offset) == 0) return true;
    return false;
}

std::size_t padding_size(Padding padding, std::uint32_t& seed) noexcept {
    if (padding == Padding::none) return 0;
    if (padding == Padding::cbp_alpha11) {
        seed = seed * 69069u + 1u;
        // The native padding call uses [0, 2). CBP scales the high word.
        return seed >> 31;
    }
    seed = seed * 0x19660du + 0x3c6ef35fu;
    if (padding == Padding::vanilla) return ((seed & 0xffffu) * 2u) >> 16;
    const auto mixed = (seed >> 16) ^ seed;
    return static_cast<std::size_t>((std::uint64_t{mixed} * 2) >> 32);
}

constexpr bool valid_padding(Padding padding) noexcept {
    return padding == Padding::none || is_network_padding(padding);
}

bool same_schema(host_commands::Schema left, host_commands::Schema right) noexcept {
    return left.kind == right.kind && left.version == right.version;
}

bool validates(const HostRecord& record, std::span<const host_commands::Registration> installed) noexcept {
    const auto handler = std::ranges::find_if(installed, [&](const auto& entry) {
        return same_schema({entry.kind, entry.version}, record.schema);
    });
    return handler != installed.end() && handler->has_handler() && handler->has_validator() && handler->validates(record.body);
}

std::span<const std::uint8_t> packet_plaintext(std::span<const std::uint8_t> wire, PacketFormat format,
                                               std::span<std::uint8_t> copy) noexcept {
    // DropControl records this short package locally before network encoding.
    const bool native_drop = format.encoding == Encoding::network_recording && !wire.empty() &&
        wire.size() <= 4 && wire.front() == ungraceful_drop;
    if (format.encoding == Encoding::plaintext || native_drop) return wire;
    std::ranges::copy(wire, copy.begin());
    const auto key = static_cast<std::uint16_t>(format.seed >> 8);
    for (std::size_t i = 0; i + 1 < wire.size(); i += 2) {
        copy[i] ^= static_cast<std::uint8_t>(key);
        copy[i + 1] ^= static_cast<std::uint8_t>(key >> 8);
    }
    return copy.first(wire.size());
}

std::size_t checked_record_size(std::span<const std::uint8_t> bytes,
                               std::span<const host_commands::Registration> installed,
                               std::span<const host_commands::Schema> declared) noexcept {
    if (bytes.front() != host_commands::opcode) return stock_record_size(bytes);
    const auto record = host_record(bytes);
    return record && validates(*record, installed) &&
        std::ranges::any_of(declared, [&](auto schema) { return same_schema(schema, record->schema); })
        ? record->size() : 0;
}

}

std::size_t stock_record_size(std::span<const std::uint8_t> bytes) noexcept {
    if (bytes.empty() || bytes.front() >= stock_sizes.size()) return 0;
    const auto opcode = bytes.front();
    std::size_t size = stock_sizes[opcode];
    switch (opcode) {
    case group:
        if (bytes.size() < 3 || bytes[1] > 128) return 0;
        size = 3 + 2 * bytes[1];
        break;
    case spline:
        if (bytes.size() < 6) return 0;
        size = 6 + 8 * read<std::uint16_t>(bytes, 4);
        break;
    case chat: {
        if (bytes.size() < 19) return 0;
        const auto length = read<std::uint32_t>(bytes, 13);
        if (length > (packet_capacity - 19) / 2) return 0;
        size = 19 + 2 * length;
        if (size > bytes.size() || !terminated_utf16(bytes.subspan(17, size - 17))) return 0;
        break;
    }
    case rename_city:
        if (size > bytes.size() || !terminated_utf16(bytes.first(size).subspan(9))) return 0;
        break;
    }
    return size <= bytes.size() && size <= packet_capacity ? size : 0;
}

std::optional<HostRecord> host_record(std::span<const std::uint8_t> bytes) noexcept {
    if (bytes.size() < host_commands::header_size || bytes.front() != host_commands::opcode) return std::nullopt;
    const auto size = read<std::uint16_t>(bytes, 1);
    if (size < host_commands::header_size || size > bytes.size() || size > packet_capacity || !bytes[3] || !bytes[4])
        return std::nullopt;
    return HostRecord{{bytes[4], bytes[3]}, bytes.first(size).subspan(host_commands::header_size)};
}

bool validate_packet(std::span<const std::uint8_t> wire, PacketFormat format,
                     std::span<const host_commands::Registration> installed,
                     std::span<const host_commands::Schema> declared) noexcept {
    if (wire.size() > packet_capacity || !valid_padding(format.padding)) return false;
    std::array<std::uint8_t, packet_capacity> copy;
    wire = packet_plaintext(wire, format, copy);
    while (!wire.empty()) {
        const auto size = checked_record_size(wire, installed, declared);
        const auto frame = size + padding_size(format.padding, format.seed);
        if (!size || frame > wire.size()) return false;
        wire = wire.subspan(frame);
    }
    return true;
}

std::optional<RecordedSchemas> recorded_schemas(std::span<const std::uint8_t> wire, PacketFormat format,
                                               std::span<const host_commands::Registration> installed) noexcept {
    if (wire.size() > packet_capacity || !valid_padding(format.padding)) return std::nullopt;
    std::array<std::uint8_t, packet_capacity> copy;
    wire = packet_plaintext(wire, format, copy);
    RecordedSchemas result{};
    while (!wire.empty()) {
        auto size = stock_record_size(wire);
        if (wire.front() == host_commands::opcode) {
            const auto record = host_record(wire);
            if (!record || !validates(*record, installed)) return std::nullopt;
            result.entries[result.count++] = record->schema;
            size = record->size();
        }
        const auto frame = size + padding_size(format.padding, format.seed);
        if (!size || frame > wire.size()) return std::nullopt;
        wire = wire.subspan(frame);
    }
    return result;
}

std::optional<std::size_t> prepare_network_send(std::span<std::uint8_t> buffer, std::size_t recorded_size,
                     PacketFormat recorded, Padding live_padding, std::uint32_t live_seed,
                     std::span<const host_commands::Registration> installed,
                     std::span<const host_commands::Schema> declared) noexcept {
    if (recorded_size > buffer.size() || recorded_size > packet_capacity ||
        !valid_padding(recorded.padding) || !is_network_padding(live_padding))
        return std::nullopt;
    if (recorded.encoding == Encoding::network_recording &&
        (recorded.padding != live_padding || recorded.seed != live_seed))
        return std::nullopt;

    std::array<std::uint8_t, packet_capacity> decoded;
    auto remaining = packet_plaintext(buffer.first(recorded_size), recorded, decoded);
    std::array<std::uint8_t, packet_capacity> outgoing;
    const auto capacity = std::min(buffer.size(), outgoing.size());
    std::size_t written = 0;
    auto padding_seed = live_seed;
    while (!remaining.empty()) {
        const auto size = checked_record_size(remaining, installed, declared);
        const auto input_padding = padding_size(recorded.padding, recorded.seed);
        const auto output_padding = padding_size(live_padding, padding_seed);
        if (!size || size + input_padding > remaining.size() || size + output_padding > capacity - written)
            return std::nullopt;
        std::ranges::copy(remaining.first(size), outgoing.begin() + written);
        written += size;
        if (output_padding) outgoing[written++] = input_padding ? remaining[size] : 0;
        remaining = remaining.subspan(size + input_padding);
    }

    // Some native replay receivers treat a short wire packet starting with 0x50
    // as a local drop and skip XOR. Such a wire packet must decode the same way
    // with or without that exception before we pass it to the native sender.
    const auto key = static_cast<std::uint16_t>(live_seed >> 8);
    if (written >= 2 && written <= 4 && key &&
        (outgoing.front() ^ static_cast<std::uint8_t>(key)) == ungraceful_drop)
        return std::nullopt;
    std::ranges::copy(std::span{outgoing}.first(written), buffer.begin());
    return written;
}

}
