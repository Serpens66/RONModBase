#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace rf::replay_header {

struct PackageSelection {
    std::uint64_t id{};
    std::wstring directory;
    // The native serializer uses this ID for an installation-directory match.
    static constexpr std::uint64_t local_id = UINT64_MAX;
};

struct Selection {
    std::wstring scenario_script;
    std::wstring scenario_path;
    PackageSelection scenario;
    PackageSelection game;
    std::uint8_t map_style{};
    std::uint8_t map_size_slot{};
};

// Reads only the title, seats and selections from the uncompressed native
// EE 2024 prefix. The paths are recorded strings and are never opened here.
std::optional<Selection> read_selection(std::span<const std::uint8_t> bytes);
using ReadPrefix = bool (*)(void* source, std::span<std::uint8_t> output) noexcept;
struct WorldStart {
    // The writer can run before world initialization, leaving a zero count.
    std::uint32_t object_count{};
    bool starts_from_save{};
    bool half_world{};
    bool alternate_start{};
    std::uint8_t map_style{};
    std::uint8_t map_size_slot{};
};

// A world start is optional so metadata-only callers can retain the original GameInfo prefix length.
std::optional<Selection> read_selection(void* source, ReadPrefix read, WorldStart* start = nullptr);

// Reads through the saved-game name without consuming the optional save or command data.
std::optional<WorldStart> read_world_start(std::span<const std::uint8_t> bytes);

}
