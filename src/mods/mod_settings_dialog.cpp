#include "mod_settings_dialog.hpp"
#include "mod_settings.hpp"
#include "mod_settings_paths.hpp"
#include "named_presets.hpp"
#include "mod_settings_deploy.hpp"
#include "virtual_rules.hpp"
#include "mod_settings_widget.hpp"
#include "native_settings_ui.hpp"
#include "game_language.hpp"
#include "core/config.hpp"
#include "core/dialog_ui.hpp"
#include "core/platform.hpp"
#include "fixes/additive_mods/rules.hpp"
#include <commctrl.h>
#include <algorithm>
#include <stdexcept>

namespace rf::mod_settings {
namespace {
namespace fs = std::filesystem;
using dialog_ui::text;

constexpr int viewport_id = 100, reset_id = 101, status_id = 102;
constexpr int preset_id = 103, load_id = 104, store_id = 105, delete_id = 106;
constexpr int field_base = 1000;

struct Item {
    HWND window{};
    RECT bounds{};
};

struct Editor {
    Manifest manifest;
    Values values;
    fs::path profile, game, source;
    std::string_view language;
    HWND viewport{};
    int height{}, scroll{}, wheel_delta{};
    std::vector<Item> items;
    std::vector<HWND> fields;
    std::wstring_view title;
    std::span<const StartupSwitch> switches;
    bool reset{};
    DraftValues* draft{};
};

HWND add_control(HWND window, const wchar_t* kind, const wchar_t* caption, DWORD style,
                 int x, int y, int width, int height, int id, DWORD extended_style = 0) {
    auto child = CreateWindowExW(extended_style, kind, caption, WS_CHILD | WS_VISIBLE | style, x, y, width, height,
                                window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    if (!child) throw std::runtime_error("Cannot create mod settings controls");
    SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    dialog_ui::style_control(child);
    return child;
}

HWND add_item(Editor& editor, const wchar_t* kind, const wchar_t* caption, DWORD style,
              int x, int y, int width, int height, int id = -1) {
    const auto item = add_control(editor.viewport, kind, caption, style, x, y, width, height, id);
    editor.items.push_back({item, {x, y, x + width, y + height}});
    return item;
}

std::wstring display_value(const Editor& editor, const Option& option, std::string_view value) {
    if (option.kind == Kind::boolean) {
        return value == "true"
            ? text(editor.language, L"An", L"On", L"Activé", L"Attivo", L"Activado")
            : text(editor.language, L"Aus", L"Off", L"Désactivé", L"Disattivo", L"Desactivado");
    }
    auto display = additive_mods::to_wide(value);
    if (option.kind == Kind::decimal && editor.language != "en")
        std::ranges::replace(display, L'.', L',');
    return display;
}

void clear_status(HWND window, std::string_view language) {
    SetDlgItemTextW(window, status_id, L"");
    SetDlgItemTextW(window, IDCANCEL, text(language, L"Abbrechen", L"Cancel", L"Annuler", L"Annulla", L"Cancelar"));
}

void scroll_to(Editor& editor, int desired) {
    RECT area{};
    GetClientRect(editor.viewport, &area);
    editor.scroll = std::clamp(desired, 0, std::max<int>(0, editor.height - area.bottom));
    SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS};
    info.nMax = std::max(0, editor.height - 1);
    info.nPage = static_cast<UINT>(area.bottom);
    info.nPos = editor.scroll;
    SetScrollInfo(editor.viewport, SB_VERT, &info, TRUE);
    // Copying clipped pixels between sibling controls leaves fragments behind.
    // Move everything first, then repaint the viewport and nested edit controls.
    constexpr UINT flags = SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER |
                           SWP_NOCOPYBITS | SWP_NOREDRAW;
    auto batch = BeginDeferWindowPos(static_cast<int>(editor.items.size()));
    for (const auto& item : editor.items) {
        if (!batch) break;
        batch = DeferWindowPos(batch, item.window, nullptr, item.bounds.left,
                               item.bounds.top - editor.scroll, 0, 0, flags);
    }
    if (!batch || !EndDeferWindowPos(batch)) {
        for (const auto& item : editor.items)
            SetWindowPos(item.window, nullptr, item.bounds.left, item.bounds.top - editor.scroll, 0, 0, flags);
    }
    RedrawWindow(editor.viewport, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
}

LRESULT CALLBACK viewport_proc(HWND viewport, UINT message, WPARAM wparam, LPARAM lparam,
                               UINT_PTR, DWORD_PTR context) noexcept {
    auto& editor = *reinterpret_cast<Editor*>(context);
    if (message == WM_COMMAND && HIWORD(wparam) == RMB_WIDGET_CHANGED) {
        clear_status(GetParent(viewport), editor.language);
        return 0;
    }
    if (message == WM_CTLCOLORSTATIC || message == WM_CTLCOLOREDIT || message == WM_CTLCOLORBTN)
        return SendMessageW(GetParent(viewport), message, wparam, lparam);
    if (message == WM_MOUSEWHEEL) {
        editor.wheel_delta += GET_WHEEL_DELTA_WPARAM(wparam);
        const auto steps = editor.wheel_delta / WHEEL_DELTA;
        editor.wheel_delta %= WHEEL_DELTA;
        if (steps) scroll_to(editor, editor.scroll - steps * 54);
        return 0;
    }
    if (message == WM_VSCROLL && !lparam) {
        SCROLLINFO info{sizeof(info), SIF_ALL};
        GetScrollInfo(viewport, SB_VERT, &info);
        int target = info.nPos;
        switch (LOWORD(wparam)) {
        case SB_LINEUP: target -= 24; break;
        case SB_LINEDOWN: target += 24; break;
        case SB_PAGEUP: target -= static_cast<int>(info.nPage); break;
        case SB_PAGEDOWN: target += static_cast<int>(info.nPage); break;
        case SB_THUMBPOSITION:
        case SB_THUMBTRACK: target = info.nTrackPos; break;
        case SB_TOP: target = 0; break;
        case SB_BOTTOM: target = editor.height; break;
        default: return 0;
        }
        scroll_to(editor, target);
        return 0;
    }
    if (message == WM_COMMAND && HIWORD(wparam) == RMB_WIDGET_FOCUSED) {
        const auto item = std::ranges::find(editor.items, reinterpret_cast<HWND>(lparam), &Item::window);
        if (item != editor.items.end()) {
            RECT rect{};
            GetClientRect(viewport, &rect);
            if (item->bounds.top < editor.scroll)
                scroll_to(editor, item->bounds.top - 8);
            else if (item->bounds.bottom > editor.scroll + rect.bottom)
                scroll_to(editor, item->bounds.bottom - rect.bottom + 8);
        }
        return 0;
    }
    return DefSubclassProc(viewport, message, wparam, lparam);
}

std::wstring range_text(const Editor& editor, const Option& option) {
    const auto value = [&](std::int64_t number) {
        return display_value(editor, option, value_text(option.kind, number));
    };
    auto result = std::wstring(text(editor.language, L"Standard", L"Default", L"Par défaut", L"Predefinito", L"Predeterminado")) +
        L" " + display_value(editor, option, option.default_value);
    if (option.kind != Kind::boolean) {
        result += L"  ·  " + value(option.minimum) + L" – " + value(option.maximum) + L"  ·  " +
            text(editor.language, L"Schritt", L"Step", L"Pas", L"Passo", L"Paso") + L" " + value(option.step);
    }
    if (editor.switches.empty()) {
        result += L"  ·  ";
        result += option.scope == Scope::startup
            ? text(editor.language, L"Spielstart", L"Game startup", L"Démarrage", L"Avvio", L"Inicio")
            : text(editor.language, L"Partie", L"Match", L"Partie", L"Partita", L"Partida");
        result += L"  ·  ";
        if (!option.network_mode)
            result += text(editor.language, L"MP wie Mod", L"MP as mod", L"MP selon le mod", L"MP come la mod", L"MP según el mod");
        else if (*option.network_mode == additive_mods::NetworkMode::clientside)
            result += text(editor.language, L"Lokal", L"Local", L"Local", L"Locale", L"Local");
        else
            result += text(editor.language, L"MP identisch", L"Must match in MP", L"Identique en MP", L"Uguale in MP", L"Igual en MP");
    }
    return result;
}

void add_rows(Editor& editor, int width) {
    editor.fields.reserve(editor.manifest.options.size());
    std::wstring group;
    int y = 12;
    const auto measure = [&](const std::wstring& caption, int available) {
        RECT bounds{0, 0, available, 0};
        const auto dc = GetDC(editor.viewport);
        if (!dc) throw std::runtime_error("Could not measure mod settings label");
        const auto old = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
        DrawTextW(dc, caption.c_str(), -1, &bounds, DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX);
        SelectObject(dc, old);
        ReleaseDC(editor.viewport, dc);
        return static_cast<int>(bounds.bottom);
    };
    const int line = measure(L"Ag", width - 24);
    const auto add_label = [&](const std::wstring& caption) {
        const int height = std::max(line, measure(caption, width - 28)) + 2;
        add_item(editor, L"STATIC", caption.c_str(), SS_LEFT | SS_NOPREFIX, 12, y, width - 24, height);
        y += height + 4;
    };
    for (std::size_t index = 0; index < editor.manifest.options.size(); ++index) {
        const auto& option = editor.manifest.options[index];
        const auto label = display_text(option, editor.language);
        if (label.group != group) {
            group = label.group;
            if (index > 0) {
                add_item(editor, L"STATIC", L"", SS_ETCHEDHORZ, 12, y, width - 24, 2);
                y += 10;
            }
            if (!group.empty()) {
                const auto height = measure(group, width - 28) + 4;
                add_item(editor, L"STATIC", group.c_str(), SS_CENTER | SS_NOPREFIX, 12, y, width - 24, height);
                y += height + 4;
            }
        }
        static_assert(static_cast<int>(Control::checkbox) == RMB_WIDGET_CHECKBOX &&
                      static_cast<int>(Control::text) == RMB_WIDGET_TEXT &&
                      static_cast<int>(Control::number) == RMB_WIDGET_NUMBER &&
                      static_cast<int>(Control::slider) == RMB_WIDGET_SLIDER &&
                      static_cast<int>(Control::slider_number) == RMB_WIDGET_SLIDER_NUMBER);
        const auto title = label.name + (label.unit.empty() ? L"" : L" (" + label.unit + L")");
        const auto kind = option.kind == Kind::boolean ? RMB_SETTING_BOOLEAN :
                          option.kind == Kind::integer ? RMB_SETTING_INTEGER : RMB_SETTING_DECIMAL;
        int field_height = std::max({26, line + 12, GetSystemMetrics(SM_CYVSCROLL) * 2});
        if (option.kind == Kind::boolean)
            field_height = std::max(field_height, measure(title, width - 40 - GetSystemMetrics(SM_CXMENUCHECK)) + 8);
        else
            add_label(title);
        const RONModBaseSettingWidgetConfigV1 field{
            sizeof(field), static_cast<std::uint32_t>(option.control),
            {sizeof(field.constraint), static_cast<std::uint32_t>(kind), option.minimum, option.maximum, option.step},
            numeric_value(option, editor.values.at(option.id)), title.c_str(), editor.language == "en" ? L'.' : L','
        };
        const RECT bounds{12, y, width - 12, y + field_height};
        const auto widget = setting_widgets().create(editor.viewport, field_base + static_cast<std::uint32_t>(index),
                                                      &bounds, &field);
        if (!widget) throw std::runtime_error("Cannot create mod settings widget");
        editor.fields.push_back(widget);
        editor.items.push_back({widget, bounds});
        y = bounds.bottom + 5;
        add_label(range_text(editor, option));
        if (!label.help.empty()) add_label(label.help);
        y += 12;
    }
    editor.height = y;
    scroll_to(editor, 0);
}

void save_values(const Editor& editor, const Values& values) {
    if (editor.draft) {
        (*editor.draft)[{editor.manifest.plugin, editor.manifest.id}] = values;
        return;
    }
    save_preset(editor.manifest, !editor.manifest.bindings.empty() && pilot_editor(editor.source)
        ? pilot_presets(editor.profile) : preset_directory(editor.profile, editor.manifest.plugin), values);
}

Values read_fields(const Editor& editor) {
    Values raw;
    for (std::size_t index = 0; index < editor.fields.size(); ++index) {
        const auto& option = editor.manifest.options[index];
        std::int64_t value{};
        if (!setting_widgets().get_value(editor.fields[index], &value))
            throw std::runtime_error("Cannot read mod settings widget");
        raw.emplace(option.id, value_text(option.kind, value));
    }
    return resolve(editor.manifest, raw);
}

void update_fields(const Editor& editor, const Values& values) {
    for (std::size_t index = 0; index < editor.fields.size(); ++index) {
        const auto& option = editor.manifest.options[index];
        if (!setting_widgets().set_value(editor.fields[index], numeric_value(option, values.at(option.id))))
            throw std::runtime_error("Cannot update mod settings widget");
    }
}

void refresh_presets(HWND window, const Editor& editor, const wchar_t* name) {
    const auto combo = GetDlgItem(window, preset_id);
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    for (const auto& entry : named::list(editor.profile, editor.manifest))
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(entry.c_str()));
    SetWindowTextW(combo, name);
}

void preset_bar(HWND window, const Editor& editor, int width) {
    const auto lang = editor.language;
    const int button = std::min(94, width / 5);
    const int field = width - 3 * (button + 5);
    const auto combo = add_control(window, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_AUTOHSCROLL |
                                   CBS_DROPDOWN, 12, 12, field, 220, preset_id);
    SendMessageW(combo, CB_LIMITTEXT, named::max_name, 0);
    SendMessageW(combo, CB_SETCUEBANNER, 0, reinterpret_cast<LPARAM>(
        text(lang, L"Vorlagenname", L"Preset name", L"Préréglage", L"Nome preset", L"Preajuste")));
    const int x = field + 17;
    add_control(window, L"BUTTON", text(lang, L"Laden", L"Load", L"Charger", L"Carica", L"Cargar"),
                WS_TABSTOP, x, 10, button, 26, load_id);
    add_control(window, L"BUTTON", text(lang, L"Als Vorlage", L"Save preset", L"Enregistrer", L"Salva preset", L"Guardar"),
                WS_TABSTOP, x + button + 5, 10, button, 26, store_id);
    add_control(window, L"BUTTON", text(lang, L"Löschen", L"Delete", L"Supprimer", L"Elimina", L"Eliminar"),
                WS_TABSTOP, x + 2 * (button + 5), 10, button, 26, delete_id);
}

void preset_action(HWND window, Editor& editor, int id) {
    const auto lang = editor.language;
    wchar_t buffer[named::max_name + 2]{};
    GetDlgItemTextW(window, preset_id, buffer, static_cast<int>(std::size(buffer)));
    const std::wstring name(buffer);
    if (!named::valid(name)) {
        SetDlgItemTextW(window, status_id, text(lang, L"Bitte einen gültigen Vorlagennamen eingeben.",
            L"Enter a valid preset name.", L"Saisissez un nom valide.", L"Inserisci un nome valido.",
            L"Introduce un nombre válido."));
        SetFocus(GetDlgItem(window, preset_id));
        return;
    }
    const auto slot = named::slot(editor.profile, editor.manifest, name);
    const bool exists = fs::is_regular_file(named::file(slot, editor.manifest));
    if (!exists && id != store_id) {
        SetDlgItemTextW(window, status_id, text(lang, L"Vorlage nicht gefunden.", L"Preset not found.",
            L"Préréglage introuvable.", L"Preset non trovato.", L"Preajuste no encontrado."));
        return;
    }
    if (exists && id != load_id) {
        const auto question = id == delete_id
            ? text(lang, L"Vorlage löschen?", L"Delete preset?", L"Supprimer le préréglage?",
                   L"Eliminare il preset?", L"¿Eliminar el preajuste?")
            : text(lang, L"Vorlage ersetzen?", L"Replace preset?", L"Remplacer le préréglage?",
                   L"Sostituire il preset?", L"¿Reemplazar el preajuste?");
        if (MessageBoxW(window, (std::wstring(question) + L"\n" + name).c_str(), L"RONModBase",
                        MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
    }
    if (id == load_id) {
        // Loading edits the draft only. Persist through the regular Save / Apply path.
        update_fields(editor, named::load(editor.profile, editor.manifest, name));
        clear_status(window, lang);
        SetDlgItemTextW(window, status_id, text(lang, L"Vorlage geladen. Zum Übernehmen speichern.",
            L"Preset loaded. Save to apply.", L"Préréglage chargé. Enregistrez pour appliquer.",
            L"Preset caricato. Salva per applicare.", L"Preajuste cargado. Guarda para aplicar."));
    } else if (id == store_id) {
        save_preset(editor.manifest, slot, read_fields(editor));
        refresh_presets(window, editor, name.c_str());
        SetDlgItemTextW(window, status_id, text(lang, L"Vorlage gespeichert.", L"Preset saved.",
            L"Préréglage enregistré.", L"Preset salvato.", L"Preajuste guardado."));
    } else {
        named::erase(editor.profile, editor.manifest, name);
        refresh_presets(window, editor, L"");
        SetDlgItemTextW(window, status_id, text(lang, L"Vorlage gelöscht.", L"Preset deleted.",
            L"Préréglage supprimé.", L"Preset eliminato.", L"Preajuste eliminado."));
    }
}

void save_editor(HWND window, Editor& editor) {
    const auto values = read_fields(editor);
    if (!editor.switches.empty()) {
        editor.values = values;
        EndDialog(window, IDOK);
        return;
    }
    std::wstring name;
    const bool virtual_xml = !editor.manifest.bindings.empty() && pilot_editor(editor.source);
    if (virtual_xml)
        pilot_snapshot(editor.game, editor.profile, &values, editor.source);
    else if (!editor.manifest.bindings.empty())
        name = deploy_configured_package(editor.game, editor.source, editor.manifest, values).filename().wstring();
    save_values(editor, values);
    if (editor.draft) { EndDialog(window, IDOK); return; }
    const auto note = virtual_xml
        ? std::wstring(text(editor.language,
            L"Für Solo vorbereitet. Starte das Spiel neu und wähle dieselbe Mod.",
            L"Prepared for Solo. Restart the game and select the same mod.",
            L"Prêt pour le solo. Relancez le jeu et sélectionnez le même mod.",
            L"Pronto per il gioco singolo. Riavvia il gioco e seleziona la stessa mod.",
            L"Preparado para un jugador. Reinicia el juego y selecciona el mismo mod."))
        : name.empty()
        ? std::wstring(text(editor.language, L"Gespeichert. Die Einstellungen gelten nach dem nächsten Spielstart.",
                            L"Saved. The settings take effect the next time the game starts.",
                            L"Enregistré. Les réglages s'appliquent au prochain démarrage du jeu.",
                            L"Salvato. Le impostazioni saranno attive al prossimo avvio del gioco.",
                            L"Guardado. Los ajustes se aplicarán al volver a iniciar el juego."))
        : text(editor.language, L"Gespeichert. Lade die Assets neu und wähle das Paket oder sein Skript: ",
               L"Saved. Reload Assets, then select the package or its script: ",
               L"Enregistré. Rechargez les ressources, puis sélectionnez le module ou son script : ",
               L"Salvato. Ricarica le risorse e seleziona il pacchetto o il suo script: ",
               L"Guardado. Recarga los recursos y selecciona el paquete o su script: ") + name;
    SetDlgItemTextW(window, status_id, note.c_str());
    SetDlgItemTextW(window, IDCANCEL, text(editor.language, L"Schließen", L"Close", L"Fermer", L"Chiudi", L"Cerrar"));
}

void size_editor(HWND window, int desired_height) noexcept {
    RECT client{}, frame{};
    GetClientRect(window, &client);
    GetWindowRect(window, &frame);
    const auto frame_width = frame.right - frame.left - client.right;
    const auto frame_height = frame.bottom - frame.top - client.bottom;
    const auto owner = GetWindow(window, GW_OWNER);
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(MonitorFromWindow(owner ? owner : window, MONITOR_DEFAULTTONEAREST), &info)) return;
    RECT area = info.rcWork;
    RECT owner_client{};
    if (owner && GetClientRect(owner, &owner_client)) {
        MapWindowPoints(owner, nullptr, reinterpret_cast<POINT*>(&owner_client), 2);
        RECT overlap{};
        if (IntersectRect(&overlap, &area, &owner_client) &&
            overlap.right - overlap.left >= 350 && overlap.bottom - overlap.top >= 230)
            area = overlap;
    }
    const auto width = std::min(frame.right - frame.left, area.right - area.left - 16);
    const auto height = std::min(static_cast<LONG>(desired_height) + frame_height, area.bottom - area.top - 16);
    if (width <= frame_width || height <= frame_height) return;
    SetWindowPos(window, nullptr, area.left + (area.right - area.left - width) / 2,
                 area.top + (area.bottom - area.top - height) / 2, width, height,
                 SWP_NOZORDER | SWP_NOACTIVATE);
}

INT_PTR CALLBACK dialog(HWND window, UINT message, WPARAM wparam, LPARAM lparam) noexcept {
    auto* editor = reinterpret_cast<Editor*>(GetWindowLongPtrW(window, DWLP_USER));
    try {
        if (message == WM_INITDIALOG) {
            editor = reinterpret_cast<Editor*>(lparam);
            SetWindowLongPtrW(window, DWLP_USER, reinterpret_cast<LONG_PTR>(editor));
            dialog_ui::initialize(window);
            const auto title = editor->title.empty() ? additive_mods::to_wide(editor->manifest.id)
                                                      : std::wstring(editor->title);
            SetWindowTextW(window, (std::wstring(text(editor->language, L"Mod-Einstellungen", L"Mod settings",
                L"Réglages du mod", L"Impostazioni della mod", L"Ajustes del mod")) + L" - " + title).c_str());
            RECT area{};
            GetClientRect(window, &area);
            size_editor(window, area.bottom);
            GetClientRect(window, &area);
            const int width = area.right - 24;
            const int bar = editor->switches.empty() ? 36 : 0;
            if (bar) preset_bar(window, *editor, width);
            editor->viewport = add_control(window, L"STATIC", L"", WS_VSCROLL | WS_CLIPCHILDREN | WS_BORDER,
                                           12, 12 + bar, width, area.bottom - 132 - bar, viewport_id, WS_EX_CONTROLPARENT);
            if (!SetWindowSubclass(editor->viewport, viewport_proc, 1, reinterpret_cast<DWORD_PTR>(editor)))
                throw std::runtime_error("Could not initialize mod settings viewport");
            RECT viewport_area{};
            GetClientRect(editor->viewport, &viewport_area);
            add_rows(*editor, viewport_area.right);
            size_editor(window, std::min<int>(area.bottom, std::max(120, editor->height + 4) + 132 + bar));
            GetClientRect(window, &area);
            SetWindowPos(editor->viewport, nullptr, 12, 12 + bar, width, area.bottom - 132 - bar,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            scroll_to(*editor, 0);
            add_control(window, L"STATIC", L"", SS_LEFT | SS_NOPREFIX, 12, area.bottom - 116, width, 60, status_id);
            if (!editor->manifest.bindings.empty() && pilot_editor(editor->source))
                SetDlgItemTextW(window, status_id, text(editor->language,
                    L"Virtuelle XML (Solo-Test). Speichern erstellt keine zweite Mod. Änderungen gelten nach dem Neustart.",
                    L"Virtual XML (Solo test). Saving keeps one mod. Changes apply after restart.",
                    L"XML virtuel (test solo). Un seul mod. Modifications après redémarrage.",
                    L"XML virtuale (test singolo). Una sola mod. Modifiche dopo il riavvio.",
                    L"XML virtual (prueba individual). Un solo mod. Cambios al reiniciar."));
            const auto button_width = std::min<int>(155, (width - 16) / 3);
            add_control(window, L"BUTTON", text(editor->language, L"Standardwerte", L"Defaults", L"Valeurs par défaut",
                                               L"Valori predefiniti", L"Valores iniciales"),
                        WS_TABSTOP, 12, area.bottom - 42, button_width, 30, reset_id);
            add_control(window, L"BUTTON", text(editor->language, L"Speichern", L"Save", L"Enregistrer", L"Salva", L"Guardar"),
                        WS_TABSTOP | BS_DEFPUSHBUTTON, area.right - 20 - 2 * button_width, area.bottom - 42, button_width, 30, IDOK);
            add_control(window, L"BUTTON", text(editor->language, L"Abbrechen", L"Cancel", L"Annuler", L"Annulla", L"Cancelar"),
                        WS_TABSTOP, area.right - 12 - button_width, area.bottom - 42, button_width, 30, IDCANCEL);
            return TRUE;
        }
        if (const auto themed = dialog_ui::handle_message(window, message, wparam, lparam)) return *themed;
        if (!editor) return FALSE;
        if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
            EndDialog(window, IDCANCEL);
            return TRUE;
        }
        if (message == WM_MOUSEWHEEL && editor->viewport) {
            SendMessageW(editor->viewport, message, wparam, lparam);
            return TRUE;
        }
        if (message != WM_COMMAND) return FALSE;
        const int id = LOWORD(wparam);
        if (id == preset_id && HIWORD(wparam) == CBN_DROPDOWN) {
            wchar_t name[named::max_name + 2]{};
            GetDlgItemTextW(window, preset_id, name, static_cast<int>(std::size(name)));
            refresh_presets(window, *editor, name);
            return TRUE;
        }
        if (id >= load_id && id <= delete_id && GetDlgItem(window, preset_id)) {
            preset_action(window, *editor, id);
            return TRUE;
        }
        if (id == reset_id) {
            editor->values = resolve(editor->manifest);
            editor->reset = true;
            for (const auto& option : editor->switches)
                editor->values.at(option.id) = value_text(Kind::boolean, option.inherited);
            clear_status(window, editor->language);
            update_fields(*editor, editor->values);
            return TRUE;
        }
        if (id == IDOK) {
            save_editor(window, *editor);
            return TRUE;
        }
    } catch (const std::exception& error) {
        runtime_event(std::string("mod_settings: ") + error.what());
        const auto language = editor ? editor->language : game_language::active_or_english();
        const auto failure = text(language, L"Die Einstellungen konnten nicht verarbeitet werden. Weitere Informationen stehen im Log.",
                                  L"Could not process the settings. See the log for details.",
                                  L"Impossible de traiter les réglages. Consultez le journal pour les détails.",
                                  L"Impossibile elaborare le impostazioni. Consulta il registro per i dettagli.",
                                  L"No se pudieron procesar los ajustes. Consulta el registro para más detalles.");
        if (message == WM_INITDIALOG) {
            dialog_ui::notice(window, L"RONModBase", failure, L"OK");
            EndDialog(window, IDCANCEL);
        } else {
            SetDlgItemTextW(window, status_id, failure);
        }
        return TRUE;
    }
    return FALSE;
}

struct alignas(DWORD) DialogTemplate {
    DLGTEMPLATE header;
    WORD menu, window_class, title;
};

struct PluginChoices {
    std::span<const std::string> plugins;
    std::string_view language;
};

INT_PTR CALLBACK choose_plugin(HWND window, UINT message, WPARAM wparam, LPARAM lparam) noexcept {
    constexpr int plugin_list = 100;
    try {
        if (message == WM_INITDIALOG) {
            const auto& [plugins, language] = *reinterpret_cast<const PluginChoices*>(lparam);
            dialog_ui::initialize(window);
            SetWindowTextW(window, text(language, L"Plugin-Einstellungen", L"Plugin settings", L"Réglages des extensions",
                                        L"Impostazioni dei plugin", L"Ajustes de complementos"));
            RECT area{};
            GetClientRect(window, &area);
            const auto list = add_control(window, L"LISTBOX", L"", WS_TABSTOP | WS_BORDER | WS_VSCROLL | LBS_NOTIFY,
                                          12, 12, area.right - 24, area.bottom - 66, plugin_list);
            for (const auto& plugin : plugins) {
                const auto display = additive_mods::to_wide(plugin);
                SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(display.c_str()));
            }
            SendMessageW(list, LB_SETCURSEL, 0, 0);
            add_control(window, L"BUTTON", text(language, L"Öffnen", L"Open", L"Ouvrir", L"Apri", L"Abrir"),
                        WS_TABSTOP | BS_DEFPUSHBUTTON, area.right - 244, area.bottom - 42, 110, 30, IDOK);
            add_control(window, L"BUTTON", text(language, L"Abbrechen", L"Cancel", L"Annuler", L"Annulla", L"Cancelar"),
                        WS_TABSTOP, area.right - 122, area.bottom - 42, 110, 30, IDCANCEL);
            return TRUE;
        }
        if (const auto themed = dialog_ui::handle_message(window, message, wparam, lparam)) return *themed;
        if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
            EndDialog(window, 0);
            return TRUE;
        }
        if (message == WM_COMMAND && (LOWORD(wparam) == IDOK ||
            (LOWORD(wparam) == plugin_list && HIWORD(wparam) == LBN_DBLCLK))) {
            const auto selected = SendDlgItemMessageW(window, plugin_list, LB_GETCURSEL, 0, 0);
            if (selected != LB_ERR) EndDialog(window, selected + 1);
            return TRUE;
        }
    } catch (const std::exception& error) {
        runtime_event(std::string("native settings selector: ") + error.what());
        EndDialog(window, -1);
        return TRUE;
    }
    return FALSE;
}

std::optional<std::size_t> choose_native_plugin(HWND owner, std::span<const std::string> plugins,
                                                std::string_view language) {
    if (plugins.empty()) return std::nullopt;
    if (plugins.size() == 1) return 0;
    const PluginChoices choices{plugins, language};
    const DialogTemplate layout{{WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN | DS_MODALFRAME | DS_CENTER,
                                0, 0, 0, 0, 265, 150}, 0, 0, 0};
    const auto choice = DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.header, owner, choose_plugin,
                                               reinterpret_cast<LPARAM>(&choices));
    if (choice == -1) throw std::runtime_error("Could not open mod settings selector");
    if (choice <= 0 || static_cast<std::size_t>(choice) > plugins.size()) return std::nullopt;
    return static_cast<std::size_t>(choice - 1);
}

INT_PTR run_editor(HWND owner, Editor& editor) {
    const DialogTemplate layout{{WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN | DS_MODALFRAME | DS_CENTER,
                                0, 0, 0, 0, 354, 270}, 0, 0, 0};
    const auto result = DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.header, owner, dialog,
                                                reinterpret_cast<LPARAM>(&editor));
    if (result == -1) throw std::runtime_error("Could not open mod settings dialog");
    return result;
}

void edit_manifest(HWND owner, const fs::path& game, const fs::path& profile, const fs::path& file,
                   std::string_view plugin, bool allow_custom, std::string_view language, DraftValues* draft = nullptr,
                   std::wstring_view title = {}) {
    auto manifest = load_manifest(file);
    if (manifest.plugin != plugin) throw std::runtime_error("Settings manifest does not belong to this package");
    if (!plugin.empty() && (!manifest.bindings.empty() || std::ranges::any_of(manifest.options, [](const auto& option) {
            return option.scope != Scope::startup;
        })))
        throw std::runtime_error("Native plugin settings require startup scope and cannot bind game data");
    const auto key = std::pair(manifest.plugin, manifest.id);
    auto values = draft && draft->contains(key) ? resolve(manifest, draft->at(key)) :
        load_preset(manifest, !manifest.bindings.empty() && pilot_editor(file.parent_path())
            ? pilot_presets(profile) : preset_directory(profile, manifest.plugin));
    Editor editor{std::move(manifest), std::move(values), profile, game, file.parent_path(), language};
    editor.title = title;
    editor.draft = draft;
    if (allow_custom && edit_custom_native_settings(owner, editor.manifest, editor.values,
        [&](const Values& accepted) { save_values(editor, accepted); })) return;
    run_editor(owner, editor);
}
}

bool has_package_settings(const fs::path& selection) noexcept {
    try {
        if (selection.empty()) return false;
        const auto file = selection / manifest_filename;
        return fs::is_regular_file(file) && load_manifest(file).plugin.empty();
    } catch (...) {
        return false;
    }
}

bool has_native_settings(const fs::path&) noexcept {
    try { return !loaded_native_settings_plugins().empty(); }
    catch (...) { return false; }
}

void edit_package_settings(HWND owner, const fs::path& game, const fs::path& profile, const fs::path& selection) {
    if (has_package_settings(selection))
        edit_manifest(owner, game, profile, selection / manifest_filename, {}, false, game_language::active_or_english());
}

void edit_native_settings(HWND owner, const fs::path& game, const fs::path& profile) {
    const auto language = game_language::active_or_english();
    const auto plugins = loaded_native_settings_plugins();
    std::vector<std::string> ids;
    for (const auto& plugin : plugins) ids.push_back(plugin.id);
    const auto choice = choose_native_plugin(owner, ids, language);
    if (!choice) return;
    const auto& plugin = plugins[*choice];
    const auto file = plugin.manifest.empty() ? native_manifest(profile, plugin.id) : plugin.manifest;
    edit_manifest(owner, game, profile, file, plugin.id, true, language);
}

std::optional<StartupSwitchEdits> edit_startup_switches(HWND owner, std::wstring_view package_name,
    std::span<const StartupSwitch> switches, bool german) {
    if (switches.empty()) return std::nullopt;
    Editor editor{};
    editor.language = german ? "de" : "en";
    editor.title = package_name;
    editor.switches = switches;
    for (const auto& entry : switches) {
        Option option;
        option.id = entry.id;
        option.name = entry.name;
        option.help = entry.help;
        option.kind = Kind::boolean;
        option.scope = Scope::startup;
        option.control = Control::checkbox;
        option.minimum = 0;
        option.maximum = 1;
        option.step = 1;
        option.default_value = value_text(Kind::boolean, entry.package_default);
        editor.manifest.options.push_back(std::move(option));
        editor.values.emplace(entry.id, value_text(Kind::boolean, entry.selected));
    }
    if (run_editor(owner, editor) != IDOK) return std::nullopt;

    StartupSwitchEdits edits{{}, editor.reset};
    for (const auto& entry : switches) {
        const auto value = editor.values.at(entry.id) == "true";
        if (value != (edits.reset ? entry.inherited : entry.selected))
            edits.changes.emplace(entry.id, value);
    }
    return edits;
}

std::vector<std::string> configured_native_plugins(const fs::path& profile, const Config& config) {
    std::vector<std::string> plugins;
    for (const auto& entry : config.plugins) {
        const auto& plugin = entry.first;
        std::error_code error;
        const auto dll = profile.parent_path() / L"plugins" / (plugin + ".dll");
        if (fs::is_regular_file(dll, error) && fs::is_regular_file(native_source(profile, plugin, dll), error))
            plugins.push_back(plugin);
    }
    return plugins;
}

void edit_configured_native_settings(HWND owner, const fs::path& profile,
    std::span<const std::string> plugins, bool german, DraftValues* draft) {
    const auto language = german ? "de" : "en";
    if (const auto choice = choose_native_plugin(owner, plugins, language)) {
        const auto& plugin = plugins[*choice];
        const auto dll = profile.parent_path() / L"plugins" / (plugin + ".dll");
        edit_manifest(owner, {}, profile, native_source(profile, plugin, dll), plugin, false, language, draft);
    }
}

void edit_managed_native_settings(HWND owner, const fs::path& profile, const fs::path& manifest,
    std::string_view plugin, bool german, DraftValues* draft, std::wstring_view title) {
    edit_manifest(owner, {}, profile, manifest, plugin, false, german ? "de" : "en", draft, title);
}
}
