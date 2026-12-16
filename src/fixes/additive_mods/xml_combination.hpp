#pragma once

#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rf::additive_mods {

struct XmlAlternative {
    std::wstring key;
    std::wstring label;
    std::vector<std::size_t> sources; // Index in the supplied merge order.
    bool present{true};
    bool patch_set{};
};

struct XmlConflict {
    std::wstring key;
    std::filesystem::path file;
    std::wstring field;
    std::vector<XmlAlternative> alternatives; // Index 0 is the original (or absence).
    std::size_t proposed{};
    std::size_t selected{};
    bool whole_file{};
    bool has_original{true};
    bool whole_section{};
};

using XmlCombinationChoices = std::map<std::wstring, std::wstring>;

struct XmlCombination {
    std::vector<XmlConflict> conflicts;
    std::map<std::filesystem::path, std::string> files;
    std::vector<std::string> native_features;
};

inline constexpr auto combination_asset_manifest = L"ronmodbase-combination-assets.xml";
bool valid_xml_combination_path(const std::filesystem::path& relative);
bool valid_combination_asset_path(const std::filesystem::path& relative);
bool is_presentation_xml_path(const std::filesystem::path& relative);
bool has_xml_combination_inputs(const std::filesystem::path& game_root,
                                const std::filesystem::path& package_dir);
XmlCombination merge_xml_combination(const std::filesystem::path& game_root,
    std::span<const std::filesystem::path> package_dirs, const XmlCombinationChoices& choices = {});
std::filesystem::path save_xml_combination(const std::filesystem::path& mods_root,
                                           std::wstring_view name, const XmlCombination& combination);

}
