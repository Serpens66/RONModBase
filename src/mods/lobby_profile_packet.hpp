#pragma once

#include <array>
#include <string>
#include <string_view>

namespace rf::mods::lobby_profile_packet {

inline constexpr std::array keys{"rmb_profile1_0", "rmb_profile1_1", "rmb_profile1_2"};
inline constexpr std::size_t chunk_size = 990;
using Chunks = std::array<std::string, keys.size()>;

struct Offer {
    std::string required, full;
};

inline bool valid(std::string_view value) {
    return value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") == value.npos;
}

// The first property binds the exact concatenation to the current host challenge.
// Neither incomplete cache updates nor chunks from an earlier round are usable.
inline Chunks encode(std::string_view binding, std::string_view required, std::string_view full, auto hash) {
    Chunks chunks;
    if (required.empty() || required.size() > 2850 || full.size() > 2850 - required.size() ||
        !valid(required) || !valid(full)) return chunks;
    const auto body = std::string(required) + "." + std::string(full);
    auto packet = hash(std::string(binding) + body) + body;
    for (std::size_t i = 0; i * chunk_size < packet.size(); ++i)
        chunks.at(i) = packet.substr(i * chunk_size, chunk_size);
    return chunks;
}

inline Offer decode(std::string_view binding, const Chunks& chunks, auto hash) {
    std::string packet;
    for (const auto& chunk : chunks) {
        if (chunk.size() > chunk_size || (!chunk.empty() && packet.size() % chunk_size)) return {};
        packet += chunk;
    }
    if (packet.size() < 66 || packet.size() > 2915) return {};
    const auto body = packet.substr(64);
    if (packet.substr(0, 64) != hash(std::string(binding) + body)) return {};
    const auto dot = body.find('.');
    if (dot == 0 || dot == body.npos) return {};
    Offer offer{body.substr(0, dot), body.substr(dot + 1)};
    if (!valid(offer.required) || !valid(offer.full)) return {};
    return offer;
}
}
