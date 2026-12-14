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
};

// Reads only the title, seats and selections from the uncompressed native
// EE 2024 prefix. The paths are recorded strings and are never opened here.
std::optional<Selection> read_selection(std::span<const std::uint8_t> bytes);
using ReadPrefix = bool (*)(void* source, std::span<std::uint8_t> output) noexcept;
std::optional<Selection> read_selection(void* source, ReadPrefix read);

}
