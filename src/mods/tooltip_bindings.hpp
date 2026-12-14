#pragma once

#include "tooltip_values.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace rf::tooltip_bindings {

struct Number {
    std::optional<std::int32_t> literal;
    std::wstring rule;
    std::optional<std::size_t> entry;
};

struct Text {
    std::wstring plain;
    std::wstring if_rule;
    std::map<std::string, std::wstring, std::less<>> translations;
};

struct Slots {
    std::array<std::optional<Number>, tooltip_slot_count> numbers;
    std::array<std::optional<Text>, tooltip_slot_count> strings;
};

bool accepts_key(std::wstring_view key) noexcept;
bool standalone_key(std::wstring_view key) noexcept;
bool accepts_secondary_scene_key(std::wstring_view key) noexcept;
bool accepts_slot(std::wstring_view key, bool number, std::size_t index) noexcept;

class File {
    struct KeyLess {
        using is_transparent = void;
        bool operator()(std::wstring_view left, std::wstring_view right) const noexcept;
    };
    std::map<std::wstring, Slots, KeyLess> slots_;

    friend File read(const std::filesystem::path& path);

public:
    const Slots* find(std::wstring_view key) const noexcept;
    bool empty() const noexcept { return slots_.empty(); }
};

// Read one complete sidecar. A bad entry invalidates the whole file.
File read(const std::filesystem::path& path);

// Preserve an explicit SDK provider, including its standard missing-value result.
void fill_unclaimed(TooltipValues::Values& values, const Slots& slots, std::uintptr_t image,
                    std::string_view language = "en") noexcept;

}
