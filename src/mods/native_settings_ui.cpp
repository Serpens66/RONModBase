#include "native_settings_ui.hpp"
#include "core/dialog_ui.hpp"
#include "core/platform.hpp"
#include "fixes/additive_mods/rules.hpp"
#include "game_language.hpp"
#include <RoNFixes/settings_ui.h>
#include <algorithm>
#include <commctrl.h>
#include <stdexcept>

namespace rf::mod_settings {
namespace {

template<class Function>
Function runtime_function(const char* name) noexcept {
    const auto module = GetModuleHandleW(L"RONModBase.dll");
    return module ? reinterpret_cast<Function>(GetProcAddress(module, name)) : nullptr;
}

constexpr int panel_id = 100;
constexpr int status_id = 101;
constexpr int editor_unavailable = 10;

struct Editor {
    const Manifest& manifest;
    Values values;
    const std::function<void(const Values&)>& save;
    const RONModBaseSettingsEditorV1& callbacks;
    Values* collecting{};
    bool rejected{};
    RONModBaseSettingsSessionV1 session;
};

const Option* find_option(const Editor& editor, const char* id) noexcept {
    if (!id) return nullptr;
    const auto option = std::ranges::find(editor.manifest.options, std::string_view(id), &Option::id);
    return option != editor.manifest.options.end() ? &*option : nullptr;
}

std::uint32_t setting_kind(const Option& option) noexcept {
    if (option.kind == Kind::boolean) return RMB_SETTING_BOOLEAN;
    return option.kind == Kind::integer ? RMB_SETTING_INTEGER : RMB_SETTING_DECIMAL;
}

std::uint32_t __stdcall read_value(void* userdata, const char* id, RONModBaseSettingV1* setting) noexcept {
    if (!userdata || !setting) return 0;
    const auto& editor = *static_cast<const Editor*>(userdata);
    try {
        const auto* option = find_option(editor, id);
        if (!option) return 0;
        const auto& source = editor.collecting ? *editor.collecting : editor.values;
        *setting = {option->id.c_str(), setting_kind(*option),
            numeric_value(*option, source.at(option->id))};
        return 1;
    } catch (...) {
        return 0;
    }
}

std::uint32_t __stdcall read_constraint(void* userdata, const char* id,
                                       RONModBaseSettingConstraintV1* constraint) noexcept {
    if (!userdata || !constraint || constraint->size != sizeof(*constraint)) return 0;
    const auto* option = find_option(*static_cast<const Editor*>(userdata), id);
    if (!option) return 0;
    *constraint = {sizeof(*constraint), setting_kind(*option), option->minimum, option->maximum, option->step};
    return 1;
}

std::uint32_t __stdcall write_value(void* userdata, const char* id, std::int64_t value) noexcept {
    if (!userdata) return 0;
    auto& editor = *static_cast<Editor*>(userdata);
    if (!editor.collecting) return 0;
    try {
        if (const auto* option = find_option(editor, id)) {
            editor.collecting->at(option->id) = canonical_ticks(*option, value);
            return 1;
        }
    } catch (...) {}
    editor.rejected = true;
    return 0;
}

HWND add_control(HWND window, const wchar_t* kind, const wchar_t* caption, DWORD style,
                 DWORD ex_style, RECT dlu, int id) {
    if (!MapDialogRect(window, &dlu)) throw std::runtime_error("Cannot size the custom settings editor");
    const auto child = CreateWindowExW(ex_style, kind, caption, WS_CHILD | WS_VISIBLE | style,
        dlu.left, dlu.top, dlu.right - dlu.left, dlu.bottom - dlu.top, window,
        reinterpret_cast<HMENU>(id), nullptr, nullptr);
    if (!child) throw std::runtime_error("Cannot create the custom settings editor");
    SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    dialog_ui::style_control(child);
    return child;
}

LRESULT CALLBACK panel_messages(HWND panel, UINT message, WPARAM wparam, LPARAM lparam,
                                UINT_PTR id, DWORD_PTR) noexcept {
    if (message == WM_NCDESTROY) RemoveWindowSubclass(panel, panel_messages, id);
    if (const auto themed = dialog_ui::handle_message(panel, message, wparam, lparam)) return *themed;
    return DefSubclassProc(panel, message, wparam, lparam);
}

void save_values(HWND window, Editor& editor) {
    using dialog_ui::text;
    auto proposed = editor.values;
    editor.rejected = false;
    editor.collecting = &proposed;
    std::uint32_t result{};
    try {
        result = editor.callbacks.collect(GetDlgItem(window, panel_id), &editor.session);
    } catch (...) {
        editor.collecting = nullptr;
        throw;
    }
    editor.collecting = nullptr;
    if (result != 0 || editor.rejected) {
        SetDlgItemTextW(window, status_id, text(L"Prüfe die Eingaben.", L"Check the settings.",
            L"Vérifiez les paramètres.", L"Controlla le impostazioni.", L"Revisa los ajustes."));
        return;
    }
    proposed = resolve(editor.manifest, proposed);
    editor.save(proposed);
    editor.values = std::move(proposed);
    SetDlgItemTextW(window, status_id, text(L"Gespeichert. Gilt ab dem nächsten Spielstart.",
        L"Saved. Applies the next time the game starts.", L"Enregistré. Applicable au prochain lancement du jeu.",
        L"Salvato. Si applica al prossimo avvio del gioco.", L"Guardado. Se aplica al volver a iniciar el juego."));
    SetDlgItemTextW(window, IDCANCEL, text(L"Schließen", L"Close", L"Fermer", L"Chiudi", L"Cerrar"));
}

INT_PTR CALLBACK dialog(HWND window, UINT message, WPARAM wparam, LPARAM lparam) noexcept {
    using dialog_ui::text;
    auto* editor = reinterpret_cast<Editor*>(GetWindowLongPtrW(window, DWLP_USER));
    try {
        if (const auto themed = dialog_ui::handle_message(window, message, wparam, lparam)) return *themed;
        if (message == WM_INITDIALOG) {
            editor = reinterpret_cast<Editor*>(lparam);
            SetWindowLongPtrW(window, DWLP_USER, reinterpret_cast<LONG_PTR>(editor));
            dialog_ui::initialize(window);
            const auto title = std::wstring(text(L"Plugin-Einstellungen", L"Plugin settings",
                L"Paramètres du module", L"Impostazioni del plugin", L"Ajustes del complemento")) +
                L" - " + additive_mods::to_wide(editor->manifest.plugin);
            SetWindowTextW(window, title.c_str());
            const auto panel = add_control(window, L"STATIC", L"", WS_CLIPCHILDREN, WS_EX_CONTROLPARENT,
                                           {7, 7, 339, 179}, panel_id);
            if (!SetWindowSubclass(panel, panel_messages, 1, 0))
                throw std::runtime_error("Cannot initialize the custom settings panel");
            add_control(window, L"STATIC", L"", SS_LEFT, 0, {7, 181, 339, 200}, status_id);
            add_control(window, L"BUTTON", text(L"Speichern", L"Save", L"Enregistrer", L"Salva", L"Guardar"),
                        BS_DEFPUSHBUTTON | WS_TABSTOP, 0, {201, 202, 268, 220}, IDOK);
            add_control(window, L"BUTTON", text(L"Abbrechen", L"Cancel", L"Annuler", L"Annulla", L"Cancelar"),
                        BS_PUSHBUTTON | WS_TABSTOP, 0, {272, 202, 339, 220}, IDCANCEL);
            if (editor->callbacks.mount(panel, &editor->session) != 0)
                throw std::runtime_error("Plugin refused to open its custom settings editor");
            return TRUE;
        }
        if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
            if (!editor || !editor->collecting) EndDialog(window, IDCANCEL);
            return TRUE;
        }
        if (editor && message == WM_COMMAND && LOWORD(wparam) == IDOK) {
            if (!editor->collecting) save_values(window, *editor);
            return TRUE;
        }
    } catch (const std::exception& error) {
        runtime_event(error.what());
    } catch (...) {
        runtime_event("Plugin settings editor failed");
    }
    if (message == WM_INITDIALOG) {
        EndDialog(window, editor_unavailable);
        return TRUE;
    }
    if (editor && message == WM_COMMAND && LOWORD(wparam) == IDOK) {
        SetDlgItemTextW(window, status_id, text(L"Speichern fehlgeschlagen.", L"Could not save settings.",
            L"Échec de l’enregistrement.", L"Impossibile salvare.", L"No se pudieron guardar los ajustes."));
        return TRUE;
    }
    return FALSE;
}

template<class Visit>
void visit_loaded_editors(Visit visit) {
    const auto list_v2 = runtime_function<RONModBaseGetLoadedPluginSettingsV2Fn>(
        RONMODBASE_GET_LOADED_PLUGIN_SETTINGS_V2_EXPORT);
    if (list_v2) {
        for (std::uint32_t index = 0;; ++index) {
            RONModBaseLoadedPluginSettingsV2 entry{sizeof(entry), nullptr, nullptr, nullptr};
            if (!list_v2(index, &entry) || !visit(entry)) break;
        }
        return;
    }
    const auto list = runtime_function<RONModBaseGetLoadedPluginSettingsV1Fn>(
        RONMODBASE_GET_LOADED_PLUGIN_SETTINGS_V1_EXPORT);
    if (!list) return;
    for (std::uint32_t index = 0;; ++index) {
        RONModBaseLoadedPluginSettingsV1 entry{sizeof(entry), nullptr, nullptr};
        if (!list(index, &entry)) break;
        if (!visit(RONModBaseLoadedPluginSettingsV2{sizeof(RONModBaseLoadedPluginSettingsV2),
                entry.plugin_id, entry.editor, nullptr})) break;
    }
}
}

std::vector<LoadedNativeSettings> loaded_native_settings_plugins() {
    std::vector<LoadedNativeSettings> settings;
    visit_loaded_editors([&](const auto& entry) {
        settings.push_back({entry.plugin_id, entry.manifest_path ? entry.manifest_path : L""});
        return true;
    });
    return settings;
}

bool edit_custom_native_settings(HWND owner, const Manifest& manifest, const Values& values,
                                 const std::function<void(const Values&)>& save) {
    const RONModBaseSettingsEditorV1* callbacks{};
    visit_loaded_editors([&](const auto& entry) {
        if (manifest.plugin != entry.plugin_id) return true;
        callbacks = entry.editor;
        return false;
    });
    if (!callbacks) return false;
    const std::string language(game_language::active_or_english());
    Editor editor{manifest, values, save, *callbacks, nullptr, false,
        {sizeof(RONModBaseSettingsSessionV1), language.c_str(), nullptr, read_value, read_constraint, write_value}};
    editor.session.context = &editor;
    struct alignas(DWORD) Template {
        DLGTEMPLATE header;
        WORD menu, window_class, title;
    };
    const Template layout{{WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER,
                           0, 0, 0, 0, 346, 228}, 0, 0, 0};
    const auto result = DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.header, owner, dialog,
                                                reinterpret_cast<LPARAM>(&editor));
    if (result != -1) return result != editor_unavailable;
    runtime_event("Could not open custom plugin settings dialog");
    return false;
}
}
