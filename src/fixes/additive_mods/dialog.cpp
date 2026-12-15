#include "dialog.hpp"
#include "xml_combination.hpp"
#include "core/dialog_ui.hpp"
#include "core/platform.hpp"

#include <commctrl.h>
#include <richedit.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace rf::additive_mods {
namespace {

using dialog_ui::text;

enum Control : int {
    available_title = 200, available, add, remove, order_title, order, up, down, details,
    conflict_title, table, history_title, history, choice_title, choice, name_title, name_edit,
    status, detail_summary, detail_body, file_title, file_filter, search_title, search_edit, open_only,
    mod_page, mod_previous, mod_next
};
constexpr int first_mod_column = 3;
constexpr int max_mod_columns = 5;
constexpr int result_column = first_mod_column + max_mod_columns;

#pragma pack(push, 2)
struct EmptyTemplate {
    DLGTEMPLATE header;
    WORD menu{};
    WORD window_class{};
    WORD title{};
};
#pragma pack(pop)
static_assert(sizeof(EmptyTemplate) == 24);

int px(HWND window, int value) {
    auto dc = GetDC(window);
    if (!dc) return value;
    const auto dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(window, dc);
    return MulDiv(value, dpi, 96);
}

std::wstring window_text(HWND window) {
    std::wstring result(static_cast<std::size_t>(GetWindowTextLengthW(window)) + 1, L'\0');
    result.resize(GetWindowTextW(window, result.data(), static_cast<int>(result.size())));
    return result;
}

HWND control(HWND dialog, int id, const wchar_t* class_name, const wchar_t* title, DWORD style,
             DWORD extended_style = 0) {
    auto child = CreateWindowExW(extended_style, class_name, title, WS_CHILD | WS_VISIBLE | style,
                                0, 0, 0, 0, dialog,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(dialog, GWLP_HINSTANCE)), nullptr);
    if (!child) throw std::runtime_error("Could not create a dialog control");
    SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), FALSE);
    dialog_ui::style_control(child);
    return child;
}

void place(HWND dialog, int id, int x, int y, int width, int height) {
    MoveWindow(GetDlgItem(dialog, id), x, y, (std::max)(width, 0), (std::max)(height, 0), TRUE);
}

std::wstring with_crlf(std::wstring_view input) {
    std::wstring result;
    result.reserve(input.size());
    for (const auto ch : input) {
        if (ch == L'\n' && (result.empty() || result.back() != L'\r')) result += L'\r';
        result += ch;
    }
    return result;
}

void report_error(HWND owner, const std::exception& error) noexcept {
    runtime_event(error.what());
    const auto caption = text(L"Die Aktion konnte nicht abgeschlossen werden.",
        L"The action could not be completed.", L"Impossible de terminer l’action.",
        L"Impossibile completare l’operazione.", L"No se pudo completar la acción.");
    if (GetDlgItem(owner, status)) {
        SetDlgItemTextW(owner, status, caption);
    } else {
        dialog_ui::notice(owner, L"RONModBase", caption, L"OK");
    }
}

template<DLGPROC Callback, class State>
INT_PTR show_modal(HWND owner, State& state, bool resizable) {
    alignas(DWORD) EmptyTemplate layout{};
    layout.header.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_CENTER | DS_MODALFRAME;
    if (resizable) layout.header.style |= WS_THICKFRAME | WS_MAXIMIZEBOX;
    layout.header.cx = 457;
    layout.header.cy = 326;
    return DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.header, owner, Callback,
                                   reinterpret_cast<LPARAM>(&state));
}

template<class State>
State* dialog_state(HWND window) {
    return reinterpret_cast<State*>(GetWindowLongPtrW(window, DWLP_USER));
}

void minimum_size(HWND window, LPARAM data, int width, int height) {
    auto& size = *reinterpret_cast<MINMAXINFO*>(data);
    size.ptMinTrackSize.x = px(window, width);
    size.ptMinTrackSize.y = px(window, height);
}

struct DetailsState {
    const ModMetadata& mod;
    bool use_rich_edit;
};

void add_rich_run(HWND edit, const DescriptionRun& run) {
    SendMessageW(edit, EM_SETSEL, static_cast<WPARAM>(-1), static_cast<LPARAM>(-1));
    CHARFORMAT2W format{};
    format.cbSize = sizeof(format);
    format.dwMask = CFM_BOLD | CFM_ITALIC | CFM_SIZE | CFM_FACE;
    format.dwEffects = (run.bold || run.heading ? CFE_BOLD : 0) | (run.italic ? CFE_ITALIC : 0);
    format.yHeight = run.heading ? 290 : 210;
    wcscpy_s(format.szFaceName, L"Segoe UI");
    SendMessageW(edit, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&format));
    const auto text = with_crlf(run.text);
    SendMessageW(edit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text.c_str()));
}

void initialize_details(HWND window, const DetailsState& details_state) {
    const auto& mod = details_state.mod;
    SetWindowTextW(window, mod.name.c_str());
    control(window, detail_summary, L"STATIC", mod.version.c_str(), SS_LEFT | SS_NOPREFIX);
    auto body = control(window, detail_body, details_state.use_rich_edit ? MSFTEDIT_CLASS : L"EDIT", L"",
                        WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_NOHIDESEL,
                        WS_EX_CLIENTEDGE);
    std::wstring facts;
    if (!mod.id.empty()) {
        facts = text(L"Paket-ID: ", L"Package ID: ", L"Identifiant du paquet : ", L"ID del pacchetto: ", L"ID del paquete: ");
        facts += to_wide(mod.id);
        facts += L"\n";
        facts += mod.network_mode == NetworkMode::clientside
            ? text(L"Netzwerkmodus: Nur lokal", L"Network mode: Client-side", L"Mode réseau : local", L"Modalità di rete: locale", L"Modo de red: local")
            : text(L"Netzwerkmodus: Alle Teilnehmer", L"Network mode: All participants", L"Mode réseau : tous les participants", L"Modalità di rete: tutti i partecipanti", L"Modo de red: todos los participantes");
    }
    if (!mod.author.empty()) {
        facts += text(L"\nAutor: ", L"\nAuthor: ", L"\nAuteur : ", L"\nAutore: ", L"\nAutor: ");
        facts += mod.author;
    }
    if (!mod.affects.empty()) {
        facts += text(L"\nBetrifft:", L"\nAffects:", L"\nConcerne :", L"\nRiguarda:", L"\nAfecta a:");
        for (const auto& context : mod.affects) facts += L" " + to_wide(context);
    }
    if (!mod.dependencies.empty()) {
        facts += text(L"\nBenötigt:", L"\nRequires:", L"\nNécessite :", L"\nRichiede:", L"\nRequiere:");
        for (const auto& requirement : mod.dependencies) {
            facts += L" " + to_wide(requirement.id);
            if (requirement.minimum) facts += L" >= " + to_wide(requirement.minimum->text());
            if (requirement.maximum) facts += L" <= " + to_wide(requirement.maximum->text());
        }
    }
    if (!facts.empty()) facts += L"\n\n";
    const bool summary_is_body = mod.description.size() == 1 && mod.description.front().text == mod.summary;
    if (!mod.summary.empty() && !summary_is_body) {
        facts += mod.summary;
        if (!mod.description.empty()) facts += L"\n\n";
    }

    if (details_state.use_rich_edit) {
        SendMessageW(body, EM_EXLIMITTEXT, 0, 1024 * 1024);
        add_rich_run(body, {facts});
        for (const auto& run : mod.description) add_rich_run(body, run);
    } else {
        for (const auto& run : mod.description) facts += run.text;
        SendMessageW(body, EM_LIMITTEXT, 1024 * 1024, 0);
        SetWindowTextW(body, with_crlf(facts).c_str());
    }
    SendMessageW(body, EM_SETSEL, 0, 0);
    SendMessageW(body, EM_SCROLLCARET, 0, 0);
    SendMessageW(body, EM_SETREADONLY, TRUE, 0);
    control(window, IDOK, L"BUTTON", text(L"Schließen", L"Close", L"Fermer", L"Chiudi", L"Cerrar"), WS_TABSTOP | BS_DEFPUSHBUTTON);
}

void layout_details(HWND window) {
    if (!GetDlgItem(window, detail_body)) return;
    RECT rect{};
    GetClientRect(window, &rect);
    const auto edge = px(window, 14);
    const auto header = GetWindowTextLengthW(GetDlgItem(window, detail_summary)) > 0;
    const auto body_top = px(window, header ? 41 : 14);
    place(window, detail_summary, edge, edge, rect.right - 2 * edge, px(window, 20));
    place(window, detail_body, edge, body_top, rect.right - 2 * edge,
          rect.bottom - body_top - px(window, 51));
    place(window, IDOK, rect.right - px(window, 114), rect.bottom - px(window, 38),
          px(window, 100), px(window, 25));
}

INT_PTR CALLBACK details_proc(HWND dialog, UINT code, WPARAM wparam, LPARAM lparam) {
    try {
        if (const auto themed = dialog_ui::handle_message(dialog, code, wparam, lparam)) return *themed;
        switch (code) {
        case WM_INITDIALOG:
            dialog_ui::initialize(dialog);
            initialize_details(dialog, *reinterpret_cast<const DetailsState*>(lparam));
            layout_details(dialog);
            SetFocus(GetDlgItem(dialog, IDOK));
            return FALSE;
        case WM_SIZE:
            layout_details(dialog);
            return TRUE;
        case WM_GETMINMAXINFO:
            minimum_size(dialog, lparam, 460, 300);
            return TRUE;
        case WM_COMMAND:
            if (LOWORD(wparam) != IDOK && LOWORD(wparam) != IDCANCEL) return FALSE;
            [[fallthrough]];
        case WM_CLOSE:
            EndDialog(dialog, 0);
            return TRUE;
        default:
            return FALSE;
        }
    } catch (const std::exception& error) {
        report_error(dialog, error);
        EndDialog(dialog, 0);
        return TRUE;
    }
}

struct CombinationState {
    const std::filesystem::path& game_root;
    const std::span<const ModSource> mods;
    std::vector<std::size_t> order;
    std::vector<std::wstring> source_labels;
    XmlCombinationChoices decisions;
    XmlCombination preview;
    // The list view maps filtered rows back to the full merge.
    std::vector<std::size_t> conflicts;
    std::vector<std::wstring> files;
    std::wstring file;
    std::size_t mod_column_start{};
    std::size_t mod_columns_per_page{3};
    bool refreshing_table{};
    int last_source_list = available;
    bool saved = false;

    CombinationState(const std::filesystem::path& root, std::span<const ModSource> sources)
        : game_root(root), mods(sources) {
        std::map<std::wstring_view, std::size_t> counts;
        for (const auto& source : mods) ++counts[source.metadata.name];
        source_labels.reserve(mods.size());
        for (const auto& source : mods) {
            auto label = source.metadata.name;
            if (!source.metadata.version.empty()) label += L"  (" + source.metadata.version + L")";
            if (counts.at(source.metadata.name) > 1)
                label += L"  [" + source.directory.filename().wstring() + L"]";
            source_labels.push_back(std::move(label));
        }
    }
};

std::wstring field_label(const RuleField& field) {
    if (field.category_data) return field.element + L" / " + field.attribute;
    if (field.element == L"FARMS_PER_CITY_BASE" && field.attribute == L"value")
        return text(L"Farmen pro Stadt", L"Farms per city", L"Fermes par ville", L"Fattorie per città", L"Granjas por ciudad");
    if (field.element == L"COMMERCE_CAP" && field.attribute == L"entry0")
        return text(L"Handelsgrenze im Altertum", L"Ancient Age commerce cap", L"Limite commerciale à l’Antiquité", L"Limite commerciale nell’età antica", L"Límite comercial en la Antigüedad");
    if (field.element == L"COMMERCE_CAP" && field.attribute.starts_with(L"entry") &&
        field.attribute.size() == 6 && field.attribute.back() >= L'1' && field.attribute.back() <= L'7')
        return std::wstring(text(L"Handelsgrenze – Eintrag ", L"Commerce cap – entry ",
            L"Limite commerciale – entrée ", L"Limite commerciale – voce ", L"Límite comercial – entrada ")) +
            std::to_wstring(field.attribute.back() - L'0' + 1);
    return field.element + L" / " + field.attribute;
}

void list_item(HWND list, std::wstring_view label, std::size_t index) {
    const std::wstring text(label);
    const auto item = SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
    if (item == LB_ERR || item == LB_ERRSPACE) throw std::runtime_error("Could not populate the mod list");
    SendMessageW(list, LB_SETITEMDATA, item, static_cast<LPARAM>(index));
    if (const auto dc = GetDC(list)) {
        const auto font = SendMessageW(list, WM_GETFONT, 0, 0);
        const auto previous = font ? SelectObject(dc, reinterpret_cast<HGDIOBJ>(font)) : nullptr;
        SIZE size{};
        if (GetTextExtentPoint32W(dc, text.data(), static_cast<int>(text.size()), &size)) {
            const auto maximum = SendMessageW(list, LB_GETHORIZONTALEXTENT, 0, 0);
            if (size.cx + 12 > maximum) SendMessageW(list, LB_SETHORIZONTALEXTENT, size.cx + 12, 0);
        }
        if (previous) SelectObject(dc, previous);
        ReleaseDC(list, dc);
    }
}

int current_list_item(HWND window, int id) {
    return static_cast<int>(SendDlgItemMessageW(window, id, LB_GETCURSEL, 0, 0));
}

std::optional<std::size_t> current_source(HWND window, int id) {
    const auto item = current_list_item(window, id);
    if (item == LB_ERR) return std::nullopt;
    const auto data = SendDlgItemMessageW(window, id, LB_GETITEMDATA, item, 0);
    return data == LB_ERR ? std::nullopt : std::optional{static_cast<std::size_t>(data)};
}

void restore_source(HWND list, std::optional<std::size_t> source) {
    const auto count = SendMessageW(list, LB_GETCOUNT, 0, 0);
    for (LRESULT i = 0; i < count; ++i) {
        if (source && SendMessageW(list, LB_GETITEMDATA, i, 0) == static_cast<LPARAM>(*source)) {
            SendMessageW(list, LB_SETCURSEL, i, 0);
            return;
        }
    }
    if (count > 0) SendMessageW(list, LB_SETCURSEL, 0, 0);
}

void refresh_sources(HWND window, const CombinationState& state,
                     std::optional<std::size_t> select_order = std::nullopt) {
    const auto previous_available = current_source(window, available);
    const auto previous_order = current_source(window, order);
    const auto left = GetDlgItem(window, available);
    const auto right = GetDlgItem(window, order);
    SendMessageW(left, LB_RESETCONTENT, 0, 0);
    SendMessageW(right, LB_RESETCONTENT, 0, 0);
    SendMessageW(left, LB_SETHORIZONTALEXTENT, 0, 0);
    SendMessageW(right, LB_SETHORIZONTALEXTENT, 0, 0);
    for (std::size_t index = 0; index < state.mods.size(); ++index) {
        if (std::ranges::find(state.order, index) == state.order.end())
            list_item(left, state.source_labels[index], index);
    }
    for (auto index : state.order) list_item(right, state.source_labels[index], index);
    restore_source(left, previous_available);
    restore_source(right, select_order ? select_order : previous_order);
}

std::wstring field_label(const XmlConflict& conflict) {
    if (conflict.whole_file || conflict.field.empty())
        return text(L"Ganze Datei", L"Whole file", L"Fichier entier", L"Intero file", L"Archivo completo");
    if (conflict.whole_section)
        return std::wstring(text(L"Abschnitt ", L"Section ", L"Section ", L"Sezione ", L"Sección ")) + conflict.field;
    const auto property = conflict.field.find(L"/@");
    if (conflict.file.filename() == L"rules.xml" && property != std::wstring::npos) {
        const auto node = conflict.field.rfind(L'/', property - 1);
        const auto start = node == std::wstring::npos ? 0 : node + 1;
        const auto element = conflict.field.substr(start, property - start);
        if (element == L"COMMERCE_CAP" || element == L"FARMS_PER_CITY_BASE")
            return field_label(RuleField{element, conflict.field.substr(property + 2)});
    }
    return conflict.field;
}

std::vector<std::filesystem::path> ordered_paths(const CombinationState& state) {
    std::vector<std::filesystem::path> paths;
    paths.reserve(state.order.size());
    for (const auto index : state.order) paths.push_back(state.mods[index].directory);
    return paths;
}

void recompute(CombinationState& state) {
    if (state.order.empty()) {
        state.preview = {};
        state.decisions.clear();
        return;
    }
    auto preview = merge_xml_combination(state.game_root, ordered_paths(state));
    auto decisions = state.decisions;
    std::erase_if(decisions, [&](const auto& entry) {
        const auto conflict = std::ranges::find(preview.conflicts, entry.first, &XmlConflict::key);
        return conflict == preview.conflicts.end() ||
            std::ranges::find(conflict->alternatives, entry.second, &XmlAlternative::key) == conflict->alternatives.end();
    });
    state.preview = std::move(preview);
    state.decisions = std::move(decisions);
}

const XmlConflict* selected_conflict(HWND dialog, const CombinationState& state) {
    const auto list = GetDlgItem(dialog, table);
    const auto selected = ListView_GetNextItem(list, -1, LVNI_SELECTED);
    if (selected < 0 || static_cast<std::size_t>(selected) >= state.conflicts.size()) return nullptr;
    const auto index = state.conflicts[selected];
    return index < state.preview.conflicts.size() ? &state.preview.conflicts[index] : nullptr;
}

std::size_t result_index(const CombinationState& state, const XmlConflict& row) {
    if (const auto selected = state.decisions.find(row.key); selected != state.decisions.end()) {
        const auto value = std::ranges::find(row.alternatives, selected->second, &XmlAlternative::key);
        if (value != row.alternatives.end())
            return static_cast<std::size_t>(value - row.alternatives.begin());
    }
    return row.proposed;
}

const ModMetadata* selected_description(HWND window, const CombinationState& state) {
    auto selection = current_source(window, state.last_source_list);
    if (!selection) selection = current_source(window, state.last_source_list == order ? available : order);
    if (!selection || *selection >= state.mods.size()) return nullptr;
    const auto& mod = state.mods[*selection].metadata;
    return !mod.description.empty() || !mod.summary.empty() ? &mod : nullptr;
}

void refresh_buttons(HWND window, const CombinationState& state) {
    if (state.saved) return;
    const auto order_row = current_list_item(window, order);
    EnableWindow(GetDlgItem(window, add), current_list_item(window, available) != LB_ERR);
    EnableWindow(GetDlgItem(window, remove), order_row != LB_ERR);
    EnableWindow(GetDlgItem(window, up), order_row > 0);
    EnableWindow(GetDlgItem(window, down),
                 order_row >= 0 && static_cast<std::size_t>(order_row + 1) < state.order.size());
    EnableWindow(GetDlgItem(window, details), selected_description(window, state) != nullptr);
    const auto total = state.preview.conflicts.size();
    const auto unresolved = total - state.decisions.size();
    const bool may_have_changes = !state.preview.files.empty() || !state.decisions.empty();
    EnableWindow(GetDlgItem(window, IDOK), state.order.size() >= 2 && may_have_changes &&
                 !window_text(GetDlgItem(window, name_edit)).empty());
    std::wstring summary;
    if (state.order.size() < 2) {
        summary = text(L"Wähle mindestens zwei Mods.", L"Choose at least two mods.", L"Choisissez au moins deux mods.", L"Scegli almeno due mod.", L"Elige al menos dos mods.");
    } else if (!may_have_changes) {
        summary = text(L"Keine Änderungen gegenüber der Basis.", L"No changes from the base.",
                       L"Aucun changement par rapport à la base.", L"Nessuna modifica rispetto alla base.",
                       L"Sin cambios respecto a la base.");
    } else if (unresolved) {
        summary = std::to_wstring(unresolved) +
            text(L" automatisch beim Speichern.", L" to apply automatically on save.",
                 L" à appliquer automatiquement à l’enregistrement.",
                 L" da applicare automaticamente al salvataggio.",
                 L" se aplicarán automáticamente al guardar.");
    } else if (total == 0) {
        summary = text(L"Keine Konflikte", L"No conflicts", L"Aucun conflit", L"Nessun conflitto", L"Sin conflictos");
    } else {
        summary = text(L"Alle Konflikte entschieden", L"All conflicts resolved", L"Tous les conflits sont résolus", L"Tutti i conflitti sono risolti", L"Todos los conflictos están resueltos");
    }
    SetDlgItemTextW(window, status, summary.c_str());
}

void combo_item(HWND combo, const std::wstring& label) {
    const auto item = SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    if (item == CB_ERR || item == CB_ERRSPACE) throw std::runtime_error("Could not populate the selection");
}

std::wstring cell_label(std::wstring_view value) {
    std::wstring output(value.substr(0, 384));
    for (auto& ch : output) if (ch == L'\n' || ch == L'\r' || ch == L'\t') ch = L' ';
    if (value.size() > output.size()) output += L'…';
    return output;
}

std::wstring alternative_label(const XmlConflict& row, std::size_t index) {
    if (!row.whole_file && !row.whole_section) {
        const auto& alternative = row.alternatives.at(index);
        if (!alternative.present)
            return text(L"Nicht vorhanden", L"Absent", L"Absent", L"Assente", L"Ausente");
        if (alternative.label.empty())
            return text(L"(leer)", L"(empty)", L"(vide)", L"(vuoto)", L"(vacío)");
        return alternative.label;
    }
    if (row.whole_section) {
        if (!row.alternatives.at(index).present)
            return text(L"Kein Abschnitt", L"No section", L"Aucune section", L"Nessuna sezione", L"Sin sección");
        if (!index)
            return text(L"Basisabschnitt", L"Base section", L"Section de base", L"Sezione base", L"Sección base");
        return std::wstring(text(L"Abschnittsstand ", L"Section version ", L"Version de section ",
            L"Versione della sezione ", L"Versión de sección ")) + std::to_wstring(index);
    }
    if (!index) {
        return row.has_original
            ? text(L"Basisdatei", L"Base file", L"Fichier de base", L"File base", L"Archivo base")
            : text(L"Keine Datei", L"No file", L"Aucun fichier", L"Nessun file", L"Sin archivo");
    }
    if (row.alternatives.at(index).patch_set)
        return text(L"Patches zusammenführen", L"Merge patches", L"Fusionner les correctifs",
                    L"Combina patch", L"Combinar parches");
    return std::wstring(text(L"Dateistand ", L"File version ", L"Version de fichier ",
        L"Versione del file ", L"Versión de archivo ")) + std::to_wstring(index);
}

void refresh_history(HWND window, const CombinationState& state) {
    auto combo = GetDlgItem(window, choice);
    const auto row = selected_conflict(window, state);
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    EnableWindow(combo, row != nullptr && !state.saved);
    if (!row) {
        SetDlgItemTextW(window, history, L"");
        return;
    }
    const auto original = text(L"Basiswert", L"Base value", L"Valeur de base", L"Valore base", L"Valor base");
    const auto automatic = text(L"Automatisch", L"Automatic", L"Automatique", L"Automatico", L"Automático");
    combo_item(combo, std::wstring(automatic) + L" — " + cell_label(alternative_label(*row, row->proposed)));
    std::wstring breakdown;
    for (std::size_t index = 0; index < row->alternatives.size(); ++index) {
        const auto& alternative = row->alternatives[index];
        const auto description = alternative_label(*row, index);
        auto label = cell_label(description);
        if (!index && !row->whole_file && !row->whole_section) label = std::wstring(original) + L" — " + label;
        combo_item(combo, label);
        if (!breakdown.empty()) breakdown += L"\r\n";
        if (!index && !row->whole_file && !row->whole_section) breakdown += std::wstring(original) + L" — ";
        breakdown += with_crlf(description);
        bool first = true;
        for (const auto source : alternative.sources) {
            breakdown += first ? L"  ←  " : L"\r\n      ";
            breakdown += state.source_labels.at(state.order.at(source));
            first = false;
        }
    }
    const auto selected = state.decisions.contains(row->key) ? result_index(state, *row) + 1 : 0;
    SendMessageW(combo, CB_SETCURSEL, selected, 0);
    SetDlgItemTextW(window, history, breakdown.c_str());
    SendDlgItemMessageW(window, history, EM_SETSEL, 0, 0);
    SendDlgItemMessageW(window, history, EM_SCROLLCARET, 0, 0);
}

void table_column(HWND table_window, int column, const wchar_t* title) {
    LVCOLUMNW data{};
    data.mask = LVCF_TEXT;
    data.pszText = const_cast<wchar_t*>(title);
    if (SendMessageW(table_window, LVM_INSERTCOLUMNW, column, reinterpret_cast<LPARAM>(&data)) == -1)
        throw std::runtime_error("Could not populate the conflict table");
}

void rename_column(HWND view, int column, std::wstring& caption) {
    LVCOLUMNW data{};
    data.mask = LVCF_TEXT;
    data.pszText = caption.data();
    SendMessageW(view, LVM_SETCOLUMNW, column, reinterpret_cast<LPARAM>(&data));
}

void layout_columns(HWND view, std::size_t mod_columns) {
    RECT client{};
    GetClientRect(view, &client);
    const auto file_width = px(view, 112);
    const auto base_width = px(view, 86);
    const auto result_width = px(view, 111);
    const auto remaining = (std::max)(px(view, 150), static_cast<int>(client.right) - file_width - base_width - result_width);
    const auto target_field = (std::max)(px(view, 135), remaining * 2 / static_cast<int>(mod_columns + 2));
    const auto mod_width = mod_columns ? (remaining - target_field) / static_cast<int>(mod_columns) : 0;
    const auto field_width = remaining - static_cast<int>(mod_columns) * mod_width;
    ListView_SetColumnWidth(view, 0, file_width);
    ListView_SetColumnWidth(view, 1, field_width);
    ListView_SetColumnWidth(view, 2, base_width);
    for (int offset = 0; offset < max_mod_columns; ++offset)
        ListView_SetColumnWidth(view, first_mod_column + offset,
            static_cast<std::size_t>(offset) < mod_columns ? mod_width : 0);
    ListView_SetColumnWidth(view, result_column, result_width);
}

std::size_t refresh_mod_columns(HWND window, CombinationState& state) {
    const auto view = GetDlgItem(window, table);
    const auto n = state.order.size();
    const auto per_page = state.mod_columns_per_page;
    state.mod_column_start = n ? (std::min)(state.mod_column_start / per_page, (n - 1) / per_page) * per_page : 0;
    const auto end = (std::min)(n, state.mod_column_start + per_page);
    for (auto index = state.mod_column_start; index < end; ++index) {
        std::wstring header = std::to_wstring(index + 1) + L" · " + state.mods[state.order[index]].metadata.name;
        rename_column(view, first_mod_column + static_cast<int>(index - state.mod_column_start), header);
    }
    const auto page_info = n > per_page ?
        std::wstring(text(L"Mods", L"Mods", L"Mods", L"Mod", L"Mods")) + L"  " +
            std::to_wstring(state.mod_column_start + 1) + L"–" + std::to_wstring(end) + L" / " + std::to_wstring(n)
        : std::wstring{};
    SetDlgItemTextW(window, mod_page, page_info.c_str());
    for (const int id : {mod_previous, mod_next}) ShowWindow(GetDlgItem(window, id), n > per_page ? SW_SHOW : SW_HIDE);
    EnableWindow(GetDlgItem(window, mod_previous), state.mod_column_start > 0);
    EnableWindow(GetDlgItem(window, mod_next), end < n);
    return end - state.mod_column_start;
}

void table_cell(HWND table_window, int column, int row, std::wstring& text) {
    LVITEMW data{};
    data.mask = LVIF_TEXT;
    data.iItem = row;
    data.iSubItem = column;
    data.pszText = text.data();
    const auto command = column == 0 ? LVM_INSERTITEMW : LVM_SETITEMTEXTW;
    SendMessageW(table_window, command, column == 0 ? 0 : row, reinterpret_cast<LPARAM>(&data));
}

bool contains_text(std::wstring_view value, std::wstring_view query) {
    return query.empty() || (!value.empty() && FindNLSStringEx(LOCALE_NAME_INVARIANT,
        FIND_FROMSTART | NORM_IGNORECASE, value.data(), static_cast<int>(value.size()), query.data(),
        static_cast<int>(query.size()), nullptr, nullptr, nullptr, 0) >= 0);
}

std::vector<std::wstring> conflict_files(const XmlCombination& preview) {
    std::vector<std::wstring> files;
    for (const auto& row : preview.conflicts) files.push_back(row.file.generic_wstring());
    std::ranges::sort(files);
    files.erase(std::unique(files.begin(), files.end()), files.end());
    return files;
}

void refresh_files(HWND window, CombinationState& state) {
    const auto combo = GetDlgItem(window, file_filter);
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    combo_item(combo, text(L"Alle Dateien", L"All files", L"Tous les fichiers", L"Tutti i file", L"Todos los archivos"));
    state.files = conflict_files(state.preview);
    std::size_t selected = 0;
    for (std::size_t index = 0; index < state.files.size(); ++index) {
        combo_item(combo, state.files[index]);
        if (state.files[index] == state.file) selected = index + 1;
    }
    if (!selected) state.file.clear();
    SendMessageW(combo, CB_SETCURSEL, selected, 0);
    EnableWindow(combo, !state.files.empty());
}

std::wstring selected_key(HWND window, const CombinationState& state) {
    if (const auto* row = selected_conflict(window, state)) return row->key;
    return {};
}

void refresh_table(HWND window, CombinationState& state, std::wstring_view preserve) {
    auto list = GetDlgItem(window, table);
    state.refreshing_table = true;
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    struct Finish {
        HWND list;
        bool& refreshing;
        ~Finish() {
            refreshing = false;
            SendMessageW(list, WM_SETREDRAW, TRUE, 0);
            InvalidateRect(list, nullptr, TRUE);
        }
    } finish{list, state.refreshing_table};
    state.conflicts.clear();
    ListView_DeleteAllItems(list);
    const auto mod_columns = refresh_mod_columns(window, state);
    int new_selection = 0;
    const auto query = window_text(GetDlgItem(window, search_edit));
    const bool only_open = IsDlgButtonChecked(window, open_only) == BST_CHECKED;
    for (std::size_t index = 0; index < state.preview.conflicts.size(); ++index) {
        const auto& row = state.preview.conflicts[index];
        auto file = row.file.generic_wstring();
        if (!state.file.empty() && file != state.file) continue;
        const auto preset = state.decisions.contains(row.key);
        if (only_open && preset) continue;
        auto field = field_label(row);
        if (!contains_text(field, query) && !contains_text(file, query) && !contains_text(row.field, query))
            continue;
        const auto view_index = static_cast<int>(state.conflicts.size());
        state.conflicts.push_back(index);
        if (row.key == preserve) new_selection = view_index;
        auto result = cell_label(alternative_label(row, result_index(state, row)));
        if (!preset) result += L"  (Auto)";
        auto base = cell_label(alternative_label(row, 0));
        table_cell(list, 0, view_index, file);
        table_cell(list, 1, view_index, field);
        table_cell(list, 2, view_index, base);
        std::array<std::wstring, max_mod_columns> values;
        for (std::size_t offset = 0; offset < mod_columns; ++offset) values[offset] = L"—";
        for (std::size_t alternative = 0; alternative < row.alternatives.size(); ++alternative)
            for (const auto source : row.alternatives[alternative].sources)
                if (source >= state.mod_column_start && source - state.mod_column_start < mod_columns)
                    values[source - state.mod_column_start] = cell_label(alternative_label(row, alternative));
        for (std::size_t offset = 0; offset < mod_columns; ++offset)
            table_cell(list, first_mod_column + static_cast<int>(offset), view_index, values[offset]);
        table_cell(list, result_column, view_index, result);
    }
    const auto heading = std::wstring(text(L"Konflikte", L"Conflicts", L"Conflits", L"Conflitti", L"Conflictos")) +
        L"  " + std::to_wstring(state.conflicts.size()) + L" / " + std::to_wstring(state.preview.conflicts.size());
    SetDlgItemTextW(window, conflict_title, heading.c_str());
    if (!state.conflicts.empty()) {
        ListView_SetItemState(list, new_selection, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(list, new_selection, FALSE);
    }
    layout_columns(list, mod_columns);
    refresh_history(window, state);
    refresh_buttons(window, state);
}

void update_preview(HWND window, CombinationState& state, std::optional<std::size_t> selection) {
    const auto old_field = selected_key(window, state);
    recompute(state);
    refresh_sources(window, state, selection);
    refresh_files(window, state);
    refresh_table(window, state, old_field);
}

void initialize_combination(HWND window, CombinationState& state) {
    INITCOMMONCONTROLSEX init{sizeof(init), ICC_LISTVIEW_CLASSES};
    if (!InitCommonControlsEx(&init)) throw std::runtime_error("Could not initialize the conflict table");
    SetWindowTextW(window, text(L"Kombination erstellen", L"Create combination", L"Créer une combinaison", L"Crea combinazione", L"Crear combinación"));
    control(window, available_title, L"STATIC", text(L"Verfügbare XML-Mods", L"Available XML mods", L"Mods XML disponibles", L"Mod XML disponibili", L"Mods XML disponibles"), 0);
    const auto list_style = WS_TABSTOP | WS_VSCROLL | WS_HSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT;
    control(window, available, L"LISTBOX", L"", list_style, WS_EX_CLIENTEDGE);
    control(window, add, L"BUTTON", text(L"Hinzufügen", L"Add", L"Ajouter", L"Aggiungi", L"Añadir"), WS_TABSTOP);
    control(window, remove, L"BUTTON", text(L"Entfernen", L"Remove", L"Retirer", L"Rimuovi", L"Quitar"), WS_TABSTOP);
    control(window, order_title, L"STATIC",
            text(L"Ladereihenfolge von oben nach unten", L"Load order from top to bottom", L"Ordre de chargement de haut en bas", L"Ordine di caricamento dall’alto in basso", L"Orden de carga de arriba abajo"), 0);
    control(window, order, L"LISTBOX", L"", list_style, WS_EX_CLIENTEDGE);
    control(window, up, L"BUTTON", text(L"Hoch", L"Up", L"Monter", L"Sposta su", L"Subir"), WS_TABSTOP);
    control(window, down, L"BUTTON", text(L"Runter", L"Down", L"Descendre", L"Sposta giù", L"Bajar"), WS_TABSTOP);
    control(window, details, L"BUTTON", text(L"Mod-Details", L"Mod details", L"Détails du mod", L"Dettagli mod", L"Detalles del mod"), WS_TABSTOP);

    control(window, conflict_title, L"STATIC", text(L"Konflikte", L"Conflicts", L"Conflits", L"Conflitti", L"Conflictos"), 0);
    control(window, mod_page, L"STATIC", L"", SS_RIGHT | SS_NOPREFIX);
    control(window, mod_previous, L"BUTTON", text(L"Zurück", L"Previous", L"Précédent", L"Indietro", L"Anterior"), WS_TABSTOP);
    control(window, mod_next, L"BUTTON", text(L"Weiter", L"Next", L"Suivant", L"Avanti", L"Siguiente"), WS_TABSTOP);
    control(window, file_title, L"STATIC", text(L"Datei", L"File", L"Fichier", L"File", L"Archivo"), 0);
    control(window, file_filter, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST);
    control(window, search_title, L"STATIC", text(L"Suche", L"Search", L"Recherche", L"Cerca", L"Buscar"), 0);
    auto search = control(window, search_edit, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE);
    SendMessageW(search, EM_SETLIMITTEXT, 200, 0);
    control(window, open_only, L"BUTTON", text(L"Nur Vorschläge", L"Suggestions only",
        L"Suggestions seules", L"Solo suggerimenti", L"Solo sugerencias"), WS_TABSTOP | BS_AUTOCHECKBOX);
    const auto conflicts = control(window, table, WC_LISTVIEWW, L"",
                                   WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
                                   WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(conflicts, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP);
    table_column(conflicts, 0, text(L"Datei", L"File", L"Fichier", L"File", L"Archivo"));
    table_column(conflicts, 1, text(L"Einstellung", L"Setting", L"Paramètre", L"Impostazione", L"Ajuste"));
    table_column(conflicts, 2, text(L"Basiswert", L"Base value", L"Valeur de base", L"Valore base", L"Valor base"));
    for (int column = first_mod_column; column < result_column; ++column)
        table_column(conflicts, column, L"");
    table_column(conflicts, result_column, text(L"Ergebnis", L"Result", L"Résultat", L"Risultato", L"Resultado"));
    control(window, history_title, L"STATIC",
            text(L"Werte und beitragende Mods", L"Values and contributing mods", L"Valeurs et mods contributeurs",
                 L"Valori e mod che contribuiscono", L"Valores y mods que contribuyen"), 0);
    control(window, history, L"EDIT", L"", WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY,
            WS_EX_CLIENTEDGE);
    control(window, choice_title, L"STATIC", text(L"Wert auswählen", L"Choose a value", L"Valeur à appliquer", L"Valore da applicare", L"Valor que se aplicará"), 0);
    control(window, choice, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST);
    control(window, name_title, L"STATIC", text(L"Name der Kombination", L"Combination name", L"Nom de la combinaison", L"Nome combinazione", L"Nombre de la combinación"), 0);
    auto input = control(window, name_edit, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE);
    SendMessageW(input, EM_SETLIMITTEXT, 80, 0);
    control(window, status, L"STATIC", L"", SS_NOPREFIX);
    control(window, IDOK, L"BUTTON", text(L"Speichern", L"Save", L"Enregistrer", L"Salva", L"Guardar"), WS_TABSTOP | BS_DEFPUSHBUTTON);
    control(window, IDCANCEL, L"BUTTON", text(L"Abbrechen", L"Cancel", L"Annuler", L"Annulla", L"Cancelar"), WS_TABSTOP);
    refresh_sources(window, state);
    refresh_files(window, state);
    refresh_table(window, state, {});
}

void layout_combination(HWND window) {
    if (!GetDlgItem(window, table)) return;
    const auto s = [window](int size) { return px(window, size); };
    RECT r{};
    GetClientRect(window, &r);
    const auto edge = s(14);
    const auto gap = s(8);
    const auto full = r.right - 2 * edge;
    const auto left = (full - s(90) - 2 * gap) / 2;
    const auto centre = edge + left + gap;
    const auto right = centre + s(90) + gap;
    place(window, available_title, edge, s(12), left, s(20));
    place(window, order_title, right, s(12), left, s(20));
    place(window, available, edge, s(34), left, s(104));
    place(window, order, right, s(34), left, s(104));
    place(window, add, centre, s(49), s(90), s(26));
    place(window, remove, centre, s(85), s(90), s(26));
    place(window, details, edge, s(145), s(105), s(25));
    place(window, up, right, s(145), s(78), s(25));
    place(window, down, right + s(87), s(145), s(78), s(25));
    place(window, conflict_title, edge, s(184), full - s(306), s(20));
    place(window, mod_page, r.right - edge - s(305), s(184), s(117), s(20));
    place(window, mod_previous, r.right - edge - s(180), s(178), s(85), s(24));
    place(window, mod_next, r.right - edge - s(85), s(178), s(85), s(24));

    const auto filter_width = (full - s(300)) / 2;
    place(window, file_title, edge, s(210), s(60), s(20));
    place(window, file_filter, edge + s(65), s(206), filter_width, s(220));
    const auto search_x = edge + filter_width + s(76);
    place(window, search_title, search_x, s(210), s(72), s(20));
    place(window, search_edit, search_x + s(76), s(206), filter_width, s(24));
    place(window, open_only, r.right - edge - s(140), s(206), s(140), s(24));

    const auto form = r.bottom - s(70);
    const auto action = form - s(40);
    const auto history_top = action - s(112);
    place(window, table, edge, s(239), full, history_top - s(239) - gap);
    const auto list = GetDlgItem(window, table);
    if (auto* state = dialog_state<CombinationState>(window)) {
        const std::size_t per_page = full >= s(1190) ? 5 : full >= s(1000) ? 4 : 3;
        if (state->mod_columns_per_page != per_page) {
            state->mod_columns_per_page = per_page;
            refresh_table(window, *state, selected_key(window, *state));
        } else {
            const auto mod_columns = (std::min)(per_page, state->order.size() - state->mod_column_start);
            layout_columns(list, mod_columns);
        }
    }
    place(window, history_title, edge, history_top, full, s(20));
    place(window, history, edge, history_top + s(20), full, s(85));
    place(window, choice_title, edge, action + s(5), s(150), s(20));
    place(window, choice, edge + s(155), action, full - s(155), s(222));

    place(window, name_title, edge, form + s(4), s(150), s(20));
    place(window, name_edit, edge + s(155), form, full - s(155), s(25));
    place(window, status, edge, r.bottom - s(31), full - s(220), s(21));
    place(window, IDOK, r.right - edge - s(207), r.bottom - s(38), s(99), s(26));
    place(window, IDCANCEL, r.right - edge - s(99), r.bottom - s(38), s(99), s(26));
}

void modify_order(HWND window, CombinationState& state, int command) {
    auto next = state.order;
    auto selection = current_source(window, order);
    if (command == add) {
        selection = current_source(window, available);
        if (!selection || *selection >= state.mods.size()) return;
        next.push_back(*selection);
    } else {
        const auto current = current_list_item(window, order);
        if (current < 0 || static_cast<std::size_t>(current) >= next.size()) return;
        const auto item = next.begin() + current;
        if (command == remove) {
            next.erase(item);
            selection.reset();
        } else if (command == up && item != next.begin()) {
            std::iter_swap(item, item - 1);
        } else if (command == down && item + 1 != next.end()) {
            std::iter_swap(item, item + 1);
        } else {
            return;
        }
    }
    auto previous = std::exchange(state.order, std::move(next));
    try {
        update_preview(window, state, selection);
    } catch (...) {
        state.order = std::move(previous);
        throw;
    }
}

void apply_choice(HWND window, CombinationState& state, const XmlConflict& row,
                  std::optional<std::size_t> alternative) {
    if (!alternative) {
        if (!state.decisions.erase(row.key)) return;
    } else {
        const auto& value = row.alternatives.at(*alternative).key;
        const auto existing = state.decisions.find(row.key);
        if (existing != state.decisions.end() && existing->second == value) return;
        state.decisions[row.key] = value;
    }
    refresh_table(window, state, row.key);
}

void choose_value(HWND window, CombinationState& state) {
    const auto row = selected_conflict(window, state);
    const auto index = SendDlgItemMessageW(window, choice, CB_GETCURSEL, 0, 0);
    if (!row || index < 0 || static_cast<std::size_t>(index) > row->alternatives.size()) return;
    apply_choice(window, state, *row, index > 0 ? std::optional{static_cast<std::size_t>(index - 1)} : std::nullopt);
}

void choose_table_cell(HWND window, CombinationState& state, const NMITEMACTIVATE& hit) {
    if (state.saved || hit.iItem < 0 || static_cast<std::size_t>(hit.iItem) >= state.conflicts.size()) return;
    const auto& row = state.preview.conflicts[state.conflicts[hit.iItem]];
    if (hit.iSubItem == 2) {
        apply_choice(window, state, row, 0);
    } else if (hit.iSubItem >= first_mod_column && hit.iSubItem < result_column) {
        const auto source = state.mod_column_start + static_cast<std::size_t>(hit.iSubItem - first_mod_column);
        const auto alternative = std::ranges::find_if(row.alternatives, [source](const XmlAlternative& item) {
            return std::ranges::find(item.sources, source) != item.sources.end();
        });
        if (alternative != row.alternatives.end())
            apply_choice(window, state, row, static_cast<std::size_t>(alternative - row.alternatives.begin()));
    }
}

void show_selected_details(HWND window, const CombinationState& state) {
    if (const auto* mod = selected_description(window, state)) show_details_dialog(window, *mod);
}

void save(HWND window, CombinationState& state) {
    if (state.saved) {
        EndDialog(window, IDOK);
        return;
    }
    if (state.order.size() < 2 || (state.preview.files.empty() && state.decisions.empty())) return;
    const auto name = window_text(GetDlgItem(window, name_edit));
    if (name.empty()) return;
    std::optional<XmlCombination> resolved;
    if (!state.decisions.empty())
        resolved = merge_xml_combination(state.game_root, ordered_paths(state), state.decisions);
    const auto& combined = resolved ? *resolved : state.preview;
    for (const auto& [key, value] : state.decisions) {
        const auto row = std::ranges::find(combined.conflicts, key, &XmlConflict::key);
        if (row != combined.conflicts.end() && row->selected < row->alternatives.size() &&
            row->alternatives[row->selected].key == value) continue;
        update_preview(window, state, current_source(window, order));
        SetDlgItemTextW(window, status, text(L"Quelldateien geändert. Bitte Konflikte erneut prüfen.",
            L"Source files changed. Review the conflicts again.", L"Les sources ont changé. Vérifiez les conflits.",
            L"I file sorgente sono cambiati. Ricontrolla i conflitti.",
            L"Los archivos de origen cambiaron. Revisa los conflictos."));
        return;
    }
    if (combined.files.empty()) {
        SetDlgItemTextW(window, status, text(L"Die Auswahl ändert gegenüber der Basis nichts.",
            L"The selected values leave the base unchanged.", L"Les valeurs sélectionnées ne modifient pas la base.",
            L"I valori selezionati non modificano la base.", L"Los valores elegidos dejan la base intacta."));
        return;
    }
    save_xml_combination(state.game_root / L"mods", name, combined);
    state.saved = true;
    for (const int id : {add, remove, up, down, choice, name_edit, details})
        EnableWindow(GetDlgItem(window, id), FALSE);
    ShowWindow(GetDlgItem(window, IDCANCEL), SW_HIDE);
    SetDlgItemTextW(window, IDOK, text(L"Schließen", L"Close", L"Fermer", L"Chiudi", L"Cerrar"));
    SetDlgItemTextW(window, status,
                    text(L"Gespeichert. Im Modmanager „Assets neu laden“ wählen.", L"Saved. Choose Reload Assets in the mod manager.", L"Enregistré. Rechargez les ressources dans le gestionnaire de mods.", L"Salvato. Ricarica le risorse nel gestore delle mod.", L"Guardado. Vuelve a cargar los recursos en el gestor de mods."));
    SetFocus(GetDlgItem(window, IDOK));
}

INT_PTR CALLBACK combination_proc(HWND window, UINT code, WPARAM wparam, LPARAM lparam) {
    try {
        if (const auto themed = dialog_ui::handle_message(window, code, wparam, lparam)) return *themed;
        if (code == WM_INITDIALOG) {
            dialog_ui::initialize(window);
            auto state = reinterpret_cast<CombinationState*>(lparam);
            SetWindowLongPtrW(window, DWLP_USER, reinterpret_cast<LONG_PTR>(state));
            initialize_combination(window, *state);
            layout_combination(window);
            return TRUE;
        }
        if (code == WM_GETMINMAXINFO) {
            minimum_size(window, lparam, 715, 575);
            return TRUE;
        }
        const auto state = dialog_state<CombinationState>(window);
        if (!state) return FALSE;
        switch (code) {
        case WM_SIZE:
            layout_combination(window);
            return TRUE;
        case WM_CLOSE:
            EndDialog(window, state->saved ? IDOK : IDCANCEL);
            return TRUE;
        case WM_NOTIFY: {
            const auto header = reinterpret_cast<const NMHDR*>(lparam);
            if (header->idFrom == table && header->code == LVN_ITEMCHANGED && !state->refreshing_table) {
                const auto& changed = *reinterpret_cast<const NMLISTVIEW*>(lparam);
                if ((changed.uChanged & LVIF_STATE) &&
                    ((changed.uNewState ^ changed.uOldState) & LVIS_SELECTED))
                    refresh_history(window, *state);
            } else if (header->idFrom == table && header->code == NM_DBLCLK) {
                choose_table_cell(window, *state, *reinterpret_cast<const NMITEMACTIVATE*>(lparam));
            } else if (header->idFrom == table && header->code == LVN_GETINFOTIPW) {
                auto& tip = *reinterpret_cast<NMLVGETINFOTIPW*>(lparam);
                if (tip.iItem >= 0 && static_cast<std::size_t>(tip.iItem) < state->conflicts.size() &&
                    tip.pszText && tip.cchTextMax > 0) {
                    const auto& row = state->preview.conflicts[state->conflicts[tip.iItem]];
                    const auto info = row.file.generic_wstring() + L" — " + field_label(row);
                    wcsncpy_s(tip.pszText, static_cast<std::size_t>(tip.cchTextMax), info.c_str(), _TRUNCATE);
                }
            }
            return FALSE;
        }
        case WM_COMMAND: {
            const auto command = LOWORD(wparam);
            const auto notification = HIWORD(wparam);
            if (state->saved && (command == IDCANCEL || command == IDOK)) {
                EndDialog(window, IDOK);
                return TRUE;
            }
            if (command == file_filter && notification == CBN_SELCHANGE) {
                const auto selected = SendDlgItemMessageW(window, file_filter, CB_GETCURSEL, 0, 0);
                state->file = selected > 0 && static_cast<std::size_t>(selected) <= state->files.size()
                    ? state->files[static_cast<std::size_t>(selected) - 1] : std::wstring{};
                refresh_table(window, *state, selected_key(window, *state));
                return TRUE;
            }
            if ((command == search_edit && notification == EN_CHANGE) ||
                (command == open_only && notification == BN_CLICKED)) {
                refresh_table(window, *state, selected_key(window, *state));
                return TRUE;
            }
            if ((command == mod_previous || command == mod_next) && notification == BN_CLICKED) {
                if (command == mod_previous) {
                    if (state->mod_column_start >= state->mod_columns_per_page)
                        state->mod_column_start -= state->mod_columns_per_page;
                } else if (state->mod_column_start + state->mod_columns_per_page < state->order.size()) {
                    state->mod_column_start += state->mod_columns_per_page;
                }
                refresh_table(window, *state, selected_key(window, *state));
                return TRUE;
            }
            if (state->saved) return FALSE;
            if ((command == available || command == order) &&
                (notification == LBN_SELCHANGE || notification == LBN_SETFOCUS))
                state->last_source_list = command;
            if ((command == add || command == remove || command == up || command == down) &&
                notification == BN_CLICKED) {
                modify_order(window, *state, command);
                return TRUE;
            }
            if ((command == available || command == order) && notification == LBN_DBLCLK) {
                modify_order(window, *state, command == available ? add : remove);
                return TRUE;
            }
            if (command == choice && (notification == CBN_SELENDOK ||
                (notification == CBN_SELCHANGE && !SendDlgItemMessageW(window, choice, CB_GETDROPPEDSTATE, 0, 0)))) {
                choose_value(window, *state);
                return TRUE;
            }
            if (command == details && notification == BN_CLICKED) {
                show_selected_details(window, *state);
                return TRUE;
            }
            if (command == IDCANCEL) {
                EndDialog(window, IDCANCEL);
                return TRUE;
            }
            if (command == IDOK) {
                save(window, *state);
                return TRUE;
            }
            refresh_buttons(window, *state);
            return FALSE;
        }
        default:
            return FALSE;
        }
    } catch (const std::exception& error) {
        report_error(window, error);
        if (code == WM_INITDIALOG) EndDialog(window, IDCANCEL);
        return TRUE;
    }
}

}

bool show_combination_dialog(HWND owner, const std::filesystem::path& game_root,
                             std::span<const ModSource> sources) {
    CombinationState state(game_root, sources);
    const auto result = show_modal<combination_proc>(owner, state, true);
    if (result == -1) throw std::runtime_error("Could not open the combination dialog");
    return result == IDOK;
}

void show_details_dialog(HWND owner, const ModMetadata& mod) {
    const auto library = LoadLibraryExW(L"Msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    DetailsState state{mod, library != nullptr};
    const auto result = show_modal<details_proc>(owner, state, true);
    if (library) FreeLibrary(library);
    if (result == -1) throw std::runtime_error("Could not open the details dialog");
}

}
