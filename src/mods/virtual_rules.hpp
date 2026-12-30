#pragma once
#include "mod_settings_deploy.hpp"
#include "core/platform.hpp"
#include <memory>

namespace rf::mod_settings {
struct VirtualFile;
enum class PilotMode { off, observe, solo };
struct VirtualRules {
    PilotMode mode{};
    std::filesystem::path game, package, source;
    std::string digest, input_hash;
    std::shared_ptr<const VirtualFile> output;

    bool matches(const std::filesystem::path& resolved) const;
    void verify_source() const;
};

PilotMode pilot_mode();
std::filesystem::path pilot_package();
std::filesystem::path pilot_presets(const std::filesystem::path& profile);
bool pilot_editor(const std::filesystem::path& package);
VirtualRules prepare_virtual_rules(PilotMode mode, const std::filesystem::path& game,
    const std::filesystem::path& package, const std::filesystem::path& presets,
    const std::filesystem::path& cache, const Values* preview = nullptr);
VirtualRules pilot_snapshot(const std::filesystem::path& game, const std::filesystem::path& profile,
                            const Values* preview = nullptr);
void pilot_launch(const std::filesystem::path& game, const std::filesystem::path& profile, bool safe, Log& log);

// Private contract between the shipped mod_content component and the final XML path owner.
using FinalRules = const wchar_t* (__stdcall*)(const wchar_t* resolved) noexcept;
inline constexpr auto final_export = "RoNModBaseSoloRulesV1";
}
