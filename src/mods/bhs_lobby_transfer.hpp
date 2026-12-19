#pragma once

#include "mods/replay_archive.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rf::mods::bhs_lobby_transfer {

// A lobby adapter can reserve this namespace without passing its packets to the game.
bool is_transfer_packet(std::span<const std::uint8_t> packet) noexcept;

inline constexpr std::size_t chunk_size = 1000;

struct Offer {
    std::uint64_t revision{};
    std::uint32_t size{};
    // SHA-256 of the entire serialized BHS bundle, including the root order.
    std::string manifest_sha256;
    bool operator==(const Offer&) const = default;
};

std::optional<Offer> make_offer(std::uint64_t revision, std::span<const std::uint8_t> bundle_bytes);
std::vector<std::uint8_t> encode_offer(const Offer& offer);
std::optional<Offer> decode_offer(std::span<const std::uint8_t> packet);

// Use the encoded bundle supplied to make_offer. The final chunk can be shorter.
std::vector<std::uint8_t> encode_chunk(const Offer& offer, std::uint32_t offset,
                                       std::span<const std::uint8_t> bundle_bytes);

enum class ReceiveResult { ignored, receiving, complete, rejected };

class Receiver {
public:
    // Select only the current authenticated owner's offer for this lobby. An identical
    // offer is idempotent while its transfer is active. Clear it when the session changes.
    bool expect(std::string lobby, std::string owner, Offer offer);
    void reset() noexcept;
    ReceiveResult receive(std::string_view lobby, std::string_view sender,
                          std::span<const std::uint8_t> packet);
    const replay_archive::BhsBundle* bundle() const noexcept { return bundle_ ? &*bundle_ : nullptr; }
    std::vector<std::uint8_t> take_verified_bytes() noexcept;

private:
    std::string lobby_, owner_;
    Offer offer_;
    std::vector<std::uint8_t> bytes_;
    std::optional<replay_archive::BhsBundle> bundle_;
};

}
