// Included from manager.cpp. The manager lock covers the whole child lifetime.
namespace {
bool one_shot{}, intervened{}, handoff{};
fs::path pending_file(const Model& m) { return game_folder(m)/L"session.pending"; }
fs::path recovery_file(const Model& m) { return game_folder(m)/L"last-clean.bak"; }
fs::path warning_file(const Model& m) { return game_folder(m)/L"session.recovery"; }

// Never infer ownership from a matching log offset. Keep the installation lock
// across handoffs and check the exact file again before replacement or removal.
struct LaunchRecord {
    fs::path path;
    std::string bytes;

    static LaunchRecord read(const fs::path& path) {
        if (!fs::exists(path)) return {path,{}};
        const auto attributes=GetFileAttributesW(path.c_str());
        if (attributes==INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            !fs::is_regular_file(path) || fs::file_size(path)>4096)
            throw std::runtime_error("Invalid recovery marker");
        const auto bytes=read_file(path);
        if (bytes.empty()) throw std::runtime_error("Empty recovery marker");
        return {path,std::string(bytes.begin(),bytes.end())};
    }
    bool operator==(const LaunchRecord&) const = default;
};
LaunchRecord owned_pending, retained_warning;

std::string review_line(const Model& m) {
    const auto snapshot=m.recovery_snapshot();
    return "REVIEW v=1 profile="+sha256({reinterpret_cast<const std::uint8_t*>(snapshot.data()),snapshot.size()})+"\r\n";
}

bool reviewed(const Model& m) {
    return !retained_warning.bytes.empty() && retained_warning.bytes.contains("\r\nRECOVERY v=1 reason=") &&
           retained_warning.bytes.ends_with("\r\n"+review_line(m));
}

bool needs_recovery(const Model& m) {
    if (handoff && owned_pending==LaunchRecord::read(pending_file(m)) && retained_warning==LaunchRecord::read(warning_file(m)))
        return false;
    handoff=false;
    owned_pending=LaunchRecord::read(pending_file(m));
    retained_warning=LaunchRecord::read(warning_file(m));
    return !owned_pending.bytes.empty() || (!retained_warning.bytes.empty() && !reviewed(m));
}

void verify_records(const Model& m) {
    if (owned_pending!=LaunchRecord::read(pending_file(m)) || retained_warning!=LaunchRecord::read(warning_file(m)))
        throw std::runtime_error("Recovery state changed during launch");
}

// Preserve the first failure across another crash or a failed review. A new
// failure invalidates permission to reuse a previously reviewed selection.
void retain_warning(unsigned reason) {
    auto evidence=retained_warning.bytes;
    if (evidence.empty()) {
        evidence=owned_pending.bytes;
        if (!evidence.ends_with("\r\n")) evidence+="\r\n";
        evidence+="RECOVERY v=1 reason="+std::to_string(reason)+"\r\n";
    } else if (const auto i=evidence.find("\r\nREVIEW v=1 profile="); i!=std::string::npos) {
        evidence.resize(i+2);
    }
    if (evidence!=retained_warning.bytes) {
        atomic_preferences(retained_warning.path,evidence);
        retained_warning.bytes=std::move(evidence);
    }
}

// Limit diagnostics to the beginning of the failed session, not an earlier launch.
std::wstring progress_hint(const Model& m) {
    std::ifstream marker(owned_pending.bytes.empty() ? warning_file(m) : pending_file(m),std::ios::binary);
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
    intervened=true;
    pending_share.clear();
    const auto hint=progress_hint(m);
    const bool stopped=owned_pending.bytes.empty() && retained_warning.bytes.contains("\r\nRECOVERY v=1 reason=");
    std::wstring prompt;
    if (stopped && retained_warning.bytes.contains("\r\nRECOVERY v=1 reason=10\r\n"))
        prompt=m.t(L"Multiplayer stopped because the game data could not be verified.\r\n",
                   L"Der Mehrspielerstart wurde abgebrochen, weil sich die Spieldaten nicht bestätigen ließen.\r\n");
    else if (stopped && retained_warning.bytes.contains("\r\nRECOVERY v=1 reason=11\r\n"))
        prompt=m.t(L"Multiplayer stopped because a common start decision was missing.\r\n",
                   L"Der Mehrspielerstart wurde abgebrochen, weil die gemeinsame Freigabe fehlte.\r\n");
    else prompt=m.t(L"The previous session did not finish normally.\r\n",
                    L"Die letzte Sitzung endete nicht regulär.\r\n");
    prompt+=m.t(L"Quick start is paused. Review the selection before accepting a new invitation.\r\n",
                L"Der Schnellstart pausiert. Prüfe die Auswahl vor einer neuen Einladung.\r\n");
    m.message=prompt+std::wstring(failure)+L"\r\n"+hint;
#ifdef RONMODBASE_LOAD_PROBE
    // Select the recovery action only for the isolated validation profile.
    wchar_t choice[16]{};
    const auto size=GetEnvironmentVariableW(L"RONMODBASE_XML_RECOVERY_CHOICE",choice,16);
    if (size) {
        if (size>=16 || !xml_load_test::pilot_enabled() || m.profile.filename()!=L"Validation.ini" ||
            !failure.empty()) throw std::runtime_error("Invalid private recovery test");
        const std::wstring_view selected(choice);
        if (selected==L"once") { m.log.write("RECOVERY choice=once"); return Action::base_only; }
        if (selected==L"cancel") { m.log.write("RECOVERY choice=cancel"); return Action::cancel; }
        if (selected!=L"review" || !m.ready() || !m.choices.empty() || m.dirty())
            throw std::runtime_error("Unapproved private recovery selection");
        m.log.write("RECOVERY choice=review");
        return Action::play;
    }
#endif
    const bool backup=fs::is_regular_file(recovery_file(m));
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
bool recovery_intervened() noexcept { return intervened; }

bool authorize_handoff() {
    if (!playing || one_shot || intervened || handoff || owned_pending.bytes.empty()) return false;
    verify_records(*playing);
    handoff=true;
    return true;
}

void begin_monitored_launch() {
    if (!playing || one_shot) return;
    if (owned_pending.path.empty()) {
        // Standalone users of the manager API cannot claim an existing marker.
        owned_pending.path=pending_file(*playing);
        retained_warning.path=warning_file(*playing);
    }
    verify_records(*playing);
    if (!owned_pending.bytes.empty() && !handoff) {
        if (!intervened) throw std::runtime_error("Previous launch still pending");
        retain_warning(0);
    }
    handoff=false;
    std::error_code error;
    const auto size=fs::file_size(playing->log_path,error);
    std::string marker=error ? "-1\r\n" : std::to_string(size)+"\r\n";
#ifdef RONMODBASE_LOAD_PROBE
    if (xml_load_test::pilot_enabled()) {
        auto& monitor=xml_load_test::launch_monitor;
        const auto line=monitor.begin(fs::canonical(playing->installation).wstring(),playing->recovery_snapshot());
        marker+=line+"\r\n";
        monitor.marker=marker;
        playing->log.write(line);
    }
#endif
    // Never open a gap without a marker during an intentional process handoff.
    atomic_preferences(owned_pending.path,marker);
    owned_pending.bytes=std::move(marker);
}

void finish_monitored_launch(DWORD exit_code,bool confirmed) {
    if (!playing || one_shot || !confirmed || (exit_code!=0 && exit_code!=8008)) return;
    if (owned_pending.bytes.empty() || handoff) throw std::runtime_error("No active monitored launch");
    verify_records(*playing);
    bool promote=true;
#ifdef RONMODBASE_LOAD_PROBE
    const auto& monitor=xml_load_test::launch_monitor;
    if (monitor.enabled()) {
        const auto action=xml_load_test::completion(monitor.result,exit_code,confirmed);
        if (action==xml_load_test::Completion::pending) return;
        if (monitor.marker!=owned_pending.bytes) throw std::runtime_error("XML launch marker changed");
        promote=action==xml_load_test::Completion::promote;
        if (monitor.result.stage==xml_load_test::Stage::aborted) {
            retain_warning(monitor.result.reason);
        } else if (monitor.result.stage==xml_load_test::Stage::ready && intervened) {
            // Reviewed in the manager, then returned cleanly from the menu.
            // Permit a new invitation, but keep the evidence until a real game completes.
            retain_warning(0);
            auto text=retained_warning.bytes+review_line(*playing);
            atomic_preferences(retained_warning.path,text);
            retained_warning.bytes=std::move(text);
        }
    }
#endif
    if (promote) {
#ifdef RONMODBASE_LOAD_PROBE
        if (monitor.enabled()) atomic_preferences(recovery_file(*playing),monitor.profile);
        else
#endif
        atomic_preferences(recovery_file(*playing),playing->recovery_snapshot());
        if (!retained_warning.bytes.empty()) {
            fs::remove(retained_warning.path);
            retained_warning.bytes.clear();
        }
    }
    fs::remove(owned_pending.path);
    owned_pending.bytes.clear();
}
