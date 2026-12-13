#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rf::tooltip_xml {

enum class Kind { help, rules_lookup };

struct FileName {
    Kind kind;
    bool patch;
    std::wstring_view suffix;
};

std::optional<FileName> classify(std::wstring_view lower_name) noexcept;
std::wstring filename(Kind kind, bool patch, std::wstring_view suffix);

struct Entry {
    std::vector<std::wstring> categories;
    std::wstring key;
    std::wstring label;
    std::wstring xml;
    std::optional<std::wstring> base;
};

std::vector<Entry> inspect(const std::filesystem::path& stock, const std::filesystem::path& patch, Kind kind);
std::string serialize(Kind kind, std::span<const Entry> entries);
std::string prepare(const std::filesystem::path& stock, const std::filesystem::path& patch, Kind kind);

} // namespace rf::tooltip_xml
