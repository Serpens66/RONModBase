#include "manager_ui.hpp"

#include "manager_resource.h"
#include "updates.hpp"
#include "mods/mod_settings_dialog.hpp"

#include <shellapi.h>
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

struct ManagerDialog {
    Model& model;
    std::map<Check, updates::Result> results;
    std::shared_ptr<UpdateJob> job;
    std::vector<std::string> native_plugins;
};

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
    return static_cast<int>(SendDlgItemMessageW(window, IDC_MOD_LIST, LB_GETCURSEL, 0, 0));
}

const Row* row_at(const Model& model, int index) {
    return index > 0 && static_cast<std::size_t>(index) <= model.rows.size() ? &model.rows[index - 1] : nullptr;
}

std::wstring source_label(const Model& model, const Row& row) {
    if (row.source.starts_with("workshop:")) {
        const auto item = row.source.substr(9);
        return item.empty() ? L"Steam Workshop" : L"Steam Workshop #" + wide(item);
    }
    return model.t(L"Local ZIP", L"Lokales ZIP");
}

Check check_key(const Row* row) {
    if (!row) return {std::string(base_repo), RONMODBASE_RELEASE_VERSION};
    if (row->package.local && !row->package.github.empty())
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
    const auto row = row_at(model, selected(window));
    const auto key = check_key(row);
    std::wstring text;
    if (row) {
        text = row->name + L"    " + wide(row->package.version) + L"\r\n" + source_label(model, *row);
        if (!row->problem.empty()) text += L"\r\n" + row->problem;
        for (const auto& [id, feature] : row->features)
            if (!feature.reason.empty() && row->problem.find(feature.reason) == std::wstring::npos)
                text += L"\r\n" + feature_name(model, id) + L" — " + feature.reason;
        if (!row->package.item_id.empty())
            text += model.t(L"\r\nSteam downloads Workshop updates.", L"\r\nSteam lädt Workshop-Updates herunter.");
    } else {
        text = L"RONModBase " + wide(RONMODBASE_RELEASE_VERSION);
        if (!model.message.empty()) text += L"\r\n" + model.message + L"\r\n" + model.log_path.wstring();
        for (const auto& [capability, mode] : model.modes)
            if (mode.providers.size() > 1)
                text += L"\r\n" + capability_name(model, capability) + L" — " +
                    (mode.selected.empty() ? model.t(L"choose a mode", L"Modus auswählen") : mode_name(mode.selected));
    }
    if (const auto result = dialog.results.find(key); result != dialog.results.end())
        text += L"\r\n" + result->second.text;
    SetDlgItemTextW(window, IDC_MOD_DETAILS, text.c_str());
    const bool confirm = row && row->selected && row->can_enable() &&
        (!row->approved || model.choices.at(row->package.id).digest != row->package.digest);
    label(window, IDC_ENABLE_MOD, confirm ? model.t(L"Confirm version", L"Version bestätigen") :
        model.t(L"Enable", L"Aktivieren"));
    EnableWindow(GetDlgItem(window, IDC_ENABLE_MOD),
        row && row->can_enable() && (!row->selected || confirm));
    EnableWindow(GetDlgItem(window, IDC_DISABLE_MOD), row && row->selected);
    EnableWindow(GetDlgItem(window, IDC_EDIT_MOD_SETTINGS),
        row ? row->can_enable() && (!row->features.empty() || !row->package.native_settings.empty())
            : !dialog.native_plugins.empty());
    const auto competing = std::ranges::any_of(model.modes, [](const auto& entry) {
        return entry.second.providers.size() > 1;
    });
    EnableWindow(GetDlgItem(window, IDC_CHOOSE_MODE), competing);
    EnableWindow(GetDlgItem(window, IDC_CHECK_UPDATE), !dialog.job && !key.first.empty());
    EnableWindow(GetDlgItem(window, IDC_CHECK_ALL), !dialog.job);
    EnableWindow(GetDlgItem(window, IDC_OPEN_RELEASE), !page(dialog, row).empty());
    EnableWindow(GetDlgItem(window, IDOK), model.ready());
    label(window, IDC_NOTICE, dialog.job ? model.t(L"Checking for updates...", L"Suche nach Updates ...") :
        !model.message.empty() ? model.t(L"Last start failed. Select RONModBase for details.", L"Start fehlgeschlagen. Wähle RONModBase für Details.") :
        !model.ready() ? model.t(L"Resolve the highlighted mod issues before playing.", L"Klär vor dem Spielen die markierten Mod-Probleme.") :
        model.t(L"Manage optional patch mods and start the game.", L"Verwalte optionale Patch-Mods und starte das Spiel."));
}

void fill(HWND window, const ManagerDialog& dialog, int index) {
    const auto& model = dialog.model;
    SendDlgItemMessageW(window, IDC_MOD_LIST, LB_RESETCONTENT, 0, 0);
    const auto base = L"RONModBase " + wide(RONMODBASE_RELEASE_VERSION);
    SendDlgItemMessageW(window, IDC_MOD_LIST, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(base.c_str()));
    for (const auto& row : model.rows) {
        std::wstring status;
        if (!row.problem.empty()) status = L"!";
        else if (row.selected && std::ranges::any_of(row.features, [](const auto& entry) {
            return !entry.second.reason.empty();
        })) status = model.t(L"Partial", L"Teilweise");
        else if (row.selected) status = model.t(L"On", L"An");
        else status = model.t(L"Off", L"Aus");
        auto text = L"[" + status + L"] " + row.name + L"   " + wide(row.package.version) +
            L"   " + source_label(model, row);
        SendDlgItemMessageW(window, IDC_MOD_LIST, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
    }
    const auto row = std::clamp(index, 0, static_cast<int>(model.rows.size()));
    SendDlgItemMessageW(window, IDC_MOD_LIST, LB_SETCURSEL, row, 0);
    details(window, dialog);
}

void edit_settings(HWND window, ManagerDialog& dialog, const Row* row) {
    auto& model = dialog.model;
    if (!row) {
        mod_settings::edit_configured_native_settings(window, model.profile, dialog.native_plugins, model.german);
        return;
    }
    if (!row->can_enable()) return;
    const auto& manifests = row->package.native_settings;
    if (row->features.empty() && manifests.size() == 1) {
        const auto& [plugin, file] = *manifests.begin();
        mod_settings::edit_managed_native_settings(window, model.profile, file, plugin, model.german);
        return;
    }
    if (!manifests.empty()) {
        const auto menu = CreatePopupMenu();
        if (!menu) throw std::runtime_error("Cannot open mod settings menu");
        struct MenuOwner {
            HMENU handle;
            ~MenuOwner() { DestroyMenu(handle); }
        } owner{menu};
        if (!row->features.empty() && !AppendMenuW(menu, MF_STRING, 1, model.t(L"Startup switches", L"Startschalter")))
            throw std::runtime_error("Cannot add startup switches to the settings menu");
        UINT_PTR command = 2;
        for (const auto& [plugin, file] : manifests) {
            const auto title = manifests.size() == 1
                ? std::wstring(model.t(L"Startup values", L"Startwerte"))
                : std::wstring(model.t(L"Startup values for ", L"Startwerte für ")) + wide(plugin);
            if (!AppendMenuW(menu, MF_STRING, command++, title.c_str()))
                throw std::runtime_error("Cannot add startup values to the settings menu");
        }
        RECT button{};
        GetWindowRect(GetDlgItem(window, IDC_EDIT_MOD_SETTINGS), &button);
        const auto choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, button.left, button.bottom, 0, window, nullptr);
        if (!choice) return;
        if (choice >= 2 && static_cast<std::size_t>(choice - 2) < manifests.size()) {
            const auto& [plugin, file] = *std::next(manifests.begin(), choice - 2);
            mod_settings::edit_managed_native_settings(window, model.profile, file, plugin, model.german);
            return;
        }
    }
    if (row->features.empty()) return;
    std::vector<mod_settings::StartupSwitch> switches;
    switches.reserve(row->features.size());
    for (const auto& [id, feature] : row->features)
        switches.push_back({id, feature_name(model, id), feature.reason,
                            row->package.fixes.at(id), feature.requested, feature.inherited});
    if (const auto edited = mod_settings::edit_startup_switches(window, row->name, switches, model.german))
        model.edit_features(*row, edited->changes, edited->reset);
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
            auto text = mode_name(mode) + L" (";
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
        model.choose_mode(capability, mode);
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
        auto key = check_key(row_at(dialog.model, selected(window)));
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
            label(window, IDOK, model.t(L"Play", L"Spielen"));
            label(window, IDCANCEL, model.t(L"Close", L"Schließen"));
            const bool legacy = std::ranges::any_of(model.config.plugins, [](const auto& entry) { return entry.second; });
            label(window, IDC_BASE_ONLY, legacy ? model.t(L"Play once without listed mods", L"Einmal ohne gelistete Mods spielen") :
                model.t(L"Play once without patch mods", L"Einmal ohne Patch-Mods spielen"));
            label(window, IDC_LARGE_ADDRESS_AWARE, model.t(L"Larger address space (LAA)", L"Größerer Adressraum (LAA)"));
            label(window, IDC_QUICK_START, model.t(L"Play directly next time", L"Künftig direkt spielen"));
            label(window, IDC_DISABLE_MOD, model.t(L"Disable", L"Deaktivieren"));
            label(window, IDC_EDIT_MOD_SETTINGS, model.t(L"Mod settings", L"Mod-Einstellungen"));
            label(window, IDC_CHOOSE_MODE, model.t(L"Choose patch mode", L"Patch-Modus wählen"));
            label(window, IDC_REFRESH_MODS, model.t(L"Refresh list", L"Liste aktualisieren"));
            label(window, IDC_MOD_FOLDER, model.t(L"Open patch mods folder", L"Patch-Mods-Ordner öffnen"));
            label(window, IDC_SETTINGS_FOLDER, model.t(L"Open settings folder", L"Einstellungsordner öffnen"));
            label(window, IDC_DOWNLOAD_FIXES, model.t(L"Download RoNFixes", L"RoNFixes herunterladen"));
            label(window, IDC_CHECK_UPDATE, model.t(L"Check selected for update", L"Auswahl auf Update prüfen"));
            label(window, IDC_CHECK_ALL, model.t(L"Check all for updates", L"Alle auf Updates prüfen"));
            label(window, IDC_OPEN_RELEASE, model.t(L"Open download page", L"Downloadseite öffnen"));
            label(window, IDC_OPEN_LOG, model.t(L"Open log", L"Log öffnen"));
            CheckDlgButton(window, IDC_QUICK_START, model.quick ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(window, IDC_LARGE_ADDRESS_AWARE, model.large_address_aware ? BST_CHECKED : BST_UNCHECKED);
            const auto issue = std::ranges::find_if(model.rows, [](const Row& row) {
                return row.selected && !row.problem.empty();
            });
            fill(window, *data, issue == model.rows.end() || !model.message.empty() ? 0 :
                static_cast<int>(issue - model.rows.begin() + 1));
            SetFocus(GetDlgItem(window, model.ready() ? IDOK : IDC_MOD_LIST));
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
        switch (LOWORD(wparam)) {
        case IDC_MOD_LIST:
            if (HIWORD(wparam) == LBN_SELCHANGE) details(window, *data);
            return TRUE;
        case IDOK:
            if (model.ready()) EndDialog(window, static_cast<INT_PTR>(Action::play));
            return TRUE;
        case IDC_BASE_ONLY:
            EndDialog(window, static_cast<INT_PTR>(Action::base_only));
            return TRUE;
        case IDCANCEL:
            EndDialog(window, static_cast<INT_PTR>(Action::cancel));
            return TRUE;
        case IDC_ENABLE_MOD:
        case IDC_DISABLE_MOD:
            if (index > 0) model.toggle(index - 1, window, LOWORD(wparam) == IDC_DISABLE_MOD);
            fill(window, *data, index);
            return TRUE;
        case IDC_REFRESH_MODS:
            model.scan();
            data->native_plugins = mod_settings::configured_native_plugins(model.profile, model.config);
            fill(window, *data, 0);
            return TRUE;
        case IDC_EDIT_MOD_SETTINGS:
            edit_settings(window, *data, row_at(model, index));
            fill(window, *data, index);
            return TRUE;
        case IDC_CHOOSE_MODE:
            choose_mode(window, model);
            fill(window, *data, index);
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
                page(*data, row_at(model, index));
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

Action show_manager(Model& model) {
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
