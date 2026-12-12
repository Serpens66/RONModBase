#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace rf::mod_settings {

inline constexpr wchar_t manifest_filename[] = L"ronmodbase-settings.xml";
inline constexpr std::int64_t decimal_scale = 1000;

enum class Kind { boolean, integer, decimal };
enum class Scope { startup, match };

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

struct Manifest {
    std::string id;
    std::vector<Option> options;
    std::string plugin;
    std::vector<Binding> bindings;
};

Manifest load_manifest(const std::filesystem::path& file);
std::string canonical_value(const Option& option, std::string_view input);
// Decimal values use fixed-point ticks, with 1.000 represented as 1000.
std::int64_t numeric_value(const Option& option, std::string_view input);
Values resolve(const Manifest& manifest, const Values& overrides = {});
Values load_preset(const Manifest& manifest, const std::filesystem::path& directory);
void save_preset(const Manifest& manifest, const std::filesystem::path& directory, const Values& values);

}
