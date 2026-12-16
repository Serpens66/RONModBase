#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <filesystem>
// Additive static-SDK capability; older consumers still build for Stock.
#define RONMODBASE_EE2024_LAA_IDENTITY_V1 1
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
inline constexpr auto ee2024_laa_hash = "75d9b49109d5eefe8ab9d73dc53f44f0e193c445b63c5b2e8e11ed9b90a6ef41";
inline constexpr auto ee2024_guid = "51d4f219-61c6-4f84-9d5b-c3361b0d291f";
}
