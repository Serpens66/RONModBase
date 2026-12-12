#include "mod_settings_dialog.hpp"
#include "mod_settings.hpp"
#include "mod_settings_paths.hpp"
#include "mod_settings_deploy.hpp"
#include "core/features.hpp"
#include "core/platform.hpp"
#include "fixes/additive_mods/rules.hpp"
#include <algorithm>
#include <array>
#include <memory>

namespace rf::mod_settings {
namespace {
namespace fs = std::filesystem;

constexpr int option_list = 100, number_edit = 101, toggle = 102, hint = 103, reset = 104;

struct Editor {
    Manifest manifest;
    Values values;
    fs::path profile, game, source;
    bool german{};
    std::size_t active{};

    const wchar_t* text(const wchar_t* de, const wchar_t* en) const noexcept {
        return german ? de : en;
    }
};

HWND add_control(HWND window, const wchar_t* kind, const wchar_t* text, DWORD style,
                 int x, int y, int width, int height, int id) {
    auto child = CreateWindowExW(0, kind, text, WS_CHILD | WS_VISIBLE | style, x, y, width, height,
                                window, reinterpret_cast<HMENU>(id), nullptr, nullptr);
    if (!child) throw std::runtime_error("Cannot create mod settings controls");
    SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    return child;
}

std::wstring display_number(const Option& option, std::int64_t value) {
    if (option.kind != Kind::decimal) return std::to_wstring(value);
    const auto magnitude = value < 0 ? -value : value;
    auto fraction = std::to_wstring(decimal_scale + magnitude % decimal_scale).substr(1);
    while (!fraction.empty() && fraction.back() == L'0') fraction.pop_back();
    return (value < 0 ? L"-" : L"") + std::to_wstring(magnitude / decimal_scale) +
        (fraction.empty() ? L"" : L"." + fraction);
}

void show_option(HWND window, const Editor& editor) {
    const auto& option = editor.manifest.options[editor.active];
    const auto& value = editor.values.at(option.id);
    const auto boolean = option.kind == Kind::boolean;
    ShowWindow(GetDlgItem(window, number_edit), boolean ? SW_HIDE : SW_SHOW);
    ShowWindow(GetDlgItem(window, toggle), boolean ? SW_SHOW : SW_HIDE);
    if (boolean) {
        CheckDlgButton(window, toggle, value == "true" ? BST_CHECKED : BST_UNCHECKED);
    } else {
        SetDlgItemTextW(window, number_edit, additive_mods::to_wide(value).c_str());
    }
    const auto message = option.name + (option.unit.empty() ? L"" : L" (" + option.unit + L")") +
        editor.text(L"    Standard ", L"    Default ") + additive_mods::to_wide(option.default_value);
    SetDlgItemTextW(window, hint, message.c_str());
    const auto range = boolean ? std::wstring{} : display_number(option, option.minimum) +
        L" – " + display_number(option, option.maximum) + editor.text(L"    Schritt ", L"    Step ") +
        display_number(option, option.step);
    SetDlgItemTextW(window, hint + 10, range.c_str());
}

void read_option(HWND window, Editor& editor) {
    const auto& option = editor.manifest.options[editor.active];
    std::array<wchar_t, 64> number{};
    GetDlgItemTextW(window, number_edit, number.data(), static_cast<int>(number.size()));
    auto text = option.kind == Kind::boolean
        ? std::string(IsDlgButtonChecked(window, toggle) == BST_CHECKED ? "true" : "false")
        : utf8(number.data());
    if (option.kind == Kind::decimal && !text.contains('.'))
        std::ranges::replace(text, ',', '.');
    editor.values.at(option.id) = canonical_value(option, text);
}

INT_PTR CALLBACK dialog(HWND window, UINT message, WPARAM wparam, LPARAM lparam) noexcept {
    auto* editor = reinterpret_cast<Editor*>(GetWindowLongPtrW(window, DWLP_USER));
    try {
        if (message == WM_INITDIALOG) {
            editor = reinterpret_cast<Editor*>(lparam);
            SetWindowLongPtrW(window, DWLP_USER, reinterpret_cast<LONG_PTR>(editor));
            SetWindowTextW(window, (std::wstring(editor->text(L"Mod-Einstellungen", L"Mod settings")) +
                L" - " + additive_mods::to_wide(editor->manifest.id)).c_str());
            const auto body = add_control(window, L"LISTBOX", L"", WS_BORDER | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY,
                                          12, 12, 424, 154, option_list);
            add_control(window, L"STATIC", L"", 0, 12, 177, 424, 23, hint);
            add_control(window, L"STATIC", L"", 0, 123, 209, 313, 22, hint + 10);
            const auto number = add_control(window, L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL,
                                            12, 204, 100, 25, number_edit);
            SendMessageW(number, EM_SETLIMITTEXT, 48, 0);
            add_control(window, L"BUTTON", editor->text(L"Aktiviert", L"Enabled"),
                        WS_TABSTOP | BS_AUTOCHECKBOX, 12, 204, 134, 25, toggle);
            add_control(window, L"BUTTON", editor->text(L"Standardwerte", L"Defaults"),
                        WS_TABSTOP, 12, 251, 125, 29, reset);
            add_control(window, L"BUTTON", editor->text(L"Speichern", L"Save"),
                        WS_TABSTOP | BS_DEFPUSHBUTTON, 233, 251, 92, 29, IDOK);
            add_control(window, L"BUTTON", editor->text(L"Abbrechen", L"Cancel"),
                        WS_TABSTOP, 344, 251, 92, 29, IDCANCEL);
            for (const auto& option : editor->manifest.options)
                SendMessageW(body, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(option.name.c_str()));
            SendMessageW(body, LB_SETCURSEL, 0, 0);
            show_option(window, *editor);
            return TRUE;
        }
        if (!editor) return FALSE;
        if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
            EndDialog(window, IDCANCEL);
            return TRUE;
        }
        if (message != WM_COMMAND) return FALSE;
        if (LOWORD(wparam) == option_list && HIWORD(wparam) == LBN_SELCHANGE) {
            const auto next = SendDlgItemMessageW(window, option_list, LB_GETCURSEL, 0, 0);
            if (next != LB_ERR) {
                read_option(window, *editor);
                editor->active = static_cast<std::size_t>(next);
                show_option(window, *editor);
            }
            return TRUE;
        }
        if (LOWORD(wparam) == reset) {
            editor->values = resolve(editor->manifest);
            show_option(window, *editor);
            return TRUE;
        }
        if (LOWORD(wparam) == IDOK) {
            read_option(window, *editor);
            const auto values = resolve(editor->manifest, editor->values);
            std::wstring name;
            if (!editor->manifest.bindings.empty())
                name = deploy_configured_package(editor->game, editor->source, editor->manifest, values).filename().wstring();
            save_preset(editor->manifest, preset_directory(editor->profile, editor->manifest.plugin), values);
            const auto note = name.empty()
                ? std::wstring(editor->text(L"Die Werte gelten nach dem nächsten Spielstart.",
                                           L"The options take effect the next time the game starts."))
                : std::wstring(editor->text(L"Lade die Assets neu. Wähle anschließend im Spiel oder bei den Skripten das Paket ",
                                           L"Reload Assets, then select the configured package or its script. ")) + name;
            MessageBoxW(window, note.c_str(), editor->text(L"Einstellungen gespeichert", L"Settings saved"),
                        MB_OK | MB_ICONINFORMATION);
            EndDialog(window, IDOK);
            return TRUE;
        }
    } catch (const std::exception& error) {
        runtime_event(std::string("mod_settings: ") + error.what());
        if (editor) SendDlgItemMessageW(window, option_list, LB_SETCURSEL, editor->active, 0);
        try {
            const auto text = additive_mods::to_wide(error.what());
            MessageBoxW(window, text.c_str(), L"RONModBase", MB_OK | MB_ICONWARNING);
        } catch (...) {
            MessageBoxW(window, L"Mod settings could not be applied.", L"RONModBase", MB_OK | MB_ICONWARNING);
        }
        if (message == WM_INITDIALOG) EndDialog(window, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

fs::path choose_manifest(HWND owner, const fs::path& profile, const fs::path& selection) {
    const auto selected = selection / manifest_filename;
    if (!selection.empty() && fs::is_regular_file(selected)) return selected;

    std::vector<std::pair<std::string, fs::path>> native;
    for (const auto& [id, enabled] : load_config(profile).plugins) {
        if (!enabled) continue;
        const auto manifest = native_manifest(profile, id);
        if (fs::is_regular_file(manifest)) native.emplace_back(id, manifest);
    }
    if (native.empty()) return {};
    if (native.size() == 1) return native.front().second;
    std::unique_ptr<std::remove_pointer_t<HMENU>, decltype(&DestroyMenu)> menu(CreatePopupMenu(), DestroyMenu);
    if (!menu) throw std::runtime_error("Cannot open mod settings menu");
    for (std::size_t i = 0; i < native.size(); ++i)
        AppendMenuW(menu.get(), MF_STRING, i + 1, additive_mods::to_wide(native[i].first).c_str());
    POINT position{};
    GetCursorPos(&position);
    const auto choice = TrackPopupMenu(menu.get(), TPM_RETURNCMD | TPM_NONOTIFY, position.x, position.y, 0, owner, nullptr);
    return choice > 0 && static_cast<std::size_t>(choice) <= native.size() ? native[choice - 1].second : fs::path{};
}
}

void edit_settings(HWND owner, const fs::path& game, const fs::path& profile, const fs::path& selection) {
    const auto german = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_GERMAN;
    const auto file = choose_manifest(owner, profile, selection);
    if (file.empty()) {
        MessageBoxW(owner, german ? L"Wähle eine Mod mit Einstellungen." : L"Select a mod with configurable settings.",
                    L"RONModBase", MB_OK | MB_ICONINFORMATION);
        return;
    }
    auto manifest = load_manifest(file);
    auto values = resolve(manifest, load_preset(manifest, preset_directory(profile, manifest.plugin)));
    if (file == selection / manifest_filename ? !manifest.plugin.empty()
                                               : manifest.plugin != file.parent_path().filename().string())
        throw std::runtime_error("Settings manifest does not belong to this package");
    Editor editor{std::move(manifest), std::move(values), profile, game, file.parent_path(), german};
    struct alignas(DWORD) Template {
        DLGTEMPLATE header;
        WORD menu, window_class, title;
    };
    const Template layout{{WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER,
                           0, 0, 0, 0, 320, 185}, 0, 0, 0};
    if (DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.header, owner, dialog,
                               reinterpret_cast<LPARAM>(&editor)) == -1)
        throw std::runtime_error("Could not open mod settings dialog");
}
}
