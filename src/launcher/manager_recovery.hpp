// Included from manager.cpp. The manager lock covers the whole child lifetime.
namespace {
bool one_shot{};
fs::path pending_file(const Model& m) { return game_folder(m)/L"session.pending"; }
fs::path recovery_file(const Model& m) { return game_folder(m)/L"last-clean.bak"; }

bool needs_recovery(const Model& m) {
    return fs::is_regular_file(pending_file(m));
}

// Limit diagnostics to the beginning of the failed session, not an earlier launch.
std::wstring progress_hint(const Model& m) {
    std::ifstream marker(pending_file(m),std::ios::binary);
    std::streamoff offset{};
    if (!(marker>>offset) || offset<0) return {};
    std::ifstream input(m.log_path,std::ios::binary);
    if (!input.seekg(offset)) return {};
    std::string bytes(1024*1024,'\0');
    input.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
    bytes.resize(static_cast<std::size_t>(input.gcount()));
    std::istringstream lines(bytes);
    std::string line,last;
    bool released=false;
    while (std::getline(lines,line)) {
        if (line.starts_with("APPLICATION_RELEASED")) { released=true; break; }
        if (line.starts_with("Plugin loading: ") || line.starts_with("Plugin prepared: ") || line.starts_with("Plugin active: ") ||
            line.starts_with("Plugin startup settings accepted: ")) last=line;
    }
    std::wstring hint;
    if (released) hint=m.t(L"The host released the game.\r\n",L"Der Host hat das Spiel freigegeben.\r\n");
    if (!last.empty()) {
        try { hint+=m.t(L"Last recorded step (not a diagnosis): ",L"Letzter protokollierter Schritt (kein Fehlernachweis): ")+
                  wide(last.substr(0,200))+L"\r\n"; }
        catch (const std::exception&) {} // An incomplete UTF-8 log must not prevent recovery.
    }
    return hint;
}

Action offer_recovery(Model& m,std::wstring_view failure) {
    const auto hint=progress_hint(m);
    m.message=std::wstring(failure)+L"\r\n"+hint;
    const bool backup=fs::is_regular_file(recovery_file(m));
    std::wstring prompt=m.t(L"The previous session did not finish normally. Quick start is paused.\r\n",
                            L"Die letzte Sitzung endete nicht regulär. Der Schnellstart pausiert.\r\n");
    prompt+=hint+L"\r\n";
    if (failure.empty()) {
        prompt+=m.t(L"Yes: play once without patch mods and additional scripts.\r\n",
                    L"Ja: Einmal ohne Patch-Mods und Zusatzskripte spielen.\r\n");
        prompt+=backup ? m.t(L"No: preview the last successful selection.\r\nCancel: open the manager.",
                              L"Nein: Letzte erfolgreiche Auswahl prüfen.\r\nAbbrechen: Manager öffnen.")
                       : m.t(L"No: open the manager.",L"Nein: Manager öffnen.");
        const int reply=MessageBoxW(nullptr,prompt.c_str(),L"RONModBase",
            MB_ICONWARNING|(backup ? MB_YESNOCANCEL : MB_YESNO)|MB_DEFBUTTON1);
        if (reply==IDYES) return Action::base_only;
        if (reply!=IDNO || !backup) return Action::manage;
    } else {
        // A refused bootstrap already returns to the manager. Avoid an automatic retry loop.
        if (!backup) return Action::manage;
        prompt+=std::wstring(failure)+m.t(L"\r\nPreview the last successful selection?",
                                          L"\r\nLetzte erfolgreiche Auswahl prüfen?");
        if (MessageBoxW(nullptr,prompt.c_str(),L"RONModBase",MB_ICONWARNING|MB_YESNO)!=IDYES)
            return Action::manage;
    }
    try {
        if (m.restore_recovery(nullptr,recovery_file(m)))
            m.message=m.t(L"Recovery preview. Apply or discard changes.",
                          L"Wiederherstellung in der Vorschau. Änderungen übernehmen oder verwerfen.");
    } catch (const std::exception& e) { m.message=wide(e.what()); }
    return Action::manage;
}
}

bool recovery_launch() noexcept { return one_shot; }

void begin_monitored_launch() {
    if (!playing || one_shot) return;
    std::error_code error;
    const auto size=fs::file_size(playing->log_path,error);
    std::string marker=error ? "-1\r\n" : std::to_string(size)+"\r\n";
#ifdef RONMODBASE_LOAD_PROBE
    if (xml_load_test::pilot_enabled()) {
        auto& monitor=xml_load_test::launch_monitor;
        if (fs::exists(pending_file(*playing))) throw std::runtime_error("Previous XML launch still pending");
        const auto line=monitor.begin(fs::canonical(playing->installation).wstring(),playing->recovery_snapshot());
        marker+=line+"\r\n";
        monitor.marker=marker;
        atomic_preferences(pending_file(*playing),marker);
        playing->log.write(line);
        return;
    }
#endif
    atomic_preferences(pending_file(*playing),marker);
}

void finish_monitored_launch(DWORD exit_code,bool confirmed) {
    if (!playing || one_shot || !confirmed || (exit_code!=0 && exit_code!=8008)) return;
#ifdef RONMODBASE_LOAD_PROBE
    const auto& monitor=xml_load_test::launch_monitor;
    if (monitor.enabled()) {
        const auto action=xml_load_test::completion(monitor.result,exit_code,confirmed);
        if (action==xml_load_test::Completion::pending) return;
        const auto path=pending_file(*playing);
        if (fs::file_size(path)!=monitor.marker.size()) throw std::runtime_error("XML marker size changed");
        const auto contents=read_file(path);
        if (std::string(contents.begin(),contents.end())!=monitor.marker)
            throw std::runtime_error("XML launch marker changed");
        if (action==xml_load_test::Completion::promote)
            atomic_preferences(recovery_file(*playing),monitor.profile);
        fs::remove(path);
        return;
    }
#endif
    // A one-shot launch must never overwrite the profile being repaired.
    atomic_preferences(recovery_file(*playing),playing->recovery_snapshot());
    fs::remove(pending_file(*playing));
}
