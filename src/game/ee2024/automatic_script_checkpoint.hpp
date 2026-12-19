#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace rf::automatic_script_checkpoint {

inline constexpr std::uint32_t version = 1;
inline constexpr std::size_t payload_size = 64 * 1024;

struct Script {
    std::uint32_t file_index{};
    std::wstring name;
    bool run_while_paused{};

    bool operator==(const Script&) const = default;
};

struct State {
    std::vector<Script> before;
    std::vector<Script> after;
    std::vector<std::uint32_t> owned_indices;

    bool operator==(const State&) const = default;
};

// The full-size payload, including zero padding, participates in the simulation
// checksum. An empty State has a valid record distinct from an absent record.
// The writer canonicalizes the owned indices without changing dispatch order.
bool encode(const State& state, std::span<std::uint8_t> payload);

// The caller must validate the owned indices and each file-qualified name
// against the native registry restored from the same save before adoption.
std::optional<State> decode(std::span<const std::uint8_t> payload);

}
