#pragma once

#include <compare>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace rf::additive_mods {

class ContentError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct RuleField {
    std::wstring element;
    std::wstring attribute;
    // Category changes use the category ID and existing row name as their key.
    bool category_data{};
    auto operator<=>(const RuleField&) const = default;
};

struct RuleChange {
    RuleField field;
    std::wstring value;
};

struct RulePatch {
    std::wstring name;
    std::vector<RuleChange> changes;
};

struct RuleContribution {
    std::size_t patch_index;
    std::wstring value;
};

struct RuleRow {
    RuleField field;
    std::wstring base;
    std::vector<RuleContribution> contributions;
    std::wstring result;
    bool conflict{};
};

using RuleChoices = std::map<RuleField, std::wstring>;

struct RuleMerge {
    std::vector<RuleRow> rows;
    std::string xml;
};

struct DescriptionRun {
    std::wstring text;
    bool bold{};
    bool italic{};
    bool heading{};
};

enum class NetworkMode { clientside, networked };

class ModVersion {
    std::string text_;
    std::vector<std::string> core_;
    std::vector<std::string> prerelease_;
    friend ModVersion parse_mod_version(std::string_view text);
public:
    std::string_view text() const noexcept { return text_; }
    std::strong_ordering operator<=>(const ModVersion& other) const noexcept;
    bool operator==(const ModVersion& other) const noexcept { return (*this <=> other) == 0; }
};

struct ModDependency {
    std::string id;
    std::optional<ModVersion> minimum;
    std::optional<ModVersion> maximum;
};

struct ModMetadata {
    std::string id;
    NetworkMode network_mode{};
    std::vector<std::string> affects;
    std::vector<ModDependency> dependencies;
    std::vector<std::string> native_features;
    std::wstring name;
    std::wstring version;
    std::wstring summary;
    std::wstring author;
    std::string workshop_id;
    std::wstring website;
    std::vector<DescriptionRun> description;
};

bool valid_mod_id(std::string_view id) noexcept;
ModVersion parse_mod_version(std::string_view text);
std::wstring to_wide(std::string_view utf8);
ModMetadata load_mod_metadata(const std::filesystem::path& path);
// A pure unmaterialized rules fragment has no native input when additive_mods is off.
bool inert_rules_fragment(const std::filesystem::path& root);
// Effective required startup declarations; absence/unknown providers fail closed only when requirements exist.
void require_native_features(const ModMetadata& metadata, std::span<const std::string> active, bool available);
// Legacy packages have no ModBase ID or network declaration.
std::optional<ModMetadata> load_vanilla_mod_metadata(const std::filesystem::path& info_xml);
std::wstring rule_field_identifier(const RuleField& field);
RulePatch load_rule_patch(const std::filesystem::path& path, std::wstring name);
std::string serialize_rule_patch(std::span<const RuleChange> changes);
RuleMerge merge_rules(const std::filesystem::path& base_path, std::span<const RulePatch> patches,
                      const RuleChoices& choices = {});
void write_immutable_content(const std::filesystem::path& path, std::string_view xml);
std::filesystem::path combination_path(const std::filesystem::path& mods_root, std::wstring_view name);
std::filesystem::path save_combination(const std::filesystem::path& mods_root, std::wstring_view name,
                                       std::string_view xml);

}
