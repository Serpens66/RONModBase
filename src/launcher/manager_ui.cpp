#include "manager_ui.hpp"

#include "manager_resource.h"
#include "updates.hpp"
#include "mods/mod_settings_dialog.hpp"

#include <shellapi.h>
#include <commctrl.h>
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>

namespace rf::manager {
namespace {
constexpr UINT_PTR update_timer = 1;
constexpr UINT_PTR countdown_timer = 2;
constexpr std::string_view base_repo = "Serpens66/RONModBase";
constexpr std::wstring_view base_page = L"https://github.com/Serpens66/RONModBase/releases";
constexpr std::wstring_view ronfixes_page = L"https://github.com/Serpens66/RoNFixes/releases";

using Check = std::pair<std::string, std::string>;
struct UpdateJob {
    std::mutex mutex;
    std::map<Check, updates::Result> results;
    bool done{};
    std::atomic_bool cancelled{};
};

// Keep the dialog resource's font-scaled measurements. Only the list and
// detail panes take extra height, so editors and actions stay in tab order.
struct Layout {
    SIZE client{}, minimum{};
    std::map<int, RECT> controls;
    void capture(HWND window) {
        RECT bounds{};
        GetWindowRect(window, &bounds);
        minimum = {bounds.right - bounds.left, bounds.bottom - bounds.top};
        GetClientRect(window, &bounds);
        client = {bounds.right, bounds.bottom};
        for (auto child = GetWindow(window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
            auto& box = controls[GetDlgCtrlID(child)];
            // GetWindowRect only sees a closed combo's edit area, not the drop-down.
            const auto id = GetDlgCtrlID(child);
            if (id == IDC_MOD_STATUS || id == IDC_MOD_SOURCE || id == IDC_FEATURE_STATUS)
                SendMessageW(child, CB_GETDROPPEDCONTROLRECT, 0, reinterpret_cast<LPARAM>(&box));
            else
                GetWindowRect(child, &box);
            MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&box), 2);
        }
    }
    void resize(HWND window) const {
        RECT bounds{};
        GetClientRect(window, &bounds);
        const auto dx = bounds.right - client.cx, dy = bounds.bottom - client.cy;
        const auto left = dx / 3, split = dy * 2 / 3;
        for (const auto& [id, box] : controls) {
            auto x = box.left, y = box.top, w = box.right - x, h = box.bottom - y;
            switch (id) {
            case IDC_REPORT_BODY: w += dx; h += dy; break;
            case IDC_NOTICE: w += dx; break;
            case IDC_LANGUAGE_LABEL: case IDC_LANGUAGE:
            case IDC_REFRESH_MODS: case IDC_REPORT: x += dx; break;
            case IDC_MOD_TITLE: case IDC_MOD_SEARCH: w += left; break;
            case IDC_MOD_STATUS: w += left / 2; break;
            case IDC_MOD_SOURCE: x += left / 2; w += left - left / 2; break;
            case IDC_MOD_LIST: w += left; h += split; break;
            case IDC_ENABLE_MOD: w += left / 2; y += split; break;
            case IDC_DISABLE_MOD: x += left / 2; w += left - left / 2; y += split; break;
            case IDC_MOD_DETAILS: w += left; y += split; h += dy - split; break;
            case IDC_CHECK_UPDATE: case IDC_OPEN_RELEASE: w += left / 2; y += dy; break;
            case IDC_CHECK_ALL: case IDC_DOWNLOAD_FIXES: x += left / 2; w += left - left / 2; y += dy; break;
            case IDC_FEATURE_TITLE: case IDC_FEATURE_SEARCH: x += left; w += dx - left; break;
            case IDC_FEATURE_STATUS: x += dx; break;
            case IDC_FEATURE_TREE: x += left; w += dx - left; h += split; break;
            case IDC_FEATURE_DETAILS: x += left; w += dx - left; y += split; h += dy - split; break;
            case IDC_EDIT_MOD_SETTINGS: case IDC_FEATURE_TOGGLE: x += left; w += (dx - left) / 3; y += dy; break;
            case IDC_REQUIREMENT: case IDC_FEATURE_BULK: x += left + (dx - left) / 3; w += (dx - left) / 3; y += dy; break;
            case IDC_CHOOSE_MODE: case IDC_FEATURE_RESET: x += left + 2 * ((dx - left) / 3); w += dx - left - 2 * ((dx - left) / 3); y += dy; break;
            case IDC_SEPARATOR: w += dx; y += dy; break;
            case IDC_BASE_ONLY: case IDC_LARGE_ADDRESS_AWARE: case IDC_QUICK_START: y += dy; break;
            default: x += dx; y += dy; break;
            }
            MoveWindow(GetDlgItem(window, id), x, y, w, h, TRUE);
        }
    }
    void limit(LPARAM param) const {
        if (minimum.cx) reinterpret_cast<MINMAXINFO*>(param)->ptMinTrackSize = {minimum.cx, minimum.cy};
    }
};

struct Leaf {
    std::string id;
    std::size_t value{};
};

struct ManagerDialog {
    Model& model;
    std::map<Check, updates::Result> results;
    std::shared_ptr<UpdateJob> job;
    std::vector<std::string> native_plugins;
    Layout layout;
    std::vector<Leaf> leaves;
    bool filling{};
};

struct ReportDialog {
    Layout layout;
    bool german, confirm;
    const std::wstring& text;
};

INT_PTR CALLBACK report_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto data = reinterpret_cast<ReportDialog*>(GetWindowLongPtrW(window, DWLP_USER));
    if (message == WM_INITDIALOG) {
        data = reinterpret_cast<ReportDialog*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        data->layout.capture(window);
        SetWindowTextW(window, data->confirm ?
            (data->german ? L"Änderungen prüfen" : L"Review changes") :
            (data->german ? L"Letzter Startbericht" : L"Last launch report"));
        SetDlgItemTextW(window, IDOK, data->confirm ?
            (data->german ? L"Übernehmen" : L"Apply") : (data->german ? L"Schließen" : L"Close"));
        SetDlgItemTextW(window, IDCANCEL, data->german ? L"Abbrechen" : L"Cancel");
        if (!data->confirm) ShowWindow(GetDlgItem(window, IDCANCEL), SW_HIDE);
        SetDlgItemTextW(window, IDC_REPORT_BODY, data->text.empty() ?
            (data->german ? L"Noch kein Startbericht vorhanden." : L"No launch report yet.") : data->text.c_str());
        SetFocus(GetDlgItem(window, data->confirm ? IDCANCEL : IDC_REPORT_BODY));
        SendDlgItemMessageW(window, IDC_REPORT_BODY, EM_SETSEL, 0, 0);
        return FALSE;
    }
    if (!data) return FALSE;
    if (message == WM_GETMINMAXINFO) data->layout.limit(lparam);
    else if (message == WM_SIZE && wparam != SIZE_MINIMIZED) data->layout.resize(window);
    else if (message == WM_CLOSE || (message == WM_COMMAND && (LOWORD(wparam) == IDOK || LOWORD(wparam) == IDCANCEL)))
        EndDialog(window, message == WM_COMMAND ? LOWORD(wparam) : IDCANCEL);
    else return FALSE;
    return TRUE;
}

bool open_in_shell(HWND owner, const std::wstring& target) {
    return reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
}

void open_folder(HWND dialog, const Model& model, const std::filesystem::path& path) {
    if (open_in_shell(dialog, path.wstring())) return;
    // Some Proton sessions cannot start a Linux file manager from a Win32 path.
    MessageBoxW(dialog, path.c_str(), model.t(L"Open this folder in your file manager",
        L"Öffne diesen Ordner im Dateimanager"), MB_OK | MB_ICONINFORMATION);
}

void label(HWND window, int id, const wchar_t* text) {
    SetDlgItemTextW(window, id, text);
}

int selected(HWND window) {
    const auto item = SendDlgItemMessageW(window, IDC_MOD_LIST, LB_GETCURSEL, 0, 0);
    return item == LB_ERR ? -1 : static_cast<int>(SendDlgItemMessageW(window, IDC_MOD_LIST, LB_GETITEMDATA, item, 0));
}

const Row* row_at(const Model& model, int index) {
    if (index == 0) return &model.base;
    return index > 0 && static_cast<std::size_t>(index) <= model.rows.size() ? &model.rows[index - 1] : nullptr;
}

std::wstring query(HWND window, int id) {
    wchar_t text[257]{};
    GetDlgItemTextW(window, id, text, 257);
    return text;
}

bool matches(const std::wstring& text, const std::wstring& needle) {
    return needle.empty() || (!text.empty() && FindNLSStringEx(LOCALE_NAME_USER_DEFAULT,
        FIND_FROMSTART | NORM_IGNORECASE, text.c_str(), -1, needle.c_str(), -1, nullptr, nullptr, nullptr, 0) >= 0);
}

void choices(HWND window, int id, std::initializer_list<const wchar_t*> items) {
    const auto previous = SendDlgItemMessageW(window, id, CB_GETCURSEL, 0, 0);
    SendDlgItemMessageW(window, id, CB_RESETCONTENT, 0, 0);
    for (auto item : items) SendDlgItemMessageW(window, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
    SendDlgItemMessageW(window, id, CB_SETCURSEL, previous == CB_ERR ? 0 : previous, 0);
}

std::wstring title(const Model& model, const std::string& id, const FeaturePreview& feature) {
    return feature.name.empty() ? feature_name(model, id) : feature.name;
}

const wchar_t* state_text(const Model& model, bool enabled) {
    return enabled ? model.t(L"On", L"An") : model.t(L"Off", L"Aus");
}

bool switch_selected(const FeaturePreview& feature) {
    // Turning off a group member must propose disabling its supplying group as well.
    return feature.requested || feature.bundled;
}

bool attention(const FeaturePreview& feature) {
    return !feature.reason.empty() || switch_selected(feature) != feature.effective;
}

const Leaf* selection(HWND window, const ManagerDialog& dialog) {
    const auto tree = GetDlgItem(window, IDC_FEATURE_TREE);
    TVITEMW item{};
    item.mask = TVIF_PARAM;
    item.hItem = TreeView_GetSelection(tree);
    if (!item.hItem || !TreeView_GetItem(tree, &item) || item.lParam <= 0 ||
        static_cast<std::size_t>(item.lParam) > dialog.leaves.size()) return nullptr;
    return &dialog.leaves[item.lParam - 1];
}

bool editable(const Model& model, const Row& row) {
    return &row == &model.base || row.can_enable();
}

std::wstring source_label(const Model& model, const Row& row) {
    if (row.source.starts_with("workshop:")) {
        const auto item = row.source.substr(9);
        return item.empty() ? L"Steam Workshop" : L"Steam Workshop #" + wide(item);
    }
    return model.t(L"Local ZIP", L"Lokales ZIP");
}

struct Destination {
    int index;
    std::string id;
    std::wstring name;
    bool values{};
};

std::vector<Destination> related(const Model& model, const Row& row, const Leaf* leaf) {
    std::vector<Destination> result;
    const auto add = [&](const std::string& package, const std::string& id, const wchar_t* kind) {
        for (int i = 0; i <= static_cast<int>(model.rows.size()); ++i) {
            const auto& target = *row_at(model, i);
            if (target.package.id != package) continue;
            const auto value = id.find('@') != std::string::npos;
            std::wstring name = target.name;
            if (value) {
                if (target.values.empty()) continue;
                name += L" / " + wide(id);
            } else if (!id.empty()) {
                const auto feature = target.features.find(id);
                if (feature == target.features.end()) continue;
                name += L" / " + title(model, id, feature->second);
            }
            if (i > 0) name += L"  (" + source_label(model, target) + L")";
            result.push_back({i, id, kind + std::wstring(L"   ") + name, value});
        }
    };
    if (leaf && !leaf->id.empty()) {
        const auto rule = row.package.rules.find(leaf->id);
        if (rule != row.package.rules.end()) {
            const auto links = [&](const auto& groups, const wchar_t* kind) {
                for (const auto& group : groups)
                    for (const auto& alternative : workshop::parts(group, '+')) {
                        const auto key = workshop::qualify(row.package.id, alternative);
                        const auto separator = key.rfind('.');
                        add(key.substr(0, separator), key.substr(separator + 1), kind);
                    }
            };
            links(rule->second.needs, model.t(L"Requires", L"Benötigt"));
            links(rule->second.includes, model.t(L"Includes", L"Enthält"));
            links(rule->second.conflicts, model.t(L"Conflicts with", L"Konflikt mit"));
        }
        if (const auto requirement = row.package.prerequisites.find(leaf->id); requirement != row.package.prerequisites.end())
            for (const auto& option : model.rows)
                for (const auto& [id, claim] : option.package.claims)
                    if (claim.capability == requirement->second.capability && claim.mode == requirement->second.mode)
                        add(option.package.id, id, model.t(L"Requires", L"Benötigt"));
    }
    for (const auto& package : row.package.requires_ids) add(package, {}, model.t(L"Requires", L"Benötigt"));
    for (const auto& package : row.package.conflicts) add(package, {}, model.t(L"Conflicts with", L"Konflikt mit"));
    return result;
}

void feature_details(HWND window, const ManagerDialog& dialog) {
    auto& model = dialog.model;
    const auto row = row_at(model, selected(window));
    const auto leaf = selection(window, dialog);
    EnableWindow(GetDlgItem(window, IDC_REQUIREMENT), row && !related(model, *row, leaf).empty());
    const auto toggle = GetDlgItem(window, IDC_FEATURE_TOGGLE);
    EnableWindow(toggle, FALSE);
    label(window, IDC_FEATURE_TOGGLE, model.t(L"Toggle switch", L"Umschalten"));
    std::wstring text;
    if (row && leaf && !leaf->id.empty()) {
        const auto& feature = row->features.at(leaf->id);
        text = title(model, leaf->id, feature) + L"    " +
            (feature.networked ? model.t(L"Must match in multiplayer", L"Im Mehrspieler abzugleichen") :
                model.t(L"Local", L"Lokal"));
        text += model.t(L"\r\nRequested ", L"\r\nGewünscht ");
        text += state_text(model, feature.requested);
        text += model.t(L"    Planned ", L"    Geplant ");
        text += state_text(model, feature.effective);
        text += model.t(L"    Default ", L"    Vorgabe ");
        text += state_text(model, feature.inherited);
        if (feature.bundled) text += model.t(L"\r\nEnabled by a group.", L"\r\nÜber eine Gruppe aktiviert.");
        if (!row->selected) text += model.t(L"\r\nThis mod is disabled.", L"\r\nDiese Mod ist deaktiviert.");
        if (!feature.reason.empty()) text += L"\r\n" + feature.reason;
        if (!feature.description.empty()) text += L"\r\n" + feature.description;
        if (!feature.details.empty()) text += L"\r\n" + feature.details;
        text += L"\r\n" + wide(leaf->id);
        label(window, IDC_FEATURE_TOGGLE, switch_selected(feature) ? model.t(L"Turn off", L"Ausschalten") :
            model.t(L"Turn on", L"Einschalten"));
        EnableWindow(toggle, editable(model, *row) && row->package.fixes.contains(leaf->id));
    } else if (row && leaf) {
        const auto& [name, value] = row->values.at(leaf->value);
        text = name + L"\r\n" + value;
        label(window, IDC_FEATURE_TOGGLE, model.t(L"Edit values", L"Werte bearbeiten"));
        EnableWindow(toggle, IsWindowEnabled(GetDlgItem(window, IDC_EDIT_MOD_SETTINGS)));
    } else if (row) {
        text = dialog.leaves.empty() ? model.t(L"No matching settings.", L"Keine passenden Einstellungen.") :
            model.t(L"Select an entry. Use Space to edit it.", L"Wähle einen Eintrag. Mit der Leertaste kannst du ihn ändern.");
    }
    label(window, IDC_FEATURE_DETAILS, text.c_str());
}

HTREEITEM add_item(HWND tree, HTREEITEM parent, const std::wstring& text, std::size_t index) {
    TVINSERTSTRUCTW item{};
    item.hParent = parent;
    item.hInsertAfter = TVI_LAST;
    item.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_STATE;
    item.item.pszText = const_cast<wchar_t*>(text.c_str());
    item.item.lParam = static_cast<LPARAM>(index);
    item.item.stateMask = TVIS_BOLD;
    item.item.state = index ? 0 : TVIS_BOLD;
    return TreeView_InsertItem(tree, &item);
}

struct Redraw {
    HWND window;
    explicit Redraw(HWND target) : window(target) { SendMessageW(window, WM_SETREDRAW, FALSE, 0); }
    ~Redraw() {
        SendMessageW(window, WM_SETREDRAW, TRUE, 0);
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
    }
};

void fill_tree(HWND window, ManagerDialog& dialog, std::string_view keep = {}) {
    const auto tree = GetDlgItem(window, IDC_FEATURE_TREE);
    const auto& model = dialog.model;
    const auto row = row_at(model, selected(window));
    const auto needle = query(window, IDC_FEATURE_SEARCH);
    const auto filter = SendDlgItemMessageW(window, IDC_FEATURE_STATUS, CB_GETCURSEL, 0, 0);
    using Entry = std::pair<std::wstring, Leaf>;
    std::map<std::wstring, std::vector<Entry>> groups;
    if (row) {
        for (const auto& [id, feature] : row->features) {
            if ((filter == 1 && !switch_selected(feature)) || (filter == 2 && switch_selected(feature)) ||
                (filter == 3 && !attention(feature)) || (filter == 4 && feature.networked) ||
                (filter == 5 && !feature.networked) || filter == 6) continue;
            const auto group = feature.category.empty() ? model.t(L"Startup switches", L"Startschalter") : feature.category;
            const auto name = title(model, id, feature);
            if (!matches(name, needle) && !matches(wide(id), needle) && !matches(group, needle) &&
                !matches(feature.description, needle) && !matches(feature.reason, needle) && !matches(feature.details, needle)) continue;
            std::wstring text = attention(feature) ? L"!  " : L"";
            text += feature.bundled ? model.t(L"Group", L"Gruppe") : state_text(model, feature.requested);
            text += L" → ";
            text += state_text(model, feature.effective);
            text += feature.networked ? L"  ·  MP   " : model.t(L"  ·  Local   ", L"  ·  Lokal   ");
            groups[group].emplace_back(text + name, Leaf{id});
        }
        if (filter == 0 || filter == 6) {
            const auto group = model.t(L"Startup values", L"Startwerte");
            for (std::size_t i = 0; i < row->values.size(); ++i) {
                const auto& [name, value] = row->values[i];
                if (matches(name, needle) || matches(value, needle) || matches(group, needle))
                    groups[group].emplace_back(name + L"    " + value, Leaf{{}, i});
            }
        }
    }
    struct Rebuild {
        bool& active;
        explicit Rebuild(bool& flag) : active(flag) { active = true; }
        ~Rebuild() { active = false; }
    } rebuilding(dialog.filling);
    const Redraw redraw(tree);
    TreeView_DeleteAllItems(tree);
    dialog.leaves.clear();
    HTREEITEM target{};
    for (const auto& [group, entries] : groups) {
        const auto branch = add_item(tree, TVI_ROOT, group + L"  (" + std::to_wstring(entries.size()) + L")", 0);
        for (const auto& [text, leaf] : entries) {
            dialog.leaves.push_back(leaf);
            const auto item = add_item(tree, branch, text, dialog.leaves.size());
            if (!target || (!keep.empty() && leaf.id == keep)) target = item;
        }
        TreeView_Expand(tree, branch, TVE_EXPAND);
    }
    if (target) {
        TreeView_SelectItem(tree, target);
        TreeView_EnsureVisible(tree, target);
        if (keep.empty()) TreeView_SelectSetFirstVisible(tree, TreeView_GetRoot(tree));
    }
    feature_details(window, dialog);
}

Check check_key(const Row* row) {
    if (!row) return {std::string(base_repo), RONMODBASE_RELEASE_VERSION};
    if (!row->package.github.empty())
        return {row->package.github, row->package.version};
    return {};
}

std::wstring page(const ManagerDialog& dialog, const Row* row) {
    const auto key = check_key(row);
    if (const auto result = dialog.results.find(key); result != dialog.results.end() && !result->second.link.empty())
        return result->second.link;
    if (!row) return std::wstring(base_page);
    if (row->source.starts_with("workshop:") && !row->package.item_id.empty())
        return L"https://steamcommunity.com/sharedfiles/filedetails/?id=" + wide(row->package.item_id);
    if (!row->package.github.empty()) return L"https://github.com/" + wide(row->package.github) + L"/releases";
    return updates::homepage(row->package.homepage);
}

void details(HWND window, const ManagerDialog& dialog) {
    auto& model = dialog.model;
    const auto index = selected(window);
    const auto row = row_at(model, index);
    const auto package = index > 0 ? row : nullptr;
    std::wstring text;
    if (package) {
        text = row->name + L"    " + wide(row->package.version) + L"\r\n" + source_label(model, *row);
        if (!row->problem.empty()) text += L"\r\n" + row->problem;
        if (!row->package.author.empty())
            text += std::wstring(model.t(L"\r\nBy ", L"\r\nVon ")) + wide(row->package.author);
        const auto& description = model.german && !row->package.description_de.empty() ?
            row->package.description_de : row->package.description;
        if (!description.empty()) text += L"\r\n" + wide(description);
        if (!row->package.item_id.empty())
            text += model.t(L"\r\nSteam downloads Workshop updates.", L"\r\nSteam lädt Workshop-Updates herunter.");
    } else if (row) {
        text = L"RONModBase " + wide(RONMODBASE_RELEASE_VERSION);
        if (!row->problem.empty()) text += L"\r\n" + row->problem;
        if (!model.message.empty()) text += L"\r\n" + model.message + L"\r\n" + model.log_path.wstring();
        for (const auto& [capability, mode] : model.modes)
            if (mode.providers.size() > 1)
                text += L"\r\n" + capability_name(model, capability) + L" — " +
                    (mode.selected.empty() ? model.t(L"choose a mode", L"Modus auswählen") : mode_name(model,mode.selected));
    } else {
        text = model.t(L"No matching mods.", L"Keine passenden Mods.");
    }
    const auto key = check_key(package);
    if (row) {
        if (const auto result = dialog.results.find(key); result != dialog.results.end())
            text += L"\r\n" + result->second.text;
    }
    label(window, IDC_MOD_DETAILS, text.c_str());
    const bool confirm = package && row->selected && row->can_enable() &&
        (!row->approved || model.choices.at(row->package.id).digest != row->package.digest);
    label(window, IDC_ENABLE_MOD, confirm ? model.t(L"Confirm version", L"Version bestätigen") :
        model.t(L"Enable", L"Aktivieren"));
    EnableWindow(GetDlgItem(window, IDC_ENABLE_MOD), package && row->can_enable() && (!row->selected || confirm));
    EnableWindow(GetDlgItem(window, IDC_DISABLE_MOD), package && row->selected);
    const bool switches = row && editable(model, *row) && !row->package.fixes.empty();
    EnableWindow(GetDlgItem(window, IDC_FEATURE_BULK), switches);
    EnableWindow(GetDlgItem(window, IDC_FEATURE_RESET), switches);
    EnableWindow(GetDlgItem(window, IDC_EDIT_MOD_SETTINGS), row &&
        (package ? row->can_enable() && !row->package.native_settings.empty() : !dialog.native_plugins.empty()));
    EnableWindow(GetDlgItem(window, IDC_CHOOSE_MODE), std::ranges::any_of(model.modes, [](const auto& entry) {
        return entry.second.providers.size() > 1;
    }));
    EnableWindow(GetDlgItem(window, IDC_CHECK_UPDATE), row && !dialog.job && !key.first.empty());
    EnableWindow(GetDlgItem(window, IDC_CHECK_ALL), !dialog.job);
    EnableWindow(GetDlgItem(window, IDC_OPEN_RELEASE), row && !page(dialog, package).empty());
    EnableWindow(GetDlgItem(window, IDOK), model.ready());
    label(window, IDC_NOTICE, dialog.job ? model.t(L"Checking for updates...", L"Suche nach Updates ...") :
        !model.message.empty() ? model.t(L"Last start failed. Select RONModBase for details.", L"Start fehlgeschlagen. Wähle RONModBase für Details.") :
        !model.ready() ? model.t(L"Resolve the marked issues before playing.", L"Klär vor dem Spielen die markierten Probleme.") :
        model.t(L"Ready to play. Changes apply to the next start.", L"Spielbereit. Änderungen gelten beim nächsten Start."));
}

void fill(HWND window, ManagerDialog& dialog, int index, std::string keep = {}) {
    const auto& model = dialog.model;
    const auto list = GetDlgItem(window, IDC_MOD_LIST);
    const auto needle = query(window, IDC_MOD_SEARCH);
    const auto filter = SendDlgItemMessageW(window, IDC_MOD_STATUS, CB_GETCURSEL, 0, 0);
    const auto source = SendDlgItemMessageW(window, IDC_MOD_SOURCE, CB_GETCURSEL, 0, 0);
    const Redraw redraw(list);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    int target = 0;
    int longest = 0;
    const auto dc = GetDC(list);
    const auto previous = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(list, WM_GETFONT, 0, 0)));
    for (int i = 0; i <= static_cast<int>(model.rows.size()); ++i) {
        const auto& row = *row_at(model, i);
        const auto base = i == 0;
        const auto shop = row.source.starts_with("workshop:");
        const bool partial = row.selected && std::ranges::any_of(row.features, [](const auto& entry) {
            return attention(entry.second);
        });
        if ((filter == 1 && !row.selected) || (filter == 2 && row.selected) ||
            (filter == 3 && row.problem.empty() && !partial) ||
            (source == 1 && (shop || base)) || (source == 2 && !shop) || (source == 3 && !base)) continue;
        const auto status = !row.problem.empty() ? model.t(L"! Issue", L"! Problem") :
            partial ? model.t(L"! Partial", L"! Teilweise") : state_text(model, row.selected);
        auto text = std::wstring(L"[") + status + L"] " +
            (base ? L"RONModBase " + wide(RONMODBASE_RELEASE_VERSION) :
                row.name + L"  " + wide(row.package.version) + L"  ·  " + source_label(model, row));
        if (!matches(text, needle) && !matches(wide(row.package.id), needle) && !matches(row.problem, needle) &&
            !matches(wide(row.package.author), needle) && !matches(wide(row.package.description), needle) &&
            !matches(wide(row.package.description_de), needle)) continue;
        const auto item = SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
        if (item < 0) continue;
        SendMessageW(list, LB_SETITEMDATA, item, i);
        if (i == index) target = static_cast<int>(item);
        SIZE size{};
        if (GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size))
            longest = std::max(longest, static_cast<int>(size.cx));
    }
    SelectObject(dc, previous);
    ReleaseDC(list, dc);
    SendMessageW(list, LB_SETHORIZONTALEXTENT, longest + 12, 0);
    SendMessageW(list, LB_SETCURSEL, target, 0);
    details(window, dialog);
    fill_tree(window, dialog, selected(window) == index ? keep : std::string_view{});
}

void navigate(HWND window, ManagerDialog& dialog, const Row& row) {
    const auto destinations = related(dialog.model, row, selection(window, dialog));
    if (destinations.empty()) return;
    std::size_t choice = 1;
    if (destinations.size() > 1) {
        struct MenuOwner {
            HMENU handle = CreatePopupMenu();
            ~MenuOwner() { if (handle) DestroyMenu(handle); }
        } menu;
        if (!menu.handle) throw std::runtime_error("Cannot open the dependencies menu");
        UINT_PTR command = 1;
        for (const auto& target : destinations)
            if (!AppendMenuW(menu.handle, MF_STRING, command++, target.name.c_str()))
                throw std::runtime_error("Cannot list dependencies");
        RECT anchor{};
        GetWindowRect(GetDlgItem(window, IDC_REQUIREMENT), &anchor);
        choice = TrackPopupMenu(menu.handle, TPM_RETURNCMD | TPM_NONOTIFY, anchor.left, anchor.bottom, 0, window, nullptr);
        if (!choice || choice > destinations.size()) return;
    }
    const auto& target = destinations[choice - 1];
    // The destination may be hidden by filters in either pane.
    SendDlgItemMessageW(window, IDC_MOD_SOURCE, CB_SETCURSEL, 0, 0);
    SendDlgItemMessageW(window, IDC_MOD_STATUS, CB_SETCURSEL, 0, 0);
    SendDlgItemMessageW(window, IDC_FEATURE_STATUS, CB_SETCURSEL, target.values ? 6 : 0, 0);
    label(window, IDC_MOD_SEARCH, L"");
    label(window, IDC_FEATURE_SEARCH, L"");
    fill(window, dialog, target.index, target.id);
    SetFocus(GetDlgItem(window, target.id.empty() ? IDC_MOD_LIST : IDC_FEATURE_TREE));
}

void edit_values(HWND window, ManagerDialog& dialog, const Row& row) {
    auto& model = dialog.model;
    if (&row == &model.base) {
        mod_settings::edit_configured_native_settings(window, model.profile, dialog.native_plugins, model.german);
        return;
    }
    if (!row.can_enable()) return;
    const auto& manifests = row.package.native_settings;
    if (manifests.empty()) return;
    auto manifest = manifests.begin();
    if (manifests.size() > 1) {
        const auto menu = CreatePopupMenu();
        if (!menu) throw std::runtime_error("Cannot open mod settings menu");
        struct MenuOwner {
            HMENU handle;
            ~MenuOwner() { DestroyMenu(handle); }
        } owner{menu};
        UINT_PTR command = 1;
        for (const auto& entry : manifests)
            if (!AppendMenuW(menu, MF_STRING, command++, wide(entry.first).c_str()))
                throw std::runtime_error("Cannot add startup values to the settings menu");
        RECT button{};
        GetWindowRect(GetDlgItem(window, IDC_EDIT_MOD_SETTINGS), &button);
        const auto choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, button.left, button.bottom, 0, window, nullptr);
        if (choice <= 0 || static_cast<std::size_t>(choice) > manifests.size()) return;
        std::advance(manifest, choice - 1);
    }
    mod_settings::edit_managed_native_settings(window, model.profile, manifest->second, manifest->first, model.german);
}

void edit_switches(HWND window, Model& model, const Row& row) {
    std::vector<mod_settings::StartupSwitch> switches;
    for (const auto& [id, feature] : row.features)
        if (const auto found = row.package.fixes.find(id); found != row.package.fixes.end())
            switches.push_back({id, title(model, id, feature), feature.reason.empty() ? feature.description : feature.reason,
                                found->second, switch_selected(feature), feature.inherited});
    if (switches.empty()) return;
    if (const auto edited = mod_settings::edit_startup_switches(window, row.name, switches, model.german))
        model.confirm_edit(window, row, edited->changes, edited->reset);
}

void choose_mode(HWND window, Model& model) {
    const auto menu = CreatePopupMenu();
    if (!menu) throw std::runtime_error("Cannot open the patch mode menu");
    struct MenuOwner {
        HMENU handle;
        ~MenuOwner() { DestroyMenu(handle); }
    } owner{menu};
    std::vector<std::pair<std::string, std::string>> commands;
    for (const auto& [capability, modes] : model.modes) {
        if (modes.providers.size() < 2) continue;
        if (!commands.empty()) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        const auto title = capability_name(model, capability);
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, title.c_str());
        for (const auto& [mode, providers] : modes.providers) {
            auto text = mode_name(model,mode) + L" (";
            for (std::size_t i = 0; i < providers.size(); ++i) {
                if (i) text += L", ";
                text += providers[i];
            }
            text += L")";
            commands.emplace_back(capability, mode);
            const auto checked = mode == modes.selected ? MF_CHECKED : MF_UNCHECKED;
            if (!AppendMenuW(menu, MF_STRING | checked, commands.size(), text.c_str()))
                throw std::runtime_error("Cannot add a patch mode to the menu");
        }
    }
    if (commands.empty()) return;
    RECT anchor{};
    GetWindowRect(GetDlgItem(window, IDC_CHOOSE_MODE), &anchor);
    const auto selection = static_cast<std::size_t>(TrackPopupMenu(
        menu, TPM_RETURNCMD | TPM_NONOTIFY, anchor.left, anchor.bottom, 0, window, nullptr));
    if (selection && selection <= commands.size()) {
        const auto& [capability, mode] = commands[selection - 1];
        if (model.modes.at(capability).selected == mode) return;
        // Resolve against the same source/version-specific preference used by choose_mode.
        auto draft = model;
        draft.mode_choices[draft.mode_keys.at(capability)] = mode;
        draft.validate();
        auto summary = capability_name(model, capability) + L" → " + mode_name(model,mode);
        const auto compare = [&](const Row& before, const Row& after) {
            if (!after.selected) return;
            std::wstring changes;
            for (const auto& [id, feature] : after.features) {
                const auto& original = before.features.at(id);
                if (feature.effective == original.effective && feature.reason == original.reason) continue;
                changes += L"\r\n" + title(model, id, feature) + L"    " + state_text(model, original.effective) +
                    L" → " + state_text(model, feature.effective);
                if (!feature.reason.empty()) changes += L"    " + feature.reason;
            }
            if (before.values != after.values)
                for (const auto& [name, value] : after.values)
                    changes += L"\r\n" + name + L"    " + value;
            if (before.problem != after.problem && !after.problem.empty()) changes += L"\r\n" + after.problem;
            if (!changes.empty()) summary += L"\r\n\r\n" + after.name + changes;
        };
        compare(model.base, draft.base);
        for (std::size_t i = 0; i < draft.rows.size(); ++i) compare(model.rows[i], draft.rows[i]);
        if (confirm_changes(window, summary, model.german)) model.choose_mode(capability, mode);
    }
}

void start_checks(HWND window, ManagerDialog& dialog, bool all) {
    if (dialog.job) return;
    std::vector<Check> checks;
    if (all) {
        checks.push_back(check_key(nullptr));
        for (const auto& row : dialog.model.rows) {
            auto key = check_key(&row);
            if (!key.first.empty() && std::ranges::find(checks, key) == checks.end())
                checks.push_back(std::move(key));
        }
    } else {
        auto key = check_key(selected(window) > 0 ? row_at(dialog.model, selected(window)) : nullptr);
        if (!key.first.empty()) checks.push_back(std::move(key));
    }
    if (checks.empty()) return;
    auto job = std::make_shared<UpdateJob>();
    if (!SetTimer(window, update_timer, 150, nullptr)) throw std::runtime_error("Cannot start the update timer");
    try {
        std::thread([job, checks = std::move(checks), german = dialog.model.german] {
            for (const auto& key : checks) {
                if (job->cancelled) break;
                try {
                    auto result = updates::check_github(key.first, key.second, german);
                    std::lock_guard lock(job->mutex);
                    job->results.emplace(key, std::move(result));
                } catch (...) {
                    std::lock_guard lock(job->mutex);
                    job->results.emplace(key, updates::Result{german ? L"Updateprüfung fehlgeschlagen." :
                        L"Update check failed.", {}});
                }
            }
            std::lock_guard lock(job->mutex);
            job->done = true;
        }).detach();
    } catch (...) {
        KillTimer(window, update_timer);
        throw;
    }
    dialog.job = std::move(job);
    details(window, dialog);
}

void translate_manager(HWND window, const Model& model) {
    label(window, IDC_LANGUAGE_LABEL, model.t(L"Language", L"Sprache"));
    label(window, IDC_MOD_TITLE, model.t(L"&Find mods", L"&Mods suchen"));
    label(window, IDC_FEATURE_TITLE, model.t(L"&Find settings    ·    Requested → planned    ·    MP = must match",
        L"&Einstellungen suchen    ·    Gewünscht → geplant    ·    MP = abzugleichen"));
    for (const int id : {IDC_MOD_SEARCH, IDC_FEATURE_SEARCH})
        SendDlgItemMessageW(window, id, EM_SETLIMITTEXT, 256, 0);
    choices(window, IDC_MOD_STATUS, {model.t(L"All states", L"Alle Zustände"),
        model.t(L"Enabled", L"Aktiviert"), model.t(L"Disabled", L"Deaktiviert"), model.t(L"Issues", L"Probleme")});
    choices(window, IDC_MOD_SOURCE, {model.t(L"All sources", L"Alle Quellen"),
        model.t(L"Local packages", L"Lokale Pakete"), L"Steam Workshop", L"RONModBase"});
    choices(window, IDC_FEATURE_STATUS, {model.t(L"All settings", L"Alle Einstellungen"),
        model.t(L"Requested on", L"Gewünscht an"), model.t(L"Requested off", L"Gewünscht aus"),
        model.t(L"Issues / suspended", L"Probleme / ausgesetzt"), model.t(L"Local", L"Lokal"),
        model.t(L"Multiplayer", L"Mehrspieler"), model.t(L"Startup values", L"Startwerte")});
    label(window, IDC_REPORT, model.t(L"Last &report", L"Letzter &Bericht"));
    label(window, IDC_FEATURE_BULK, model.t(L"Edit switches…", L"Schalter bearbeiten…"));
    label(window, IDC_FEATURE_RESET, model.t(L"Reset switches", L"Schalter zurücksetzen"));
    label(window, IDOK, model.t(L"&Play", L"&Spielen"));
    label(window, IDCANCEL, model.t(L"Close", L"Schließen"));
    const bool legacy = std::ranges::any_of(model.config.plugins, [](const auto& entry) { return entry.second; });
    label(window, IDC_BASE_ONLY, legacy ? model.t(L"Play once without listed mods", L"Einmal ohne gelistete Mods spielen") :
        model.t(L"Play once without patch mods", L"Einmal ohne Patch-Mods spielen"));
    label(window, IDC_LARGE_ADDRESS_AWARE, model.t(L"Larger address space (LAA)", L"Größerer Adressraum (LAA)"));
    label(window, IDC_QUICK_START, model.t(L"Play directly next time", L"Künftig direkt spielen"));
    label(window, IDC_DISABLE_MOD, model.t(L"Disable", L"Deaktivieren"));
    label(window, IDC_EDIT_MOD_SETTINGS, model.t(L"Startup values…", L"Startwerte ändern…"));
    label(window, IDC_CHOOSE_MODE, model.t(L"Choose mode…", L"Modus wählen…"));
    label(window, IDC_REQUIREMENT, model.t(L"Dependencies…", L"Abhängigkeiten…"));
    label(window, IDC_REFRESH_MODS, model.t(L"Refresh list", L"Liste aktualisieren"));
    label(window, IDC_MOD_FOLDER, model.t(L"Mods folder", L"Mod-Ordner"));
    label(window, IDC_SETTINGS_FOLDER, model.t(L"Settings folder", L"Einstellungsordner"));
    label(window, IDC_DOWNLOAD_FIXES, model.t(L"Get RoNFixes", L"RoNFixes laden"));
    label(window, IDC_CHECK_UPDATE, model.t(L"Check for update", L"Update prüfen"));
    label(window, IDC_CHECK_ALL, model.t(L"Check all updates", L"Alle Updates prüfen"));
    label(window, IDC_OPEN_RELEASE, model.t(L"Open release page", L"Downloadseite öffnen"));
    label(window, IDC_OPEN_LOG, model.t(L"Open log", L"Log öffnen"));
}

INT_PTR CALLBACK dialog_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto data = reinterpret_cast<ManagerDialog*>(GetWindowLongPtrW(window, DWLP_USER));
    if (message == WM_INITDIALOG) {
        data = reinterpret_cast<ManagerDialog*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, reinterpret_cast<LONG_PTR>(data));
    }
    if (!data) return FALSE;
    auto& model = data->model;
    try {
        if (message == WM_INITDIALOG) {
            data->layout.capture(window);
            choices(window, IDC_LANGUAGE, {L"Auto", L"English", L"Deutsch"});
            SendDlgItemMessageW(window, IDC_LANGUAGE, CB_SETCURSEL, static_cast<WPARAM>(model.language), 0);
            translate_manager(window, model);
            CheckDlgButton(window, IDC_QUICK_START, model.quick ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(window, IDC_LARGE_ADDRESS_AWARE, model.large_address_aware ? BST_CHECKED : BST_UNCHECKED);
            const auto issue = std::ranges::find_if(model.rows, [](const Row& row) {
                return row.selected && !row.problem.empty();
            });
            fill(window, *data, issue == model.rows.end() || !model.message.empty() || !model.base.problem.empty() ? 0 :
                static_cast<int>(issue - model.rows.begin() + 1));
            SetFocus(GetDlgItem(window, model.ready() ? IDOK : IDC_MOD_LIST));
            return FALSE;
        }
        if (message == WM_GETMINMAXINFO) {
            data->layout.limit(lparam);
            return TRUE;
        }
        if (message == WM_SIZE && wparam != SIZE_MINIMIZED) {
            data->layout.resize(window);
            return TRUE;
        }
        if (message == WM_NOTIFY && wparam == IDC_FEATURE_TREE && !data->filling) {
            const auto& notification = *reinterpret_cast<const NMHDR*>(lparam);
            if (notification.code == TVN_SELCHANGEDW || notification.code == TVN_SELCHANGEDA)
                feature_details(window, *data);
            if (notification.code == NM_DBLCLK) {
                TVHITTESTINFO hit{};
                const auto point = GetMessagePos();
                hit.pt = {static_cast<short>(LOWORD(point)), static_cast<short>(HIWORD(point))};
                ScreenToClient(notification.hwndFrom, &hit.pt);
                TreeView_HitTest(notification.hwndFrom, &hit);
                if (!(hit.flags & TVHT_ONITEMLABEL) || hit.hItem != TreeView_GetSelection(notification.hwndFrom))
                    return FALSE;
            }
            if ((notification.code == TVN_KEYDOWN && reinterpret_cast<const NMTVKEYDOWN*>(lparam)->wVKey == VK_SPACE) ||
                notification.code == NM_DBLCLK) {
                if (selection(window, *data) && IsWindowEnabled(GetDlgItem(window, IDC_FEATURE_TOGGLE)))
                    PostMessageW(window, WM_COMMAND, IDC_FEATURE_TOGGLE, 0);
            }
            return FALSE;
        }
        if (message == WM_CLOSE) {
            EndDialog(window, static_cast<INT_PTR>(Action::cancel));
            return TRUE;
        }
        if (message == WM_TIMER && wparam == update_timer && data->job) {
            bool done;
            {
                std::lock_guard lock(data->job->mutex);
                for (auto& [key, result] : data->job->results) data->results.insert_or_assign(key, std::move(result));
                data->job->results.clear();
                done = data->job->done;
            }
            if (done) {
                KillTimer(window, update_timer);
                data->job.reset();
            }
            details(window, *data);
            return TRUE;
        }
        if (message != WM_COMMAND) return FALSE;
        const auto index = selected(window);
        const auto row = row_at(model, index);
        const auto command = LOWORD(wparam);
        switch (command) {
        case IDC_LANGUAGE: {
            if (HIWORD(wparam) != CBN_SELCHANGE) return TRUE;
            const auto choice = SendDlgItemMessageW(window, IDC_LANGUAGE, CB_GETCURSEL, 0, 0);
            const auto previous = model.language;
            if (choice < 0 || choice > static_cast<int>(Model::Language::deutsch) ||
                choice == static_cast<int>(previous)) return TRUE;
            model.set_language(static_cast<Model::Language>(choice));
            try { model.save(); }
            catch (...) {
                model.set_language(previous);
                SendDlgItemMessageW(window, IDC_LANGUAGE, CB_SETCURSEL, static_cast<WPARAM>(previous), 0);
                throw;
            }
            model.validate();
            translate_manager(window, model);
            fill(window, *data, index);
            return TRUE;
        }
        case IDC_MOD_SEARCH:
        case IDC_MOD_STATUS:
        case IDC_MOD_SOURCE:
            if (HIWORD(wparam) == (command == IDC_MOD_SEARCH ? EN_CHANGE : CBN_SELCHANGE))
                fill(window, *data, index);
            return TRUE;
        case IDC_FEATURE_SEARCH:
        case IDC_FEATURE_STATUS:
            if (HIWORD(wparam) == (command == IDC_FEATURE_SEARCH ? EN_CHANGE : CBN_SELCHANGE))
                fill_tree(window, *data);
            return TRUE;
        case IDC_MOD_LIST:
            if (HIWORD(wparam) == LBN_SELCHANGE) {
                details(window, *data);
                fill_tree(window, *data);
            }
            return TRUE;
        case IDOK:
            if (GetFocus() == GetDlgItem(window, IDC_FEATURE_SEARCH))
                SetFocus(GetDlgItem(window, IDC_FEATURE_TREE));
            else if (GetFocus() == GetDlgItem(window, IDC_MOD_SEARCH))
                SetFocus(GetDlgItem(window, IDC_MOD_LIST));
            else if (GetFocus() == GetDlgItem(window, IDC_FEATURE_TREE)) {
                if (IsWindowEnabled(GetDlgItem(window, IDC_FEATURE_TOGGLE)))
                    PostMessageW(window, WM_COMMAND, IDC_FEATURE_TOGGLE, 0);
            } else if (model.ready()) EndDialog(window, static_cast<INT_PTR>(Action::play));
            return TRUE;
        case IDC_BASE_ONLY:
            EndDialog(window, static_cast<INT_PTR>(Action::base_only));
            return TRUE;
        case IDCANCEL:
            EndDialog(window, static_cast<INT_PTR>(Action::cancel));
            return TRUE;
        case IDC_ENABLE_MOD:
        case IDC_DISABLE_MOD:
            if (index > 0) model.toggle(index - 1, window, command == IDC_DISABLE_MOD);
            fill(window, *data, index);
            return TRUE;
        case IDC_REFRESH_MODS: {
            const auto id = row ? row->package.id : std::string{};
            const auto source = row ? row->source : std::string{};
            model.scan();
            data->native_plugins = mod_settings::configured_native_plugins(model.profile, model.config);
            const auto found = std::ranges::find_if(model.rows, [&](const Row& item) {
                return item.package.id == id && item.source == source;
            });
            fill(window, *data, index > 0 && found != model.rows.end() ? static_cast<int>(found - model.rows.begin()) + 1 : 0);
            return TRUE;
        }
        case IDC_REPORT: {
            const auto text = model.last_report();
            ReportDialog report{{}, model.german, false, text};
            if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_REPORT), window,
                    report_proc, reinterpret_cast<LPARAM>(&report)) == -1)
                throw std::runtime_error("Cannot open the launch report");
            return TRUE;
        }
        case IDC_FEATURE_TOGGLE:
        case IDC_FEATURE_RESET:
        case IDC_FEATURE_BULK:
        case IDC_EDIT_MOD_SETTINGS: {
            if (!row || !editable(model, *row) || !IsWindowEnabled(GetDlgItem(window, command))) return TRUE;
            const auto leaf = selection(window, *data);
            const auto id = leaf ? leaf->id : std::string{};
            if (command == IDC_FEATURE_RESET) model.confirm_edit(window, *row, {}, true);
            else if (command == IDC_FEATURE_BULK) edit_switches(window, model, *row);
            else if (command == IDC_EDIT_MOD_SETTINGS || (leaf && id.empty())) {
                edit_values(window, *data, *row);
                model.validate();
            } else if (!id.empty() && row->package.fixes.contains(id)) {
                model.confirm_edit(window, *row, {{id, !switch_selected(row->features.at(id))}}, false);
            }
            fill(window, *data, index, id);
            return TRUE;
        }
        case IDC_REQUIREMENT:
            if (row) navigate(window, *data, *row);
            return TRUE;
        case IDC_CHOOSE_MODE: {
            const auto leaf = selection(window, *data);
            const auto id = leaf ? leaf->id : std::string{};
            choose_mode(window, model);
            fill(window, *data, index, id);
            return TRUE;
        }
        case IDC_MOD_FOLDER: {
            const auto path = model.installation / L"patch-mods";
            open_folder(window, model, std::filesystem::is_directory(path) ? path : model.installation);
            return TRUE;
        }
        case IDC_SETTINGS_FOLDER:
            std::filesystem::create_directories(model.state);
            open_folder(window, model, model.state);
            return TRUE;
        case IDC_LARGE_ADDRESS_AWARE: {
            try { model.choose_large_address_aware(IsDlgButtonChecked(window, IDC_LARGE_ADDRESS_AWARE) == BST_CHECKED); }
            catch (...) {
                CheckDlgButton(window, IDC_LARGE_ADDRESS_AWARE, model.large_address_aware ? BST_CHECKED : BST_UNCHECKED);
                throw;
            }
            return TRUE;
        }
        case IDC_QUICK_START: {
            const bool previous = model.quick;
            model.quick = IsDlgButtonChecked(window, IDC_QUICK_START) == BST_CHECKED;
            try { model.save(); }
            catch (...) {
                model.quick = previous;
                CheckDlgButton(window, IDC_QUICK_START, previous ? BST_CHECKED : BST_UNCHECKED);
                throw;
            }
            return TRUE;
        }
        case IDC_OPEN_LOG:
            open_folder(window, model, model.log_path);
            return TRUE;
        case IDC_DOWNLOAD_FIXES:
        case IDC_OPEN_RELEASE: {
            const auto target = LOWORD(wparam) == IDC_DOWNLOAD_FIXES ? std::wstring(ronfixes_page) :
                page(*data, index > 0 ? row : nullptr);
            if (!target.empty() && !open_in_shell(window, target))
                MessageBoxW(window, target.c_str(), model.t(L"Open this link in your browser", L"Öffne diesen Link im Browser"),
                    MB_OK | MB_ICONINFORMATION);
            return TRUE;
        }
        case IDC_CHECK_UPDATE:
        case IDC_CHECK_ALL:
            start_checks(window, *data, LOWORD(wparam) == IDC_CHECK_ALL);
            return TRUE;
        default:
            return FALSE;
        }
    } catch (const std::exception& error) {
        const auto text = wide(error.what());
        MessageBoxW(window, text.c_str(), L"RONModBase", MB_OK | MB_ICONERROR);
        return TRUE;
    }
}

struct Countdown {
    const Model& model;
    ULONGLONG until{};
};

INT_PTR CALLBACK countdown_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        const auto data = reinterpret_cast<Countdown*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        label(window, IDOK, data->model.t(L"Play now", L"Jetzt spielen"));
        label(window, IDC_MANAGE, data->model.t(L"Manage mods", L"Mods verwalten"));
        label(window, IDC_NOTICE, data->model.t(L"Starting in 3 seconds...", L"Spiel startet in 3 Sekunden ..."));
        data->until = GetTickCount64() + 3000;
        if (!SetTimer(window, countdown_timer, 100, nullptr)) {
            EndDialog(window, static_cast<INT_PTR>(Action::manage));
            return TRUE;
        }
        SetFocus(GetDlgItem(window, IDOK));
        return FALSE;
    }
    const auto data = reinterpret_cast<Countdown*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!data) return FALSE;
    if (message == WM_CLOSE) {
        EndDialog(window, static_cast<INT_PTR>(Action::cancel));
        return TRUE;
    }
    if (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL) {
        EndDialog(window, static_cast<INT_PTR>(Action::manage));
        return TRUE;
    }
    if (message == WM_TIMER && wparam == countdown_timer) {
        if (GetFocus() == GetDlgItem(window, IDC_MANAGE)) {
            data->until = GetTickCount64() + 3000;
            label(window, IDC_NOTICE, data->model.t(L"Automatic start paused", L"Automatischer Start pausiert"));
            return TRUE;
        }
        const auto now = GetTickCount64();
        if (now >= data->until) EndDialog(window, static_cast<INT_PTR>(Action::play));
        else {
            const auto seconds = std::to_wstring((data->until - now + 999) / 1000);
            const auto text = data->model.german ? L"Spiel startet in " + seconds + L" s ..." :
                L"Starting in " + seconds + L" s...";
            label(window, IDC_NOTICE, text.c_str());
        }
        return TRUE;
    }
    if (message == WM_COMMAND && (LOWORD(wparam) == IDOK || LOWORD(wparam) == IDC_MANAGE)) {
        EndDialog(window, static_cast<INT_PTR>(LOWORD(wparam) == IDOK ? Action::play : Action::manage));
        return TRUE;
    }
    return FALSE;
}

Action result(INT_PTR value) {
    if (value == -1) throw std::runtime_error("Cannot open the RONModBase mod manager");
    return static_cast<Action>(value);
}
}

bool confirm_changes(HWND owner, const std::wstring& text, bool german) {
    if (text.empty()) return false;
    ReportDialog report{{}, german, true, text};
    const auto result = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_REPORT), owner,
        report_proc, reinterpret_cast<LPARAM>(&report));
    if (result == -1) throw std::runtime_error("Cannot open the changes dialog");
    return result == IDOK;
}

Action show_manager(Model& model) {
    const INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_TREEVIEW_CLASSES};
    if (!InitCommonControlsEx(&controls)) throw std::runtime_error("Cannot initialize launcher controls");
    ManagerDialog data{model};
    data.native_plugins = mod_settings::configured_native_plugins(model.profile, model.config);
    const auto value = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_MANAGER),
        nullptr, dialog_proc, reinterpret_cast<LPARAM>(&data));
    if (data.job) data.job->cancelled = true;
    return result(value);
}

Action show_countdown(const Model& model) {
    Countdown data{model};
    return result(DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_COUNTDOWN),
        nullptr, countdown_proc, reinterpret_cast<LPARAM>(&data)));
}
}
