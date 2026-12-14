#pragma once

#include <optional>
#include <string_view>
#include <windows.h>

namespace rf::dialog_ui {

const wchar_t* text(std::string_view language, const wchar_t* de, const wchar_t* en,
                    const wchar_t* fr, const wchar_t* it, const wchar_t* es) noexcept;

const wchar_t* text(const wchar_t* de, const wchar_t* en, const wchar_t* fr,
                    const wchar_t* it, const wchar_t* es) noexcept;
void initialize(HWND dialog) noexcept;
void style_control(HWND control) noexcept;
std::optional<INT_PTR> handle_message(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam) noexcept;
void notice(HWND owner, const wchar_t* title, const wchar_t* body, const wchar_t* dismiss) noexcept;

}
