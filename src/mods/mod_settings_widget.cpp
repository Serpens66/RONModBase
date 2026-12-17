#include "mod_settings_widget.hpp"
#include "mod_settings.hpp"
#include "core/dialog_ui.hpp"
#include "core/platform.hpp"
#include "fixes/additive_mods/rules.hpp"
#include <commctrl.h>
#include <algorithm>
#include <array>
#include <memory>
#include <stdexcept>

namespace rf::mod_settings {
namespace {
constexpr int input_id = 1, stepper_id = 2, slider_id = 3;
constexpr UINT commit_edit = WM_APP + 1, focus_edit = WM_APP + 2;
constexpr int slider_steps = 10'000;

struct Widget {
    Option option;
    HWND panel{}, editor{}, slider{}, display{};
    std::int64_t value{};
    wchar_t decimal_separator{};
};

void notify(const Widget& widget, WORD message) noexcept {
    SendMessageW(GetParent(widget.panel), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(widget.panel), message),
                 reinterpret_cast<LPARAM>(widget.panel));
}

int slider_maximum(const Option& option) noexcept {
    return static_cast<int>(std::min<std::int64_t>(slider_steps, (option.maximum - option.minimum) / option.step));
}

std::int64_t value_from_slider(const Option& option, int position) noexcept {
    const auto range = (option.maximum - option.minimum) / option.step;
    const auto slider_range = slider_maximum(option);
    if (!slider_range) return option.minimum;
    return option.minimum + (position * range + slider_range / 2) / slider_range * option.step;
}

void show(const Widget& widget) {
    if (widget.option.kind == Kind::boolean) {
        SendMessageW(widget.editor, BM_SETCHECK, widget.value ? BST_CHECKED : BST_UNCHECKED, 0);
        return;
    }
    auto display = additive_mods::to_wide(value_text(widget.option.kind, widget.value));
    if (widget.option.kind == Kind::decimal && widget.decimal_separator == L',')
        std::ranges::replace(display, L'.', L',');
    if (widget.editor) SetWindowTextW(widget.editor, display.c_str());
    if (widget.display) SetWindowTextW(widget.display, display.c_str());
    if (widget.slider) {
        const auto steps = (widget.option.maximum - widget.option.minimum) / widget.option.step;
        const auto current = (widget.value - widget.option.minimum) / widget.option.step;
        const auto position = steps ? (current * slider_maximum(widget.option) + steps / 2) / steps : 0;
        SendMessageW(widget.slider, TBM_SETPOS, TRUE, static_cast<LPARAM>(position));
    }
}

bool write(Widget& widget, std::int64_t value) {
    const auto changed = value != widget.value;
    widget.value = value;
    show(widget);
    return changed;
}

bool commit_number(Widget& widget, std::string_view input) {
    const auto canonical = normalize_edit(widget.option, input, value_text(widget.option.kind, widget.value));
    return write(widget, numeric_value(widget.option, canonical));
}

bool commit(Widget& widget) {
    if (!widget.editor) return false;
    if (widget.option.kind == Kind::boolean)
        return write(widget, SendMessageW(widget.editor, BM_GETCHECK, 0, 0) == BST_CHECKED);
    std::array<wchar_t, 129> buffer{};
    const auto length = GetWindowTextW(widget.editor, buffer.data(), static_cast<int>(buffer.size()));
    const std::wstring_view entered(buffer.data(), static_cast<std::size_t>(length));
    const auto candidate = entered.find_first_not_of(L"0123456789.,-+ \t\r\n") == std::wstring_view::npos
        ? utf8(entered) : std::string{};
    return commit_number(widget, candidate);
}

LRESULT CALLBACK input_messages(HWND control, UINT message, WPARAM wparam, LPARAM lparam,
                                UINT_PTR id, DWORD_PTR is_text) noexcept {
    if (message == WM_NCDESTROY) RemoveWindowSubclass(control, input_messages, id);
    if (message == WM_SETFOCUS) SendMessageW(GetParent(control), focus_edit, 0, 0);
    if (is_text && message == WM_GETDLGCODE) {
        const auto* key = reinterpret_cast<const MSG*>(lparam);
        if (key && key->wParam == VK_RETURN)
            return DefSubclassProc(control, message, wparam, lparam) | DLGC_WANTMESSAGE;
    }
    if (is_text && message == WM_KEYDOWN && wparam == VK_RETURN) {
        SendMessageW(GetParent(control), commit_edit, 0, 0);
        return 0;
    }
    if (is_text && message == WM_CHAR && wparam == L'\r') return 0;
    return DefSubclassProc(control, message, wparam, lparam);
}

LRESULT CALLBACK widget_messages(HWND panel, UINT message, WPARAM wparam, LPARAM lparam,
                                 UINT_PTR id, DWORD_PTR context) noexcept {
    auto* widget = reinterpret_cast<Widget*>(context);
    try {
        if (message == WM_NCDESTROY) {
            RemoveWindowSubclass(panel, widget_messages, id);
            delete widget;
        } else if (message == WM_COMMAND && LOWORD(wparam) == input_id &&
                   (HIWORD(wparam) == EN_KILLFOCUS || HIWORD(wparam) == BN_CLICKED)) {
            if (commit(*widget)) notify(*widget, RMB_WIDGET_CHANGED);
            return 0;
        } else if (message == commit_edit) {
            if (commit(*widget)) notify(*widget, RMB_WIDGET_CHANGED);
            return 0;
        } else if (message == focus_edit) {
            notify(*widget, RMB_WIDGET_FOCUSED);
            return 0;
        } else if (message == WM_HSCROLL && lparam && reinterpret_cast<HWND>(lparam) == widget->slider) {
            const auto position = static_cast<int>(SendMessageW(widget->slider, TBM_GETPOS, 0, 0));
            if (write(*widget, value_from_slider(widget->option, position))) notify(*widget, RMB_WIDGET_CHANGED);
            return 0;
        } else if (message == WM_NOTIFY && lparam) {
            const auto* header = reinterpret_cast<NMHDR*>(lparam);
            if (header->idFrom == stepper_id && header->code == UDN_DELTAPOS) {
                const auto initial = widget->value;
                commit(*widget);
                const auto delta = reinterpret_cast<const NMUPDOWN*>(lparam)->iDelta < 0
                    ? widget->option.step : -widget->option.step;
                commit_number(*widget, value_text(widget->option.kind, widget->value + delta));
                if (widget->value != initial) notify(*widget, RMB_WIDGET_CHANGED);
                return 1;
            }
        }
        if (const auto themed = dialog_ui::handle_message(panel, message, wparam, lparam)) return *themed;
    } catch (const std::exception& error) {
        runtime_event(error.what());
    } catch (...) {
        runtime_event("Mod settings widget failed");
    }
    return DefSubclassProc(panel, message, wparam, lparam);
}

HWND add_control(HWND window, const wchar_t* kind, const wchar_t* text, DWORD style,
                 int x, int y, int width, int height, int id) {
    const auto child = CreateWindowExW(0, kind, text, WS_CHILD | WS_VISIBLE | style, x, y, width, height,
                                window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    if (!child) throw std::runtime_error("Cannot create setting widget controls");
    SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    dialog_ui::style_control(child);
    return child;
}

void mount(Widget& widget, const RONModBaseSettingWidgetConfigV1& config, int width, int height) {
    if (config.widget == RMB_WIDGET_CHECKBOX) {
        std::wstring label;
        if (config.checkbox_label) {
            for (const auto ch : std::wstring_view(config.checkbox_label)) {
                if (ch == L'&') label.push_back(ch);
                label.push_back(ch);
            }
        }
        widget.editor = add_control(widget.panel, L"BUTTON", label.c_str(), WS_TABSTOP | BS_AUTOCHECKBOX | BS_MULTILINE,
                                    0, 0, width, height, input_id);
    } else {
        const auto slider = config.widget == RMB_WIDGET_SLIDER || config.widget == RMB_WIDGET_SLIDER_NUMBER;
        const auto number_width = std::min(slider ? width / 2 : width, 124);
        const auto x = slider ? width - number_width : 0;
        if (slider) {
            widget.slider = add_control(widget.panel, TRACKBAR_CLASSW, L"", WS_TABSTOP | TBS_NOTICKS | TBS_HORZ,
                                        0, 0, x - 8, height, slider_id);
            SendMessageW(widget.slider, TBM_SETRANGEMAX, FALSE, slider_maximum(widget.option));
            EnableWindow(widget.slider, slider_maximum(widget.option) != 0);
            if (!SetWindowSubclass(widget.slider, input_messages, 1, 0))
                throw std::runtime_error("Could not initialize mod settings slider");
        }
        if (config.widget == RMB_WIDGET_SLIDER) {
            widget.display = add_control(widget.panel, L"STATIC", L"", SS_CENTER,
                                         x, 3, number_width, height - 3, -1);
        } else {
            const auto spinner_width = config.widget == RMB_WIDGET_TEXT ? 0 :
                std::min(number_width / 2, std::max(16, GetSystemMetrics(SM_CXVSCROLL)));
            widget.editor = add_control(widget.panel, L"EDIT", L"", WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL,
                                        x, 0, number_width - spinner_width, height, input_id);
            SendMessageW(widget.editor, EM_SETLIMITTEXT, 128, 0);
            if (spinner_width) {
                const auto stepper = add_control(widget.panel, UPDOWN_CLASSW, L"", UDS_ARROWKEYS,
                                                x + number_width - spinner_width, 0, spinner_width, height, stepper_id);
                SendMessageW(stepper, UDM_SETBUDDY, reinterpret_cast<WPARAM>(widget.editor), 0);
                SendMessageW(stepper, UDM_SETRANGE32, static_cast<WPARAM>(-1), 1);
            }
        }
    }
    if (widget.editor && !SetWindowSubclass(widget.editor, input_messages, 1, widget.option.kind != Kind::boolean))
        throw std::runtime_error("Could not initialize mod settings input");
    show(widget);
}

HWND WINAPI create_widget(HWND parent, std::uint32_t id, const RECT* bounds,
                          const RONModBaseSettingWidgetConfigV1* config) noexcept {
    if (!parent || !config || config->size < sizeof(*config) || !bounds || id > UINT16_MAX ||
        config->widget > RMB_WIDGET_SLIDER_NUMBER || !valid_widget_constraint(config->constraint, config->value))
        return nullptr;
    const auto width = static_cast<std::int64_t>(bounds->right) - bounds->left;
    const auto height = static_cast<std::int64_t>(bounds->bottom) - bounds->top;
    const auto boolean = config->constraint.kind == RMB_SETTING_BOOLEAN;
    if (width < 20 || height < 20 || width > INT16_MAX || height > INT16_MAX ||
        (config->widget >= RMB_WIDGET_SLIDER && width < 100) ||
        boolean != (config->widget == RMB_WIDGET_CHECKBOX))
        return nullptr;
    HWND panel{};
    try {
        auto widget = std::make_unique<Widget>();
        const auto& constraint = config->constraint;
        if (boolean) widget->option.kind = Kind::boolean;
        else if (constraint.kind == RMB_SETTING_INTEGER) widget->option.kind = Kind::integer;
        else if (constraint.kind == RMB_SETTING_DECIMAL) widget->option.kind = Kind::decimal;
        else return nullptr;
        widget->option.minimum = constraint.minimum;
        widget->option.maximum = constraint.maximum;
        widget->option.step = constraint.step;
        widget->value = config->value;
        widget->decimal_separator = config->decimal_separator;
        const INITCOMMONCONTROLSEX init{sizeof(init), ICC_BAR_CLASSES | ICC_UPDOWN_CLASS};
        if (!InitCommonControlsEx(&init)) return nullptr;
        panel = CreateWindowExW(WS_EX_CONTROLPARENT, L"STATIC", L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                                bounds->left, bounds->top, static_cast<int>(width), static_cast<int>(height), parent,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
        if (!panel) return nullptr;
        widget->panel = panel;
        if (!SetWindowSubclass(panel, widget_messages, 1, reinterpret_cast<DWORD_PTR>(widget.get())))
            throw std::runtime_error("Could not initialize mod settings widget");
        auto* owned = widget.release();
        mount(*owned, *config, static_cast<int>(width), static_cast<int>(height));
        return panel;
    } catch (...) {
        if (panel) DestroyWindow(panel);
        return nullptr;
    }
}

Widget* widget_for(HWND window) noexcept {
    DWORD_PTR context{};
    if (!GetWindowSubclass(window, widget_messages, 1, &context)) return nullptr;
    return reinterpret_cast<Widget*>(context);
}

std::uint32_t WINAPI get_value(HWND window, std::int64_t* value) noexcept {
    const auto widget = widget_for(window);
    if (!widget || !value) return 0;
    try {
        commit(*widget);
        *value = widget->value;
        return 1;
    } catch (...) {
        return 0;
    }
}

std::uint32_t WINAPI set_value(HWND window, std::int64_t value) noexcept {
    const auto widget = widget_for(window);
    if (!widget) return 0;
    try {
        canonical_ticks(widget->option, value);
        write(*widget, value);
        return 1;
    } catch (...) {
        return 0;
    }
}
}

const RONModBaseSettingWidgetsV1& setting_widgets() noexcept {
    static const RONModBaseSettingWidgetsV1 service{sizeof(service), create_widget, get_value, set_value};
    return service;
}

}

extern "C" const RONModBaseSettingWidgetsV1* WINAPI RoNModBaseGetSettingWidgetsV1() noexcept {
    return &rf::mod_settings::setting_widgets();
}
