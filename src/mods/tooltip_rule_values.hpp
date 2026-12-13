#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace rf::tooltip_game {

bool supports_tooltip_rule(std::wstring_view id, std::optional<std::size_t> entry) noexcept;

// image must be the verified EE 2024 executable base used by the tooltip hooks.
std::optional<std::int32_t> read_tooltip_rule(std::uintptr_t image, std::wstring_view id,
                                              std::optional<std::size_t> entry) noexcept;

} // namespace rf::tooltip_game
