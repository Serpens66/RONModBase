#pragma once

#include <cstdint>
#include <string_view>

namespace rf::tooltip_game {
using NativeParseList = void (__thiscall*)(void*);

std::wstring_view city_upgrade_help_key(std::uintptr_t caller_rva, std::wstring_view native_key) noexcept;
std::int32_t help_list_size(const void* list) noexcept;
void parse_help_suffix(std::wstring_view key, void* list, std::int32_t first, NativeParseList parse);
}
