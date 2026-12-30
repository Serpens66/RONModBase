#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <RoNFixes/settings.h>

namespace rf::additive_mods { enum class NetworkMode; }

namespace rf::mod_settings {

inline constexpr wchar_t manifest_filename[] = L"ronmodbase-settings.xml";
inline constexpr std::int64_t decimal_scale = 1000;

enum class Kind { boolean, integer, decimal };
enum class Scope { startup, match };
enum class Control { checkbox, text, number, slider, slider_number };

struct OptionText {
    std::wstring name;
    std::wstring unit;
    std::wstring help;
    std::wstring group;
};

struct Option {
    std::string id;
    std::wstring name;
    std::wstring unit;
    Kind kind{};
    std::string default_value;
    std::int64_t minimum{};
    std::int64_t maximum{};
    std::int64_t step{};
    Scope scope{Scope::match};
    Control control{};
    std::optional<additive_mods::NetworkMode> network_mode;
    std::string required_feature;
    std::wstring help;
    std::wstring group;
    std::map<std::string, OptionText, std::less<>> translations;
};

enum class BindingKind { xml_set, xml_scale_integer, xml_scale_cost, bhs_integer };

struct Binding {
    BindingKind kind{};
    std::string option;
    std::filesystem::path file;
    std::wstring selector;
    std::size_t count{1};
    std::uint32_t reference{100};
};

using Values = std::map<std::string, std::string, std::less<>>;
using DraftValues = std::map<std::pair<std::string, std::string>, Values>;

struct Manifest {
    std::string id;
    std::vector<Option> options;
    std::string plugin;
    std::vector<Binding> bindings;
};

// A DLL path denotes the named RCDATA resource, otherwise a UTF-8 XML file.
std::filesystem::path native_source(const std::filesystem::path& profile, std::string_view plugin,
                                    const std::filesystem::path& dll);
std::filesystem::path definition_source(const std::filesystem::path& external,
                                        const std::filesystem::path& dll);
Manifest load_manifest(const std::filesystem::path& file);
std::string canonical_value(const Option& option, std::string_view input);
// Decimal values use fixed-point ticks, with 1.000 represented as 1000.
std::int64_t numeric_value(const Option& option, std::string_view input);
std::string value_text(Kind kind, std::int64_t value);
std::string canonical_ticks(const Option& option, std::int64_t value);
bool valid_widget_constraint(const RONModBaseSettingConstraintV1& constraint, std::int64_t value) noexcept;
std::string normalize_edit(const Option& option, std::string_view input, std::string_view previous);
OptionText display_text(const Option& option, std::string_view language);
Values resolve(const Manifest& manifest, const Values& overrides = {});
Values load_preset(const Manifest& manifest, const std::filesystem::path& directory);
void save_preset(const Manifest& manifest, const std::filesystem::path& directory, const Values& values);

}
