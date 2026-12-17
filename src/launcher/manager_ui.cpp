#include "manager_ui.hpp"

#ifdef _MSC_VER
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif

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
#include <set>
#include <windowsx.h>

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
            if (id == IDC_PROFILE || id == IDC_FEATURE_STATUS)
                SendMessageW(child, CB_GETDROPPEDCONTROLRECT, 0, reinterpret_cast<LPARAM>(&box));
            else
                GetWindowRect(child, &box);
            MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&box), 2);
        }
    }
    void resize(HWND window,bool details_only=false) const {
        RECT bounds{};
        GetClientRect(window, &bounds);
        const auto dx = bounds.right - client.cx, dy = bounds.bottom - client.cy;
        const auto left = dx / 3, split = dy * 2 / 3;
        for (const auto& [id, box] : controls) {
            if (details_only && id!=IDC_FEATURE_DETAILS) continue;
            auto x = box.left, y = box.top, w = box.right - x, h = box.bottom - y;
            switch (id) {
            case IDC_REPORT_BODY: w += dx; h += dy; break;
            case IDC_NOTICE: case IDC_UNDO: case IDC_CHANGES: y += dy; break;
            case IDC_OPTIONS: case IDC_RESOLVE: case IDC_FEATURE_STATUS: case IDC_MARK_MENU: x += dx; break;
            case IDC_PROFILE_LABEL: case IDC_PROFILE: case IDC_PROFILES: break;
            case IDC_MOD_TITLE: case IDC_MOD_SEARCH: w += left; break;
            case IDC_ADD_MOD: case IDC_REFRESH_MODS: x += left; break;
            case IDC_MOD_LIST: w += left; h += split; break;
            case IDC_MOD_DETAILS: w += left; y += split; h += dy - split; break;
            case IDC_FEATURE_TITLE: case IDC_FEATURE_SEARCH: x += left; w += dx - left; break;
            case IDC_FEATURE_TREE: x += left; w += dx - left; h += split; break;
            case IDC_FEATURE_DETAILS: {
                x += left; w += dx-left; y += split; h += dy-split;
                if (GetWindowLongPtrW(GetDlgItem(window,IDC_MARK_ON),GWL_STYLE)&WS_VISIBLE) {
                    const auto bar=controls.at(IDC_MARK_ON).bottom-controls.at(IDC_FEATURE_TREE).bottom;
                    y+=bar; h-=bar;
                }
                if (GetWindowLongPtrW(GetDlgItem(window,IDC_REQUIREMENT),GWL_STYLE)&WS_VISIBLE)
                    h-=box.bottom-controls.at(IDC_REQUIREMENT).top;
                break;
            }
            case IDC_REQUIREMENT: x += left; w += dx-left; y += dy; break;
            case IDC_MARK_COUNT: x += left; w += dx-left; y += split; break;
            case IDC_MARK_ON: case IDC_MARK_OFF: case IDC_MARK_MORE: case IDC_MARK_CLEAR:
                x += dx; y += split; break;
            case IDC_SEPARATOR: w += dx; y += dy; break;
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
    std::string cap, mode;
    bool option{};
    std::wstring caption, explanation;
};

struct ManagerDialog {
    Model& model;
    std::map<Check, updates::Result> results;
    std::shared_ptr<UpdateJob> job;
    std::vector<std::string> native_plugins;
    Layout layout;
    std::vector<Leaf> leaves;
    bool filling{};
    std::set<std::string> marks;
    std::string mark_owner, anchor;
    bool all_problems{};
    int previous_filter{};
    std::wstring previous_search;
    std::string previous_top,previous_focus;
    bool restoring_view{};
    std::map<HTREEITEM,std::string> tree_keys;
    std::set<HTREEITEM> problems;
    std::set<std::string> collapsed;
    HFONT bold{}, small{};
    int filter{}, source{};
    HWND tips{};
    std::vector<std::wstring> names;
    ~ManagerDialog() { if (bold) DeleteObject(bold); if (small) DeleteObject(small); }
};

struct ReportDialog {
    Layout layout;
    bool german, changes;
    const std::wstring& text;
};

INT_PTR CALLBACK report_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto data = reinterpret_cast<ReportDialog*>(GetWindowLongPtrW(window, DWLP_USER));
    if (message == WM_INITDIALOG) {
        data = reinterpret_cast<ReportDialog*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        data->layout.capture(window);
        SetWindowTextW(window, data->changes ?
            (data->german ? L"Änderungen prüfen" : L"Review changes") :
            (data->german ? L"Letzter Startbericht" : L"Last launch report"));
        SetDlgItemTextW(window, IDOK, data->german ? L"Schließen" : L"Close");
        ShowWindow(GetDlgItem(window, IDCANCEL), SW_HIDE);
        SetDlgItemTextW(window, IDC_REPORT_BODY, data->text.empty() ?
            (data->german ? L"Noch kein Startbericht vorhanden." : L"No launch report yet.") : data->text.c_str());
        SetFocus(GetDlgItem(window, IDC_REPORT_BODY));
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
    // Repeated selection notifications must not reset a scrolled description.
    const auto item=GetDlgItem(window,id);
    if (!item) return;
    if (id==IDC_FEATURE_DETAILS || id==IDC_MOD_DETAILS) {
        std::wstring old(GetWindowTextLengthW(item)+1,L'\0');
        old.resize(GetWindowTextW(item,old.data(),static_cast<int>(old.size())));
        if (old==text) return;
    }
    SetWindowTextW(item,text);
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

void fill(HWND, ManagerDialog&, int, std::string keep = {});
void refresh_footer(HWND, ManagerDialog&);
#include "manager_list.hpp"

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

void details(HWND window, ManagerDialog& dialog) {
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
        text+=model.t(L"\r\nProvides the launcher, mod settings and multiplayer checks.",L"\r\nStellt den Launcher, die Mod-Einstellungen und den Mehrspielerabgleich bereit.");
    } else {
        text = model.t(L"No matching mods.", L"Keine passenden Mods.");
    }
    const auto key = check_key(package);
    if (row) {
        if (const auto result = dialog.results.find(key); result != dialog.results.end())
            text += L"\r\n" + result->second.text;
    }
    label(window, IDC_MOD_DETAILS, text.c_str());
    EnableWindow(GetDlgItem(window, IDC_MARK_MENU),row && editable(model,*row) && !row->package.fixes.empty());
    refresh_footer(window, dialog);
    EnableWindow(GetDlgItem(window, IDOK), model.ready());
    label(window, IDC_NOTICE, dialog.job ? model.t(L"Checking for updates...", L"Suche nach Updates ...") :
        !model.message.empty() ? model.t(L"Select RONModBase for details.", L"Wähle RONModBase für weitere Hinweise.") :
        !model.ready() ? model.t(L"Resolve the highlighted choices before playing.", L"Kläre die markierten Punkte vor dem Spielen.") :
        model.t(L"Ready to play. Changes apply to the next start.", L"Spielbereit. Änderungen gelten beim nächsten Start."));

}

void fill(HWND window, ManagerDialog& dialog, int index, std::string keep) {
    const auto& model = dialog.model;
    const auto list = GetDlgItem(window, IDC_MOD_LIST);
    const auto needle = query(window, IDC_MOD_SEARCH);
    const auto filter = dialog.filter;
    const auto source = dialog.source;
    const auto top = SendMessageW(list, LB_GETTOPINDEX, 0, 0);
    const auto previous = SendMessageW(list, LB_GETCURSEL, 0, 0);
    const auto same = selected(window) == index;
    const Redraw redraw(list);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    int target = -1;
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
    }
    if (target < 0) target = (std::max)(0, (std::min)(static_cast<int>(previous),
        static_cast<int>(SendMessageW(list, LB_GETCOUNT, 0, 0))-1));
    SendMessageW(list, LB_SETCURSEL, target, 0);
    if (same && previous >= 0) SendMessageW(list, LB_SETTOPINDEX, (std::max)(0, static_cast<int>(top+target-previous)), 0);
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
    dialog.filter = dialog.source = 0;
    SendDlgItemMessageW(window, IDC_FEATURE_STATUS, CB_SETCURSEL, target.values ? 6 : 0, 0);
    label(window, IDC_MOD_SEARCH, L"");
    label(window, IDC_FEATURE_SEARCH, L"");
    fill(window, dialog, target.index, target.id);
    SetFocus(GetDlgItem(window, target.id.empty() ? IDC_MOD_LIST : IDC_FEATURE_TREE));
}

void edit_values(HWND window, ManagerDialog& dialog, const Row& row) {
    auto& model = dialog.model;
    auto* draft=model.edit_values();
    if (&row == &model.base) {
        mod_settings::edit_configured_native_settings(window, model.profile, dialog.native_plugins, model.german, draft);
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
                throw std::runtime_error("Cannot add mod settings to the menu");
        RECT button{};
        GetWindowRect(GetDlgItem(window, IDC_FEATURE_SEARCH), &button);
        const auto choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, button.left, button.bottom, 0, window, nullptr);
        if (choice <= 0 || static_cast<std::size_t>(choice) > manifests.size()) return;
        std::advance(manifest, choice - 1);
    }
    mod_settings::edit_managed_native_settings(window, model.profile, manifest->second, manifest->first, model.german, draft, row.name);
}

#include "manager_actions.hpp"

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
    label(window, IDC_MOD_TITLE, model.t(L"My mods", L"Meine Mods"));
    label(window, IDC_PROFILE_LABEL, model.t(L"Profile", L"Profil"));
    label(window, IDC_PROFILES, model.t(L"Profiles ▾", L"Profile ▾"));
    label(window,IDC_ADD_MOD,L"+");
    label(window,IDC_REFRESH_MODS,L"↻");
    label(window, IDC_OPTIONS, model.t(L"Options ▾", L"Optionen ▾"));
    label(window, IDC_APPLY, model.t(L"Apply", L"Übernehmen"));
    label(window, IDC_DISCARD, model.t(L"Discard", L"Verwerfen"));
    label(window,IDC_UNDO,L"↶");
    label(window,IDC_PLAY_MENU,L"▾");
    for (const int id : {IDC_MOD_SEARCH, IDC_FEATURE_SEARCH}) {
        SendDlgItemMessageW(window, id, EM_SETLIMITTEXT, 256, 0);
        const auto cue = id==IDC_MOD_SEARCH ? model.t(L"Find mods…", L"Mods suchen…") :
            model.t(L"Find settings…", L"Einstellungen suchen…");
        SendDlgItemMessageW(window, id, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cue));
    }
    list_translate(window, model);
    label(window, IDOK, model.t(L"&Play", L"&Spielen"));
    InvalidateRect(window,nullptr,TRUE);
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
            init_style(window,*data);
            profile_choices(window,*data);
            translate_manager(window, model);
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
        if (message == WM_DRAWITEM)
            return paint_manager(*reinterpret_cast<DRAWITEMSTRUCT*>(lparam),*data);
        if (message == WM_CTLCOLORDLG || message == WM_CTLCOLORSTATIC) {
            auto dc=reinterpret_cast<HDC>(wparam);
            SetBkColor(dc,RGB(255,255,255));
            SetTextColor(dc,RGB(24,51,75));
            return reinterpret_cast<INT_PTR>(GetStockObject(WHITE_BRUSH));
        }
        if (message==WM_NOTIFY && reinterpret_cast<NMHDR*>(lparam)->code==TTN_GETDISPINFOW) {
            auto* tip=reinterpret_cast<NMTTDISPINFOW*>(lparam);
            const auto id=GetDlgCtrlID(reinterpret_cast<HWND>(tip->hdr.idFrom));
            const auto text=id==IDC_ADD_MOD?model.t(L"Add mods",L"Mods hinzufügen"):
                id==IDC_REFRESH_MODS?model.t(L"Refresh list (F5)",L"Liste aktualisieren (F5)"):
                id==IDC_MARK_CLEAR?model.t(L"Clear selection",L"Auswahl aufheben"):
                id==IDC_PLAY_MENU?model.t(L"More launch options",L"Weitere Startoptionen"):
                model.t(L"Undo last change (Ctrl+Z)",L"Letzte Änderung zurück (Strg+Z)");
            tip->lpszText=const_cast<wchar_t*>(text);
            return TRUE;
        }
        if (message==WM_CONTEXTMENU && reinterpret_cast<HWND>(wparam)==GetDlgItem(window,IDC_FEATURE_TREE)) {
            if (IsWindowEnabled(GetDlgItem(window,IDC_MARK_MENU))) list_command(window,*data,IDC_MARK_MENU);
            return TRUE;
        }
        if (message == WM_NOTIFY && wparam == IDC_FEATURE_TREE && !data->filling)
            return list_notify(window,*data,*reinterpret_cast<const NMHDR*>(lparam));
        if (message == WM_CLOSE) {
            if (settle(window,model)) EndDialog(window, static_cast<INT_PTR>(Action::cancel));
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
        if (list_command(window,*data,command)) return TRUE;
        switch (command) {
        case IDC_OPTIONS: case IDC_PLAY_MENU: case IDC_ADD_MOD:
            tools_menu(window,*data,command);
            return TRUE;
        case IDC_PROFILE: case IDC_PROFILES:
            if (command==IDC_PROFILE && HIWORD(wparam)!=CBN_SELCHANGE) return TRUE;
            leave_issues(window,*data);
            profile_action(window,*data,command);
            profile_choices(window,*data);
            fill(window,*data,index);
            return TRUE;
        case IDC_APPLY: case IDC_UNDO: case IDC_DISCARD:
            leave_issues(window,*data);
            if (command==IDC_APPLY) model.apply(window);
            else if (command==IDC_UNDO) model.undo();
            else model.discard();
            profile_choices(window,*data);
            fill(window,*data,index);
            return TRUE;
        case IDC_RESOLVE:
            resolve_issue(window,*data);
            return TRUE;
        case IDC_LANG_AUTO: case IDC_LANG_EN: case IDC_LANG_DE: {
            const auto prior=model.language;
            const auto language=command==IDC_LANG_AUTO?Model::Language::automatic:
                command==IDC_LANG_EN?Model::Language::english:Model::Language::deutsch;
            if (prior==language) return TRUE;
            model.set_language(language);
            try { model.save(); }
            catch (...) { model.set_language(prior); throw; }
            model.validate();
            data->results.clear();
            translate_manager(window, model);
            fill(window, *data, index);
            return TRUE;
        }
        case IDC_MOD_SEARCH:
            if (HIWORD(wparam)==EN_CHANGE) {
                leave_issues(window,*data);
                fill(window,*data,index);
            }
            return TRUE;
        case IDC_FEATURE_SEARCH:
        case IDC_FEATURE_STATUS:
            if (!data->restoring_view && HIWORD(wparam)==(command==IDC_FEATURE_SEARCH?EN_CHANGE:CBN_SELCHANGE)) {
                if (data->all_problems && command==IDC_FEATURE_SEARCH)
                    SendDlgItemMessageW(window,IDC_FEATURE_STATUS,CB_SETCURSEL,0,0);
                data->all_problems=false;
                fill_tree(window,*data);
            }
            return TRUE;
        case IDC_MOD_LIST:
            if (HIWORD(wparam)==LBN_DBLCLK && index>0 && row && (row->selected || row->can_enable())) {
                leave_issues(window,*data);
                model.toggle(index-1,window,row->selected);
                fill(window,*data,index);
            } else if (HIWORD(wparam) == LBN_SELCHANGE) {
                leave_issues(window,*data);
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
                list_space(window,*data);
            } else if (model.ready() && (!model.dirty() || model.apply(window)) && model.ready())
                EndDialog(window, static_cast<INT_PTR>(Action::play));
            return TRUE;
        case IDC_BASE_ONLY:
            if (settle(window,model)) EndDialog(window, static_cast<INT_PTR>(Action::base_only));
            return TRUE;
        case IDCANCEL:
            if (settle(window,model)) EndDialog(window, static_cast<INT_PTR>(Action::cancel));
            return TRUE;
        case IDC_ENABLE_MOD:
            if (index > 0) model.toggle(index - 1, window, false);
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
        case IDC_CHANGES:
        case IDC_REPORT: {
            const auto text = command==IDC_CHANGES ? model.changes() : model.last_report();
            ReportDialog report{{}, model.german, command==IDC_CHANGES, text};
            if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_REPORT), window,
                    report_proc, reinterpret_cast<LPARAM>(&report)) == -1)
                throw std::runtime_error("Cannot open the launch report");
            return TRUE;
        }
        case IDC_FEATURE_TOGGLE:
        case IDC_FEATURE_RESET:
        case IDC_EDIT_MOD_SETTINGS: {
            if (!row) return TRUE;
            const auto leaf = selection(window, *data);
            if (command==IDC_FEATURE_TOGGLE && leaf && !leaf->cap.empty()) {
                const auto option=*leaf;
                if (option.option && model.select_variant(window,*row,option.cap,option.mode)) {
                    if (!decisions(model)) leave_issues(window,*data);
                    fill(window,*data,index);
                }
                return TRUE;
            }
            if (!editable(model,*row)) return TRUE;
            const auto id = leaf ? leaf->id : std::string{};
            if (command == IDC_FEATURE_RESET) model.confirm_edit(window, *row, {}, true);
            else if (command == IDC_EDIT_MOD_SETTINGS || (leaf && id.empty())) {
                edit_values(window, *data, *row);
                model.finish_values();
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
            model.choose_large_address_aware(!model.large_address_aware);
            fill(window,*data,index);
            return TRUE;
        }
        case IDC_QUICK_START: {
            const bool previous = model.quick;
            model.quick = !model.quick;
            try { model.save(); }
            catch (...) {
                model.quick = previous;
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
        model.log.write("Manager event " + std::to_string(message) + "/" + std::to_string(LOWORD(wparam)) +
            " failed: " + error.what());
        const auto text = wide(error.what());
        if (message==WM_COMMAND) {
            try { profile_choices(window,*data); fill(window,*data,selected(window)); } catch (...) {}
        }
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

bool confirm_trust(HWND owner,const Row& row,bool german) {
    Prompt p{german,{},&row};
    return DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_TRUST),owner,prompt_proc,
        reinterpret_cast<LPARAM>(&p))==IDOK;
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
