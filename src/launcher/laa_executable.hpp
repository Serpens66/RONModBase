#pragma once
#include "core/platform.hpp"
#include "game/ee2024/build.hpp"

namespace rf::launcher {
inline constexpr wchar_t laa_filename[] = L"riseofnations.ronmodbase-laa.exe";
struct PreparedLaaExecutable {
    std::filesystem::path path;
    BuildIdentity identity;
    bool created{};
    // Deny writes/deletion until the owned process has exited, including bootstrap.
    Handle source, executable;
};
PreparedLaaExecutable prepare_laa_executable(const std::filesystem::path& source);
PreparedLaaExecutable select_game_executable(const std::filesystem::path& source, bool large_address_aware);

namespace detail {
// Injectable only for standalone file fixtures; production always uses the pinned recipe.
struct LaaRecipe {
    std::string original_hash, derived_hash, guid;
    std::uint32_t age;
    std::uint64_t size;
    std::size_t coff_offset;
    std::uint16_t characteristics;
};
PreparedLaaExecutable prepare_laa_executable(const std::filesystem::path& source, const LaaRecipe& recipe);
PreparedLaaExecutable select_game_executable(const std::filesystem::path& source, bool large_address_aware,
    const LaaRecipe& recipe);
}
}
