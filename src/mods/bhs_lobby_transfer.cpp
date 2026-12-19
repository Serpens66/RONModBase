#include "bhs_lobby_transfer.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace rf::mods::bhs_lobby_transfer {
namespace {

constexpr std::array<std::uint8_t, 6> marker{'R', 'M', 'B', 'B', 'H', 'S'};
constexpr std::uint8_t version = 1;
constexpr std::uint8_t offer_type = 1;
constexpr std::uint8_t chunk_type = 2;
constexpr std::size_t revision_offset = marker.size() + 2;
constexpr std::size_t value_offset = revision_offset + sizeof(std::uint64_t);
constexpr std::size_t header_size = value_offset + sizeof(std::uint32_t);
constexpr std::size_t digest_length = 64;

bool valid(const Offer& offer) noexcept {
    return offer.revision && offer.size && offer.size <= replay_archive::max_bhs_bundle_size &&
        offer.manifest_sha256.size() == digest_length &&
        offer.manifest_sha256.find_first_not_of("0123456789abcdef") == std::string::npos;
}

bool packet_type(std::span<const std::uint8_t> packet, std::uint8_t type) noexcept {
    return packet.size() >= revision_offset && is_transfer_packet(packet) &&
        packet[marker.size()] == version && packet[marker.size() + 1] == type;
}

template<typename T>
void append_number(std::vector<std::uint8_t>& packet, T value) {
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        packet.push_back(static_cast<std::uint8_t>(value));
        value >>= 8;
    }
}

template<typename T>
T read_number(std::span<const std::uint8_t> packet, std::size_t offset) noexcept {
    T value = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i)
        value |= static_cast<T>(packet[offset + i]) << (8 * i);
    return value;
}

std::vector<std::uint8_t> header(std::uint8_t type, std::uint64_t revision, std::uint32_t value,
                                 std::size_t payload_size) {
    std::vector<std::uint8_t> packet;
    packet.reserve(header_size + payload_size);
    packet.insert(packet.end(), marker.begin(), marker.end());
    packet.push_back(version);
    packet.push_back(type);
    append_number(packet, revision);
    append_number(packet, value);
    return packet;
}

}

bool is_transfer_packet(std::span<const std::uint8_t> packet) noexcept {
    return packet.size() >= marker.size() && std::ranges::equal(packet.first(marker.size()), marker);
}

std::optional<Offer> make_offer(std::uint64_t revision, std::span<const std::uint8_t> bundle_bytes) {
    if (!revision || bundle_bytes.empty() || bundle_bytes.size() > replay_archive::max_bhs_bundle_size)
        return std::nullopt;
    return Offer{revision, static_cast<std::uint32_t>(bundle_bytes.size()), sha256(bundle_bytes)};
}

std::vector<std::uint8_t> encode_offer(const Offer& offer) {
    if (!valid(offer)) return {};
    auto packet = header(offer_type, offer.revision, offer.size, digest_length);
    packet.insert(packet.end(), offer.manifest_sha256.begin(), offer.manifest_sha256.end());
    return packet;
}

std::optional<Offer> decode_offer(std::span<const std::uint8_t> packet) {
    if (packet.size() != header_size + digest_length || !packet_type(packet, offer_type)) return std::nullopt;
    Offer offer{read_number<std::uint64_t>(packet, revision_offset), read_number<std::uint32_t>(packet, value_offset),
                {reinterpret_cast<const char*>(packet.data() + header_size), digest_length}};
    if (!valid(offer)) return std::nullopt;
    return offer;
}

std::vector<std::uint8_t> encode_chunk(const Offer& offer, std::uint32_t offset,
                                      std::span<const std::uint8_t> bundle_bytes) {
    if (!valid(offer) || bundle_bytes.size() != offer.size || offset >= offer.size || offset % chunk_size)
        return {};
    const auto payload = bundle_bytes.subspan(offset, std::min<std::size_t>(chunk_size, offer.size - offset));
    auto packet = header(chunk_type, offer.revision, offset, payload.size());
    packet.insert(packet.end(), payload.begin(), payload.end());
    return packet;
}

bool Receiver::expect(std::string lobby, std::string owner, Offer offer) {
    if (lobby_ == lobby && owner_ == owner && offer_ == offer && valid(offer_)) return true;
    reset();
    if (lobby.empty() || owner.empty() || !valid(offer)) return false;
    lobby_ = std::move(lobby);
    owner_ = std::move(owner);
    offer_ = std::move(offer);
    return true;
}

void Receiver::reset() noexcept {
    lobby_.clear();
    owner_.clear();
    offer_ = {};
    std::vector<std::uint8_t>().swap(bytes_);
    bundle_.reset();
}

std::vector<std::uint8_t> Receiver::take_verified_bytes() noexcept {
    if (!bundle_) return {};
    auto verified = std::move(bytes_);
    reset();
    return verified;
}

ReceiveResult Receiver::receive(std::string_view lobby, std::string_view sender,
                                std::span<const std::uint8_t> packet) {
    if (!offer_.revision || bundle_ || lobby != lobby_ || sender != owner_ ||
        packet.size() < value_offset || !packet_type(packet, chunk_type) ||
        read_number<std::uint64_t>(packet, revision_offset) != offer_.revision)
        return ReceiveResult::ignored;

    const auto reject = [this] {
        reset();
        return ReceiveResult::rejected;
    };
    const auto offset = bytes_.size();
    const auto count = std::min<std::size_t>(chunk_size, offer_.size - offset);
    if (!count || packet.size() != header_size + count || read_number<std::uint32_t>(packet, value_offset) != offset)
        return reject();

    try {
        if (bytes_.empty()) bytes_.reserve(offer_.size);
        bytes_.insert(bytes_.end(), packet.begin() + header_size, packet.end());
        if (bytes_.size() < offer_.size) return ReceiveResult::receiving;
        if (sha256(bytes_) != offer_.manifest_sha256) return reject();
        auto bundle = replay_archive::decode_bhs_bundle(bytes_);
        if (!bundle) return reject();
        bundle_ = std::move(bundle);
        return ReceiveResult::complete;
    } catch (...) {
        return reject();
    }
}

}
