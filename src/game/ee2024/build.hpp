#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <filesystem>
namespace rf {
struct BuildIdentity {
    std::string sha256;
    std::string guid;
    std::uint32_t age{};
    std::uint16_t machine{};
    std::uint32_t image_size{};
    std::uint32_t entry_rva{};
};
BuildIdentity inspect_pe(std::span<const std::uint8_t> bytes);
BuildIdentity inspect_binary(const std::filesystem::path& path);
bool is_ee2024(const BuildIdentity& identity);
bool is_ee2024_graphics(const BuildIdentity& identity) noexcept;
bool is_ee2024_proxy(const BuildIdentity& identity) noexcept;
bool is_ee2024_net(const BuildIdentity& identity) noexcept;
inline constexpr auto ee2024_hash = "30478a44b577cb11ebcbbbf53d3e93ba02fd2aacf3bdefa6552c9b6449625079";
inline constexpr auto ee2024_guid = "51d4f219-61c6-4f84-9d5b-c3361b0d291f";
}
