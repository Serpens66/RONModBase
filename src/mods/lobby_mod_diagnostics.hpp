#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rf::mods::lobby_mod_diagnostics {

inline constexpr std::size_t max_chunks = 4;
inline constexpr std::size_t max_chunk_bytes = 650;

struct Entry {
    std::string id;
    std::string digest;
    bool operator==(const Entry&) const = default;
};

struct Inventory {
    std::vector<Entry> installed;
    std::vector<Entry> active;
    bool operator==(const Inventory&) const = default;
};

struct Packet {
    Inventory inventory;
    bool complete{};
};

enum class Change { missing_locally, missing_remotely, different, order };

struct Difference {
    std::string id;
    Change change;
    bool active;
    bool operator==(const Difference&) const = default;
};

// These are advisory properties. They never participate in a start decision.
// The caller binds them to the currently observed installation and session records.
std::vector<std::string> encode(std::string_view binding, const Inventory& inventory,
                                std::size_t limit = max_chunks);
// Pass slots in property order. An omitted or empty required slot invalidates the packet.
std::optional<Packet> decode(std::string_view binding, std::span<const std::string> chunks);
std::vector<Difference> compare(const Inventory& local, const Packet& peer);
// The lobby shows one actionable reason per mod. Keep the original differences
// for the detailed launcher log.
std::vector<Difference> lobby_summary(std::span<const Difference> differences);

}
