#include "dialog_ui.hpp"
#include "RoNFixes/dialog_ui.h"
#include "mods/game_language.hpp"

#include <commctrl.h>
#include <dwmapi.h>
#include <richedit.h>
#include <cwchar>
#include <iterator>

namespace rf::dialog_ui {
namespace {

constexpr COLORREF background = RGB(26, 22, 18);
constexpr COLORREF field = RGB(43, 35, 28);
constexpr COLORREF foreground = RGB(250, 234, 194);
constexpr COLORREF gold = RGB(174, 136, 71);
constexpr COLORREF muted = RGB(153, 145, 130);

HBRUSH panel_brush() noexcept {
    static const auto brush = CreateSolidBrush(background);
    return brush;
}

HBRUSH field_brush() noexcept {
    static const auto brush = CreateSolidBrush(field);
    return brush;
}

LRESULT CALLBACK push_button(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                             UINT_PTR id, DWORD_PTR is_default) noexcept {
    if (message == BM_SETSTYLE && (wparam == BS_PUSHBUTTON || wparam == BS_DEFPUSHBUTTON)) {
        SetWindowSubclass(window, push_button, id, wparam == BS_DEFPUSHBUTTON);
        if (lparam) InvalidateRect(window, nullptr, TRUE);
        return 0;
    }
    if (message == WM_GETDLGCODE) {
        const auto flags = DefSubclassProc(window, message, wparam, lparam);
        return (flags & ~(DLGC_DEFPUSHBUTTON | DLGC_UNDEFPUSHBUTTON)) |
            (is_default ? DLGC_DEFPUSHBUTTON : DLGC_UNDEFPUSHBUTTON);
    }
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, push_button, id);
    return DefSubclassProc(window, message, wparam, lparam);
}

void draw_button(const DRAWITEMSTRUCT& item) noexcept {
    RECT area = item.rcItem;
    const bool disabled = (item.itemState & ODS_DISABLED) != 0;
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
    const auto brush = CreateSolidBrush(disabled ? field : pressed ? RGB(14, 43, 84) : RGB(26, 73, 132));
    FillRect(item.hDC, &area, brush);
    DeleteObject(brush);
    const auto border = CreateSolidBrush(disabled ? muted : gold);
    FrameRect(item.hDC, &area, border);
    DeleteObject(border);
    wchar_t caption[256]{};
    GetWindowTextW(item.hwndItem, caption, static_cast<int>(std::size(caption)));
    const auto font = SendMessageW(item.hwndItem, WM_GETFONT, 0, 0);
    const auto previous = font ? SelectObject(item.hDC, reinterpret_cast<HGDIOBJ>(font)) : nullptr;
    SetBkMode(item.hDC, TRANSPARENT);
    SetTextColor(item.hDC, disabled ? muted : foreground);
    InflateRect(&area, -5, -2);
    DrawTextW(item.hDC, caption, -1, &area, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (previous) SelectObject(item.hDC, previous);
    if ((item.itemState & (ODS_FOCUS | ODS_NOFOCUSRECT)) == ODS_FOCUS)
        DrawFocusRect(item.hDC, &area);
}

LRESULT CALLBACK list_header(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                             UINT_PTR id, DWORD_PTR) noexcept {
    if (message == WM_NOTIFY) {
        const auto* draw = reinterpret_cast<const NMCUSTOMDRAW*>(lparam);
        if (draw && draw->hdr.code == NM_CUSTOMDRAW && draw->hdr.hwndFrom == ListView_GetHeader(window)) {
            if (draw->dwDrawStage == CDDS_PREPAINT) {
                RECT area{};
                GetClientRect(draw->hdr.hwndFrom, &area);
                FillRect(draw->hdc, &area, panel_brush());
                return CDRF_NOTIFYITEMDRAW;
            }
            if (draw->dwDrawStage == CDDS_ITEMPREPAINT) {
                auto area = draw->rc;
                FillRect(draw->hdc, &area, panel_brush());
                const auto brush = CreateSolidBrush(gold);
                FrameRect(draw->hdc, &area, brush);
                DeleteObject(brush);
                wchar_t caption[128]{};
                HDITEMW item{};
                item.mask = HDI_TEXT;
                item.pszText = caption;
                item.cchTextMax = static_cast<int>(std::size(caption));
                SendMessageW(draw->hdr.hwndFrom, HDM_GETITEMW, draw->dwItemSpec,
                             reinterpret_cast<LPARAM>(&item));
                InflateRect(&area, -6, 0);
                SetBkMode(draw->hdc, TRANSPARENT);
                SetTextColor(draw->hdc, foreground);
                DrawTextW(draw->hdc, caption, -1, &area,
                          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                return CDRF_SKIPDEFAULT;
            }
        }
    }
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, list_header, id);
    return DefSubclassProc(window, message, wparam, lparam);
}

struct NoticeText {
    const wchar_t* title;
    const wchar_t* body;
    const wchar_t* dismiss;
};

INT_PTR CALLBACK notice_dialog(HWND window, UINT message, WPARAM wparam, LPARAM lparam) noexcept {
    if (const auto themed = handle_message(window, message, wparam, lparam)) return *themed;
    if (message == WM_INITDIALOG) {
        initialize(window);
        const auto& text = *reinterpret_cast<const NoticeText*>(lparam);
        SetWindowTextW(window, text.title);
        RECT area{};
        GetClientRect(window, &area);
        const auto label = CreateWindowExW(0, L"STATIC", text.body, WS_CHILD | WS_VISIBLE | SS_NOPREFIX,
            18, 19, area.right - 36, area.bottom - 70, window, nullptr, nullptr, nullptr);
        const auto button = CreateWindowExW(0, L"BUTTON", text.dismiss,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, area.right - 126, area.bottom - 43,
            108, 27, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)), nullptr, nullptr);
        if (!label || !button) {
            EndDialog(window, -1);
            return TRUE;
        }
        for (auto child : {label, button}) {
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), FALSE);
            style_control(child);
        }
        return TRUE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && (LOWORD(wparam) == IDOK || LOWORD(wparam) == IDCANCEL))) {
        EndDialog(window, 0);
        return TRUE;
    }
    return FALSE;
}

}

const wchar_t* text(std::string_view language, const wchar_t* de, const wchar_t* en,
                    const wchar_t* fr, const wchar_t* it, const wchar_t* es) noexcept {
    if (language == "de") return de;
    if (language == "fr") return fr;
    if (language == "it") return it;
    if (language == "es") return es;
    return en;
}

const wchar_t* text(const wchar_t* de, const wchar_t* en, const wchar_t* fr,
                    const wchar_t* it, const wchar_t* es) noexcept {
    return text(game_language::active_or_english(), de, en, fr, it, es);
}

void initialize(HWND dialog) noexcept {
    const COLORREF caption = background;
    const COLORREF caption_text = foreground;
    const COLORREF border = gold;
    DwmSetWindowAttribute(dialog, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
    DwmSetWindowAttribute(dialog, DWMWA_TEXT_COLOR, &caption_text, sizeof(caption_text));
    DwmSetWindowAttribute(dialog, DWMWA_BORDER_COLOR, &border, sizeof(border));
}

void style_control(HWND control) noexcept {
    wchar_t kind[64]{};
    GetClassNameW(control, kind, static_cast<int>(std::size(kind)));
    if (_wcsicmp(kind, L"Button") == 0) {
        const auto style = GetWindowLongPtrW(control, GWL_STYLE);
        const auto type = style & BS_TYPEMASK;
        if ((type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON) &&
            SetWindowSubclass(control, push_button, 1, type == BS_DEFPUSHBUTTON)) {
            SendMessageW(control, BM_SETSTYLE, BS_OWNERDRAW, TRUE);
            if (type == BS_DEFPUSHBUTTON)
                SendMessageW(GetParent(control), DM_SETDEFID, GetDlgCtrlID(control), 0);
        }
    } else if (_wcsicmp(kind, WC_LISTVIEWW) == 0) {
        ListView_SetBkColor(control, field);
        ListView_SetTextBkColor(control, field);
        ListView_SetTextColor(control, foreground);
        if ((GetWindowLongPtrW(control, GWL_STYLE) & LVS_TYPEMASK) == LVS_REPORT)
            SetWindowSubclass(control, list_header, 1, 0);
    } else if (_wcsicmp(kind, MSFTEDIT_CLASS) == 0) {
        SendMessageW(control, EM_SETBKGNDCOLOR, 0, field);
        CHARFORMATW format{};
        format.cbSize = sizeof(format);
        format.dwMask = CFM_COLOR;
        format.crTextColor = foreground;
        SendMessageW(control, EM_SETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&format));
    }
}

std::optional<INT_PTR> handle_message(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam) noexcept {
    auto dc = reinterpret_cast<HDC>(wparam);
    switch (message) {
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORBTN: {
        const auto control = reinterpret_cast<HWND>(lparam);
        const auto style = GetWindowLongPtrW(control, GWL_STYLE);
        const bool panel = message == WM_CTLCOLORBTN ||
            (message == WM_CTLCOLORSTATIC && !(GetWindowLongPtrW(control, GWL_EXSTYLE) & WS_EX_CLIENTEDGE));
        SetBkColor(dc, panel ? background : field);
        SetTextColor(dc, style & WS_DISABLED ? muted : foreground);
        return reinterpret_cast<INT_PTR>(panel ? panel_brush() : field_brush());
    }
    case WM_ERASEBKGND: {
        RECT area{};
        GetClientRect(dialog, &area);
        FillRect(dc, &area, panel_brush());
        const auto brush = CreateSolidBrush(gold);
        FrameRect(dc, &area, brush);
        DeleteObject(brush);
        return TRUE;
    }
    case WM_DRAWITEM:
        if (const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lparam);
            item && item->CtlType == ODT_BUTTON) {
            draw_button(*item);
            return TRUE;
        }
        break;
    }
    return std::nullopt;
}

void notice(HWND owner, const wchar_t* title, const wchar_t* body, const wchar_t* dismiss) noexcept {
    if (!title || !body || !dismiss) return;
    const NoticeText message{title, body, dismiss};
    struct alignas(DWORD) Template {
        DLGTEMPLATE header;
        WORD menu, window_class, title;
    };
    const Template layout{{WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN | DS_CENTER | DS_MODALFRAME,
                          0, 0, 0, 0, 240, 78}, 0, 0, 0};
    if (DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.header, owner, notice_dialog,
                                reinterpret_cast<LPARAM>(&message)) == -1)
        MessageBoxW(owner, body, title, MB_OK | MB_ICONWARNING);
}

}

namespace {

void WINAPI initialize_dialog(HWND window) { rf::dialog_ui::initialize(window); }
void WINAPI style_control(HWND window) { rf::dialog_ui::style_control(window); }
void WINAPI notice(HWND owner, const wchar_t* title, const wchar_t* body, const wchar_t* dismiss) {
    rf::dialog_ui::notice(owner, title, body, dismiss);
}
int WINAPI handle_dialog_message(HWND window, UINT message, WPARAM wparam, LPARAM lparam, INT_PTR* result) {
    if (!result) return FALSE;
    const auto handled = rf::dialog_ui::handle_message(window, message, wparam, lparam);
    if (handled) *result = *handled;
    return handled.has_value();
}

const RONModBaseDialogStyleV1 dialog_style{
    sizeof(RONModBaseDialogStyleV1), initialize_dialog, style_control, handle_dialog_message, notice
};

}

extern "C" const RONModBaseDialogStyleV1* WINAPI RoNModBaseGetDialogStyleV1() noexcept {
    return &dialog_style;
}
