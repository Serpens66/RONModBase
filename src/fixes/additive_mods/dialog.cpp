#include "dialog.hpp"

#include <commctrl.h>
#include <richedit.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace rf::additive_mods {
namespace {

bool german() {
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_GERMAN;
}

const wchar_t* message(const wchar_t* de, const wchar_t* en) {
    return german() ? de : en;
}

enum Control : int {
    available_title = 200, available, add, remove, order_title, order, up, down, details,
    conflict_title, table, history, choice_title, choice, confirm_all, name_title, name_edit,
    status, detail_summary, detail_body
};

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
    const auto title = message(L"RoNFixes – Moddateien", L"RoNFixes – Mod files");
    try {
        const auto description = to_wide(error.what());
        MessageBoxW(owner, description.c_str(), title, MB_OK | MB_ICONWARNING);
    } catch (...) {
        MessageBoxW(owner, message(L"Die Aktion konnte nicht abgeschlossen werden.",
                                   L"The action could not be completed."), title, MB_OK | MB_ICONWARNING);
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
    const auto summary = mod.description.empty() ? mod.version
                        : mod.version.empty() ? mod.summary : mod.summary + L"  (" + mod.version + L")";
    control(window, detail_summary, L"STATIC", summary.c_str(), SS_LEFT | SS_NOPREFIX);
    auto body = control(window, detail_body, details_state.use_rich_edit ? MSFTEDIT_CLASS : L"EDIT", L"",
                        WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_NOHIDESEL,
                        WS_EX_CLIENTEDGE);
    std::wstring facts = message(L"Paket-ID: ", L"Package ID: ");
    facts += to_wide(mod.id);
    facts += L"\n";
    facts += mod.network_mode == NetworkMode::clientside
        ? message(L"Netzwerkmodus: Nur lokal", L"Network mode: Client-side")
        : message(L"Netzwerkmodus: Alle Teilnehmer", L"Network mode: All participants");
    if (!mod.author.empty()) {
        facts += message(L"\nAutor: ", L"\nAuthor: ");
        facts += mod.author;
    }
    if (!mod.affects.empty()) {
        facts += message(L"\nBetrifft:", L"\nAffects:");
        for (const auto& context : mod.affects) facts += L" " + to_wide(context);
    }
    if (!mod.dependencies.empty()) {
        facts += message(L"\nBenötigt:", L"\nRequires:");
        for (const auto& requirement : mod.dependencies) {
            facts += L" " + to_wide(requirement.id);
            if (requirement.minimum) facts += L" >= " + to_wide(requirement.minimum->text());
            if (requirement.maximum) facts += L" <= " + to_wide(requirement.maximum->text());
        }
    }
    facts += L"\n\n";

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
    control(window, IDOK, L"BUTTON", message(L"Schließen", L"Close"), WS_TABSTOP | BS_DEFPUSHBUTTON);
}

void layout_details(HWND window) {
    if (!GetDlgItem(window, detail_body)) return;
    RECT rect{};
    GetClientRect(window, &rect);
    const auto edge = px(window, 14);
    place(window, detail_summary, edge, edge, rect.right - 2 * edge, px(window, 38));
    place(window, detail_body, edge, px(window, 58), rect.right - 2 * edge,
          rect.bottom - px(window, 109));
    place(window, IDOK, rect.right - px(window, 114), rect.bottom - px(window, 38),
          px(window, 100), px(window, 25));
}

INT_PTR CALLBACK details_proc(HWND dialog, UINT code, WPARAM wparam, LPARAM lparam) {
    try {
        switch (code) {
        case WM_INITDIALOG:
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
    std::vector<std::optional<RulePatch>> loaded;
    RuleChoices decisions;
    RuleMerge preview;
    // The list view only shows conflicts. This maps its rows back to the full merge.
    std::vector<std::size_t> conflicts;
    int last_source_list = available;
    bool saved = false;

    CombinationState(const std::filesystem::path& root, std::span<const ModSource> sources)
        : game_root(root), mods(sources), loaded(sources.size()) {}
};

std::wstring field_label(const RuleField& field) {
    if (field.element == L"FARMS_PER_CITY_BASE" && field.attribute == L"value")
        return message(L"Farmen pro Stadt", L"Farms per city");
    if (field.element == L"COMMERCE_CAP" && field.attribute == L"entry0")
        return message(L"Handelsgrenze im Altertum", L"Ancient Age commerce cap");
    return field.element + L" / " + field.attribute;
}

std::wstring source_label(const CombinationState& state, std::size_t index) {
    const auto& source = state.mods[index];
    auto label = source.metadata.name;
    if (!source.metadata.version.empty()) label += L"  (" + source.metadata.version + L")";
    const auto duplicates = std::ranges::count_if(state.mods, [&](const ModSource& item) {
        return source.metadata.name == item.metadata.name;
    });
    if (duplicates > 1) label += L"  [" + source.directory.filename().wstring() + L"]";
    return label;
}

void list_item(HWND list, std::wstring_view label, std::size_t index) {
    const std::wstring text(label);
    const auto item = SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
    if (item == LB_ERR || item == LB_ERRSPACE) throw std::runtime_error("Could not populate the mod list");
    SendMessageW(list, LB_SETITEMDATA, item, static_cast<LPARAM>(index));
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
    for (std::size_t index = 0; index < state.mods.size(); ++index) {
        if (std::ranges::find(state.order, index) == state.order.end())
            list_item(left, source_label(state, index), index);
    }
    for (auto index : state.order) list_item(right, source_label(state, index), index);
    restore_source(left, previous_available);
    restore_source(right, select_order ? select_order : previous_order);
}

bool possible_choice(const RuleRow& row, std::wstring_view value) {
    return row.base == value || std::ranges::any_of(row.contributions, [&](const auto& contribution) {
        return contribution.value == value;
    });
}

void recompute(CombinationState& state) {
    std::vector<RulePatch> patches;
    patches.reserve(state.order.size());
    for (const auto index : state.order) patches.push_back(*state.loaded[index]);

    if (patches.empty()) {
        state.preview = {};
        state.decisions.clear();
        return;
    }
    const auto base = state.game_root / L"Data" / L"rules.xml";
    auto preview = merge_rules(base, patches);
    auto decisions = state.decisions;
    std::erase_if(decisions, [&](const auto& entry) {
        const auto row = std::ranges::find(preview.rows, entry.first, &RuleRow::field);
        return row == preview.rows.end() || !row->conflict || !possible_choice(*row, entry.second);
    });
    if (!decisions.empty()) {
        // Core only accepts decisions for conflicts. Validate before applying choices
        // so an order change can safely invalidate a stale choice.
        preview = merge_rules(base, patches, decisions);
    }
    state.preview = std::move(preview);
    state.decisions = std::move(decisions);
}

std::wstring contribution_text(const CombinationState& state, const RuleContribution& contribution) {
    return source_label(state, state.order.at(contribution.patch_index)) + L"  \u2192  " + contribution.value;
}

const RuleRow* selected_conflict(HWND dialog, const CombinationState& state) {
    const auto list = GetDlgItem(dialog, table);
    const auto selected = ListView_GetNextItem(list, -1, LVNI_SELECTED);
    if (selected < 0 || static_cast<std::size_t>(selected) >= state.conflicts.size()) return nullptr;
    const auto index = state.conflicts[selected];
    return index < state.preview.rows.size() ? &state.preview.rows[index] : nullptr;
}

std::vector<std::wstring> values_for(const RuleRow& row) {
    std::vector values{row.base};
    for (const auto& contribution : row.contributions) {
        if (std::ranges::find(values, contribution.value) == values.end())
            values.push_back(contribution.value);
    }
    return values;
}

void refresh_buttons(HWND window, const CombinationState& state) {
    if (state.saved) return;
    const auto order_row = current_list_item(window, order);
    EnableWindow(GetDlgItem(window, add), current_list_item(window, available) != LB_ERR);
    EnableWindow(GetDlgItem(window, remove), order_row != LB_ERR);
    EnableWindow(GetDlgItem(window, up), order_row > 0);
    EnableWindow(GetDlgItem(window, down),
                 order_row >= 0 && static_cast<std::size_t>(order_row + 1) < state.order.size());
    EnableWindow(GetDlgItem(window, details), !state.mods.empty());
    const auto unresolved = state.conflicts.size() > state.decisions.size()
        ? state.conflicts.size() - state.decisions.size() : 0;
    EnableWindow(GetDlgItem(window, confirm_all), unresolved > 0);
    EnableWindow(GetDlgItem(window, IDOK), state.order.size() >= 2 && unresolved == 0 &&
                 !window_text(GetDlgItem(window, name_edit)).empty());
    std::wstring summary;
    if (state.order.size() < 2) {
        summary = message(L"Wähle mindestens zwei Teilmods.", L"Choose at least two rule patches.");
    } else if (unresolved) {
        summary = std::to_wstring(unresolved) +
                  message(L" offene Konflikte", L" unresolved conflicts");
    } else if (state.conflicts.empty()) {
        summary = message(L"Keine Konflikte", L"No conflicts");
    } else {
        summary = message(L"Alle Konflikte entschieden", L"All conflicts resolved");
    }
    SetDlgItemTextW(window, status, summary.c_str());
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
    std::wstring breakdown = row->field.element + L" / " + row->field.attribute + L"\r\n" +
                             L"Vanilla  \u2192  " + row->base;
    for (const auto& entry : row->contributions) {
        breakdown += L"\r\n";
        breakdown += contribution_text(state, entry);
    }
    SetDlgItemTextW(window, history, breakdown.c_str());
    const auto values = values_for(*row);
    const auto confirmed = state.decisions.contains(row->field);
    for (std::size_t index = 0; index < values.size(); ++index) {
        auto label = values[index];
        if (!index) label += L"  (Vanilla)";
        if (values[index] == row->result && !confirmed)
            label += message(L"  (Vorschlag)", L"  (Suggested)");
        const auto item = SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        if (item != CB_ERR && item != CB_ERRSPACE) {
            SendMessageW(combo, CB_SETITEMDATA, item, static_cast<LPARAM>(index));
            // Leaving a suggested value unselected lets the user explicitly pick it.
            if (confirmed && values[index] == row->result) SendMessageW(combo, CB_SETCURSEL, item, 0);
        }
    }
}

void table_column(HWND table_window, int column, const wchar_t* title) {
    LVCOLUMNW data{};
    data.mask = LVCF_TEXT;
    data.pszText = const_cast<wchar_t*>(title);
    if (SendMessageW(table_window, LVM_INSERTCOLUMNW, column, reinterpret_cast<LPARAM>(&data)) == -1)
        throw std::runtime_error("Could not populate the conflict table");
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

void refresh_table(HWND window, CombinationState& state, const std::optional<RuleField>& preserve) {
    auto list = GetDlgItem(window, table);
    state.conflicts.clear();
    ListView_DeleteAllItems(list);
    int new_selection = 0;
    for (std::size_t index = 0; index < state.preview.rows.size(); ++index) {
        const auto& row = state.preview.rows[index];
        if (!row.conflict) continue;
        const auto view_index = static_cast<int>(state.conflicts.size());
        state.conflicts.push_back(index);
        if (preserve && row.field == *preserve) new_selection = view_index;
        std::wstring values;
        for (const auto& entry : row.contributions) {
            if (!values.empty()) values += L"  \u00b7  ";
            values += contribution_text(state, entry);
            if (values.size() > 350) {
                values += L" \u2026";
                break;
            }
        }
        auto result = row.result;
        if (!state.decisions.contains(row.field)) result += message(L"  (Vorschlag)", L"  (Suggested)");
        std::array cells{field_label(row.field), row.base, std::move(values), std::move(result)};
        for (int column = 0; column < static_cast<int>(cells.size()); ++column)
            table_cell(list, column, view_index, cells[column]);
    }
    if (!state.conflicts.empty()) {
        ListView_SetItemState(list, new_selection, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(list, new_selection, FALSE);
    }
    refresh_history(window, state);
    refresh_buttons(window, state);
}

void update_preview(HWND window, CombinationState& state, std::optional<std::size_t> selection) {
    const auto old_row = selected_conflict(window, state);
    const auto old_field = old_row ? std::optional{old_row->field} : std::nullopt;
    recompute(state);
    refresh_sources(window, state, selection);
    refresh_table(window, state, old_field);
}

void initialize_combination(HWND window, CombinationState& state) {
    INITCOMMONCONTROLSEX init{sizeof(init), ICC_LISTVIEW_CLASSES};
    if (!InitCommonControlsEx(&init)) throw std::runtime_error("Could not initialize the conflict table");
    SetWindowTextW(window, message(L"Kombination erstellen", L"Create combination"));
    control(window, available_title, L"STATIC", message(L"Verfügbare Teilmods", L"Available rule patches"), 0);
    const auto list_style = WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT;
    control(window, available, L"LISTBOX", L"", list_style, WS_EX_CLIENTEDGE);
    control(window, add, L"BUTTON", message(L"Hinzufügen", L"Add"), WS_TABSTOP);
    control(window, remove, L"BUTTON", message(L"Entfernen", L"Remove"), WS_TABSTOP);
    control(window, order_title, L"STATIC",
            message(L"Ladereihenfolge von oben nach unten", L"Load order from top to bottom"), 0);
    control(window, order, L"LISTBOX", L"", list_style, WS_EX_CLIENTEDGE);
    control(window, up, L"BUTTON", message(L"Hoch", L"Up"), WS_TABSTOP);
    control(window, down, L"BUTTON", message(L"Runter", L"Down"), WS_TABSTOP);
    control(window, details, L"BUTTON", message(L"Mod-Details", L"Mod details"), WS_TABSTOP);

    control(window, conflict_title, L"STATIC", message(L"Konflikte", L"Conflicts"), 0);
    const auto conflicts = control(window, table, WC_LISTVIEWW, L"",
                                   WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
                                   WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(conflicts, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
    table_column(conflicts, 0, message(L"Einstellung", L"Setting"));
    table_column(conflicts, 1, L"Vanilla");
    table_column(conflicts, 2, message(L"Mod-Werte in Ladereihenfolge", L"Mod values in load order"));
    table_column(conflicts, 3, message(L"Ergebnis", L"Result"));
    control(window, history, L"EDIT", L"", WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY,
            WS_EX_CLIENTEDGE);
    control(window, choice_title, L"STATIC", message(L"Wert auswählen", L"Choose a value"), 0);
    control(window, choice, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST);
    control(window, confirm_all, L"BUTTON", message(L"Vorschläge übernehmen", L"Accept suggestions"), WS_TABSTOP);
    control(window, name_title, L"STATIC", message(L"Name der Kombination", L"Combination name"), 0);
    auto input = control(window, name_edit, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE);
    SendMessageW(input, EM_SETLIMITTEXT, 80, 0);
    control(window, status, L"STATIC", L"", SS_NOPREFIX);
    control(window, IDOK, L"BUTTON", message(L"Speichern", L"Save"), WS_TABSTOP | BS_DEFPUSHBUTTON);
    control(window, IDCANCEL, L"BUTTON", message(L"Abbrechen", L"Cancel"), WS_TABSTOP);
    refresh_sources(window, state);
    refresh_table(window, state, std::nullopt);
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
    place(window, conflict_title, edge, s(184), full, s(20));

    const auto form = r.bottom - s(70);
    const auto action = form - s(40);
    const auto history_top = action - s(80);
    place(window, table, edge, s(207), full, history_top - s(207) - gap);
    const auto list = GetDlgItem(window, table);
    RECT client{};
    GetClientRect(list, &client);
    const auto result_width = s(155);
    const auto field_width = s(175);
    const auto base_width = s(75);
    ListView_SetColumnWidth(list, 0, field_width);
    ListView_SetColumnWidth(list, 1, base_width);
    const auto values_width = static_cast<int>(client.right) - field_width - base_width - result_width;
    ListView_SetColumnWidth(list, 2, (std::max)(s(90), values_width));
    ListView_SetColumnWidth(list, 3, result_width);
    place(window, history, edge, history_top, full, s(73));
    place(window, choice_title, edge, action + s(5), s(122), s(20));
    place(window, choice, edge + s(130), action, full - s(322), s(180));
    place(window, confirm_all, r.right - edge - s(180), action, s(180), s(26));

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
        const auto& source = state.mods[*selection];
        state.loaded[*selection] = load_rule_patch(source.directory / L"Data" / L"rules.patch.xml",
                                                   source_label(state, *selection));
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

void set_decisions(HWND window, CombinationState& state, RuleChoices replacement) {
    auto previous = std::exchange(state.decisions, std::move(replacement));
    try {
        update_preview(window, state, current_source(window, order));
    } catch (...) {
        state.decisions = std::move(previous);
        throw;
    }
}

void choose_value(HWND window, CombinationState& state) {
    const auto row = selected_conflict(window, state);
    auto combo = GetDlgItem(window, choice);
    const auto index = SendMessageW(combo, CB_GETCURSEL, 0, 0);
    if (!row || index == CB_ERR) return;
    const auto selected = static_cast<std::size_t>(SendMessageW(combo, CB_GETITEMDATA, index, 0));
    const auto values = values_for(*row);
    if (selected >= values.size()) return;
    auto choices = state.decisions;
    choices[row->field] = values[selected];
    set_decisions(window, state, std::move(choices));
}

void confirm_suggestions(HWND window, CombinationState& state) {
    auto choices = state.decisions;
    for (const auto index : state.conflicts) {
        const auto& row = state.preview.rows[index];
        choices.try_emplace(row.field, row.result);
    }
    set_decisions(window, state, std::move(choices));
}

void show_selected_details(HWND window, const CombinationState& state) {
    auto selected = current_source(window, state.last_source_list);
    if (!selected) selected = current_source(window, state.last_source_list == order ? available : order);
    if (selected && *selected < state.mods.size()) show_details_dialog(window, state.mods[*selected].metadata);
}

void save(HWND window, CombinationState& state) {
    if (state.saved) {
        EndDialog(window, IDOK);
        return;
    }
    if (state.order.size() < 2 || state.conflicts.size() != state.decisions.size()) return;
    const auto name = window_text(GetDlgItem(window, name_edit));
    if (name.empty()) return;
    save_combination(state.game_root / L"mods", name, state.preview.xml);
    state.saved = true;
    for (const int id : {add, remove, up, down, choice, confirm_all, name_edit})
        EnableWindow(GetDlgItem(window, id), FALSE);
    ShowWindow(GetDlgItem(window, IDCANCEL), SW_HIDE);
    SetDlgItemTextW(window, IDOK, message(L"Schließen", L"Close"));
    SetDlgItemTextW(window, status,
                    message(L"Gespeichert. Im Modmanager „Assets neu laden“ wählen.",
                            L"Saved. Choose Reload Assets in the mod manager."));
    SetFocus(GetDlgItem(window, IDOK));
}

INT_PTR CALLBACK combination_proc(HWND window, UINT code, WPARAM wparam, LPARAM lparam) {
    try {
        if (code == WM_INITDIALOG) {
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
            if (header->idFrom == table && header->code == LVN_ITEMCHANGED)
                refresh_history(window, *state);
            return FALSE;
        }
        case WM_COMMAND: {
            const auto command = LOWORD(wparam);
            const auto notification = HIWORD(wparam);
            if (state->saved && (command == IDCANCEL || command == IDOK)) {
                EndDialog(window, IDOK);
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
            if (command == choice && notification == CBN_SELCHANGE) {
                choose_value(window, *state);
                return TRUE;
            }
            if (command == confirm_all && notification == BN_CLICKED) {
                confirm_suggestions(window, *state);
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
