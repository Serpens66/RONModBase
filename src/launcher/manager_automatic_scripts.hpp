struct AutomaticScriptsDialog {
    const Model& model;
    automatic_scripts::Order order;
};

void display_automatic_scripts(HWND window, const AutomaticScriptsDialog& dialog, int selected) {
    SendDlgItemMessageW(window, IDC_BHS_ORDER, LB_RESETCONTENT, 0, 0);
    for (const auto& entry : dialog.order) {
        std::wstring label;
        if (entry.path.empty()) {
            label = dialog.model.t(L"Game or scenario script", L"Spiel- oder Szenarioskript");
        } else {
            label = std::filesystem::path(wide(entry.path)).filename().wstring();
            if (!entry.enabled) label += dialog.model.t(L" (disabled)", L" (deaktiviert)");
        }
        SendDlgItemMessageW(window, IDC_BHS_ORDER, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    SendDlgItemMessageW(window, IDC_BHS_ORDER, LB_SETCURSEL, selected, 0);
}

void select_automatic_script(HWND window, const AutomaticScriptsDialog& dialog, int selected) {
    const bool valid = selected >= 0 && static_cast<std::size_t>(selected) < dialog.order.size();
    const auto* entry = valid ? &dialog.order[static_cast<std::size_t>(selected)] : nullptr;
    const bool file = entry && !entry->path.empty();
    SetDlgItemTextW(window, IDC_BHS_PATH, file ? wide(entry->path).c_str() : L"");
    CheckDlgButton(window, IDC_BHS_ENABLED, file && entry->enabled ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(window, IDC_BHS_PAUSED, file && entry->run_while_paused ? BST_CHECKED : BST_UNCHECKED);
    EnableWindow(GetDlgItem(window, IDC_BHS_REMOVE), file);
    EnableWindow(GetDlgItem(window, IDC_BHS_ENABLED), file);
    EnableWindow(GetDlgItem(window, IDC_BHS_PAUSED), file);
    EnableWindow(GetDlgItem(window, IDC_BHS_UP), valid && selected > 0);
    EnableWindow(GetDlgItem(window, IDC_BHS_DOWN), valid && static_cast<std::size_t>(selected + 1) < dialog.order.size());
}

int choose_automatic_script(HWND window, AutomaticScriptsDialog& dialog, int selected) {
    std::wstring file(32768, L'\0');
    OPENFILENAMEW picker{};
    picker.lStructSize = sizeof(picker);
    picker.hwndOwner = window;
    picker.lpstrFilter = L"BHS (*.bhs)\0*.bhs\0";
    picker.lpstrTitle = dialog.model.t(L"Add a BHS script", L"BHS-Skript hinzufügen");
    picker.lpstrFile = file.data();
    picker.nMaxFile = static_cast<DWORD>(file.size());
    picker.lpstrDefExt = L"bhs";
    picker.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&picker)) {
        if (CommDlgExtendedError())
            throw std::runtime_error("Could not open the file picker");
        return selected;
    }
    file.resize(std::wcslen(file.c_str()));
    file = std::filesystem::path(file).lexically_normal().wstring();
    for (std::size_t i = 0; i < dialog.order.size(); ++i) {
        const auto& entry = dialog.order[i];
        if (!entry.path.empty() && CompareStringOrdinal(file.c_str(), -1, wide(entry.path).c_str(), -1, TRUE) == CSTR_EQUAL)
            return static_cast<int>(i);
    }
    automatic_scripts::add(dialog.order, {utf8(file), true, false});
    return static_cast<int>(dialog.order.size() - 1);
}

INT_PTR CALLBACK automatic_scripts_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* dialog = reinterpret_cast<AutomaticScriptsDialog*>(GetWindowLongPtrW(window, DWLP_USER));
    if (message == WM_INITDIALOG) {
        dialog = reinterpret_cast<AutomaticScriptsDialog*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, reinterpret_cast<LONG_PTR>(dialog));
    }
    if (!dialog) return FALSE;
    const auto& model = dialog->model;
    try {
        if (message == WM_INITDIALOG) {
            SetWindowTextW(window, model.t(L"Always-active scripts", L"Dauerhaft aktive Skripte"));
            SetDlgItemTextW(window, IDC_BHS_ADD, model.t(L"Add…", L"Hinzufügen…"));
            SetDlgItemTextW(window, IDC_BHS_REMOVE, model.t(L"Remove", L"Entfernen"));
            SetDlgItemTextW(window, IDC_BHS_UP, model.t(L"Move up", L"Nach oben"));
            SetDlgItemTextW(window, IDC_BHS_DOWN, model.t(L"Move down", L"Nach unten"));
            SetDlgItemTextW(window, IDC_BHS_ENABLED, model.t(L"Enabled", L"Aktiviert"));
            SetDlgItemTextW(window, IDC_BHS_PAUSED, model.t(L"Run during pause", L"Während Pause ausführen"));
            SetDlgItemTextW(window, IDCANCEL, model.t(L"Cancel", L"Abbrechen"));
            display_automatic_scripts(window, *dialog, 0);
            select_automatic_script(window, *dialog, 0);
            return TRUE;
        }
        if (message == WM_CLOSE) {
            EndDialog(window, IDCANCEL);
            return TRUE;
        }
        if (message != WM_COMMAND) return FALSE;
        const auto command = LOWORD(wparam);
        if (command == IDOK || command == IDCANCEL) {
            EndDialog(window, command);
            return TRUE;
        }
        int selected = static_cast<int>(SendDlgItemMessageW(window, IDC_BHS_ORDER, LB_GETCURSEL, 0, 0));
        if (command == IDC_BHS_ORDER && HIWORD(wparam) == LBN_SELCHANGE) {
            select_automatic_script(window, *dialog, selected);
            return TRUE;
        }
        if (command == IDC_BHS_ADD) {
            selected = choose_automatic_script(window, *dialog, selected);
        } else {
            auto& order = dialog->order;
            if (selected < 0 || static_cast<std::size_t>(selected) >= order.size()) return FALSE;
            auto& entry = order[static_cast<std::size_t>(selected)];
            if (command == IDC_BHS_UP || command == IDC_BHS_DOWN) {
                const int target = selected + (command == IDC_BHS_UP ? -1 : 1);
                if (target < 0 || static_cast<std::size_t>(target) >= order.size()) return TRUE;
                std::iter_swap(order.begin() + selected, order.begin() + target);
                selected = target;
            } else if (entry.path.empty()) {
                return FALSE;
            } else if (command == IDC_BHS_REMOVE) {
                order.erase(order.begin() + selected);
                if (static_cast<std::size_t>(selected) == order.size()) --selected;
            } else if (command == IDC_BHS_ENABLED) {
                entry.enabled = IsDlgButtonChecked(window, IDC_BHS_ENABLED) == BST_CHECKED;
            } else if (command == IDC_BHS_PAUSED) {
                entry.run_while_paused = IsDlgButtonChecked(window, IDC_BHS_PAUSED) == BST_CHECKED;
            } else {
                return FALSE;
            }
        }
        display_automatic_scripts(window, *dialog, selected);
        select_automatic_script(window, *dialog, selected);
        return TRUE;
    } catch (const std::exception&) {
        MessageBoxW(window, model.t(L"The selected script could not be added or displayed.",
            L"Das Skript konnte nicht hinzugefügt oder angezeigt werden."), L"RONModBase", MB_OK | MB_ICONERROR);
        if (message == WM_INITDIALOG) EndDialog(window, IDCANCEL);
        return TRUE;
    }
}

bool edit_automatic_scripts(HWND window, Model& model) {
    AutomaticScriptsDialog dialog{model, model.bhs_order};
    const auto result = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_AUTOMATIC_SCRIPTS),
        window, automatic_scripts_proc, reinterpret_cast<LPARAM>(&dialog));
    if (result == -1) throw std::runtime_error("Could not open the always-active scripts dialog");
    if (result != IDOK || dialog.order == model.bhs_order) return false;
    model.previous = model.snapshot();
    model.bhs_order = std::move(dialog.order);
    return true;
}
