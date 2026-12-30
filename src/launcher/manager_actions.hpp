// Dialog helpers for the manager. Profile names are display text, never file paths.
struct Prompt {
    bool german;
    std::wstring name;
    const Row* row{};
    Layout layout;
    bool switches{};
};
INT_PTR CALLBACK prompt_proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    auto p = reinterpret_cast<Prompt*>(GetWindowLongPtrW(w,DWLP_USER));
    if(msg==WM_INITDIALOG) {
        p=reinterpret_cast<Prompt*>(lp);
        SetWindowLongPtrW(w,DWLP_USER,lp);
        p->layout.capture(w);
        const bool de=p->german;
        label(w,IDCANCEL,de?L"Abbrechen":L"Cancel");
        if(!p->row) {
            label(w,IDC_NAME_PROMPT,p->switches ? (de?L"Name der Schaltervorlage":L"Switch preset name") :
                (de?L"Name des Spielprofils":L"Game profile name"));
            SendDlgItemMessageW(w,IDC_PROFILE_NAME,EM_SETLIMITTEXT,64,0);
            label(w,IDC_PROFILE_NAME,p->name.c_str());
        } else {
            const auto& r=*p->row;
            auto text=r.name.substr(0,40)+L"   "+wide(r.package.version).substr(0,20)+L"   ·   "+(r.source=="local"?(de?L"Lokal":L"Local"):wide(r.source));
            text+=de?L"\r\n\r\nDiese Mod führt Code auf deinem Computer aus. Aktiviere sie nur, wenn du der Quelle vertraust.":
                L"\r\n\r\nThis mod runs code on your computer. Only enable it if you trust its source.";
            label(w,IDC_TRUST_TEXT,text.c_str());
            label(w,IDC_TRUST_INFO,de?L"Technische Details":L"Technical details");
            label(w,IDC_TRUST_HASH,(L"SHA-256: "+wide(r.package.digest)).c_str());
            ShowWindow(GetDlgItem(w,IDC_TRUST_HASH),SW_HIDE);
            label(w,IDOK,de?L"Vertrauen und aktivieren":L"Trust and enable");
            SetFocus(GetDlgItem(w,IDCANCEL));
            return FALSE;
        }
        return TRUE;
    }
    if(!p) return FALSE;
    if(p->layout.handle(w,msg,wp,lp)) return TRUE;
    if(msg==WM_CLOSE) { EndDialog(w,IDCANCEL); return TRUE; }
    if(msg!=WM_COMMAND) return FALSE;
    if(LOWORD(wp)==IDC_TRUST_INFO) {
        auto box=GetDlgItem(w,IDC_TRUST_HASH);
        ShowWindow(box,IsWindowVisible(box)?SW_HIDE:SW_SHOW);
        return TRUE;
    }
    if(LOWORD(wp)!=IDOK && LOWORD(wp)!=IDCANCEL) return FALSE;
    if(LOWORD(wp)==IDOK && !p->row) {
        p->name=query(w,IDC_PROFILE_NAME);
        if(p->name.find_first_not_of(L" \t")==std::wstring::npos) return TRUE;
    }
    EndDialog(w,LOWORD(wp));
    return TRUE;
}

void profile_choices(HWND w, ManagerDialog& d) {
    auto& m=d.model;
    d.names=m.profiles();
    SendDlgItemMessageW(w,IDC_PROFILE,CB_RESETCONTENT,0,0);
    for(const auto& name:d.names) {
        auto item=SendDlgItemMessageW(w,IDC_PROFILE,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(name.c_str()));
        if(name==m.active_profile) SendDlgItemMessageW(w,IDC_PROFILE,CB_SETCURSEL,item,0);
    }
}

bool settle(HWND w,Model& m) {
    if(!m.dirty()) return true;
    const auto answer=MessageBoxW(w,m.t(L"Save changes to the current profile?\nChoose No to discard them.",
        L"Änderungen im aktuellen Profil speichern?\nMit Nein verwirfst du sie."),L"RONModBase",MB_YESNOCANCEL|MB_ICONQUESTION);
    if(answer==IDYES) return m.apply(w);
    if(answer==IDNO) { m.discard(); return true; }
    return false;
}

struct Menu {
    HMENU handle=CreatePopupMenu();
    ~Menu(){if(handle) DestroyMenu(handle);}
    void add(int id,const wchar_t* name,bool enabled=true,bool checked=false) {
        if(!handle || !AppendMenuW(handle,MF_STRING|(enabled?0:MF_GRAYED)|(checked?MF_CHECKED:0),id,name))
            throw std::runtime_error("Menu unavailable");
    }
    void submenu(const wchar_t* name,Menu& child) {
        if (!child.handle || !AppendMenuW(handle,MF_POPUP,reinterpret_cast<UINT_PTR>(child.handle),name))
            throw std::runtime_error("Menu unavailable");
        child.handle=nullptr;
    }
    void line(){AppendMenuW(handle,MF_SEPARATOR,0,nullptr);}
    int open(HWND w,int id) const {
        RECT r{};
        GetWindowRect(GetDlgItem(w,id),&r);
        return TrackPopupMenu(handle,TPM_RETURNCMD|TPM_NONOTIFY,r.left,r.bottom,0,w,nullptr);
    }
};

std::wstring menu_caption(std::wstring text) {
    for (size_t i=0;(i=text.find(L'&',i))!=text.npos;i+=2) text.insert(i,1,L'&');
    return text;
}

void profile_action(HWND w, ManagerDialog& d,int cmd) {
    auto& m=d.model;
    if(cmd==IDC_PROFILE) {
        auto i=SendDlgItemMessageW(w,IDC_PROFILE,CB_GETCURSEL,0,0);
        if(i<0 || static_cast<size_t>(i)>=d.names.size()) return;
        const auto name=d.names[i];
        if(name!=m.active_profile && settle(w,m)) m.load_profile(name,w);
    } else {
        int action=2;
        if(cmd==IDC_PROFILES) {
            Menu menu;
            menu.add(1,m.t(L"New from defaults…",L"Neu mit Standardwerten…"));
            menu.add(2,m.t(L"Save as…",L"Speichern unter…"));
            menu.add(3,m.t(L"Rename…",L"Umbenennen…"),m.active_profile!=L"Standard");
            menu.add(4,m.t(L"Delete…",L"Löschen…"),m.active_profile!=L"Standard");
            const auto row=row_at(m,selected(w));
            std::vector<std::wstring> presets;
            if (row && !row->features.empty()) {
                presets=m.switch_presets(*row);
                Menu switches;
                switches.add(5,m.t(L"Save switches as…",L"Schalter speichern unter…"));
                if (!presets.empty()) {
                    Menu load_menu,delete_menu;
                    int item=6;
                    for (const auto& name:presets) {
                        const auto caption=menu_caption(name);
                        load_menu.add(item++,caption.c_str());
                        delete_menu.add(item++,caption.c_str());
                    }
                    switches.submenu(m.t(L"Load into preview",L"In Vorschau laden"),load_menu);
                    switches.submenu(m.t(L"Delete…",L"Löschen…"),delete_menu);
                }
                menu.line();
                menu.submenu((std::wstring(m.t(L"Switch presets: ",L"Schaltervorlagen: "))+menu_caption(row->name)).c_str(),switches);
            }
            action=menu.open(w,cmd);
            if (row && action>=5) {
                if (action==5) {
                    Prompt p{m.german,L""};
                    p.switches=true;
                    if (DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_NAME),w,prompt_proc,
                                       reinterpret_cast<LPARAM>(&p))==IDOK)
                        m.save_switch_preset(*row,p.name);
                } else {
                    const auto& name=presets.at(static_cast<size_t>(action-6)/2);
                    if (action%2==0) m.load_switch_preset(*row,name);
                    else if (MessageBoxW(w,m.t(L"Delete this switch preset?",L"Diese Schaltervorlage löschen?"),
                                         name.c_str(),MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING)==IDYES)
                        m.delete_switch_preset(*row,name);
                }
                return;
            }
        }
        const auto intended=m.active_profile;
        if(!action || (action!=2 && !settle(w,m))) return;
        if(action>=3 && intended!=m.active_profile) return;
        if(action==4) {
            if(MessageBoxW(w,m.t(L"Delete this profile?",L"Dieses Profil löschen?"),m.active_profile.c_str(),
                           MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING)==IDYES) m.delete_profile(w);
        } else {
            Prompt p{m.german,action==3?m.active_profile:L""};
            if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_NAME),w,prompt_proc,
                               reinterpret_cast<LPARAM>(&p))!=IDOK) return;
            if(action==1) m.new_profile(p.name);
            if(action==2) m.save_as(w,p.name);
            if(action==3) m.rename_profile(p.name);
        }
    }
}

void leave_issues(HWND,ManagerDialog&);
void tools_menu(HWND w,ManagerDialog& d,int cmd) {
    auto& m=d.model;
    auto index=selected(w);
    auto row=row_at(m,index);
    Menu menu;
    if(cmd==IDC_OPTIONS) {
        Menu language,updates,filter;
        language.add(IDC_LANG_AUTO,L"Auto",true,m.language==Model::Language::automatic);
        language.add(IDC_LANG_DE,L"Deutsch",true,m.language==Model::Language::deutsch);
        language.add(IDC_LANG_EN,L"English",true,m.language==Model::Language::english);
        menu.submenu(L"Sprache / Language",language);
        updates.add(IDC_CHECK_ALL,m.t(L"Check all updates",L"Alle Updates prüfen"),!d.job);
        updates.add(IDC_CHECK_UPDATE,m.t(L"Check selected mod",L"Ausgewählte Mod prüfen"),
            row && !d.job && !check_key(index>0?row:nullptr).first.empty());
        updates.add(IDC_OPEN_RELEASE,m.t(L"Open release page",L"Downloadseite öffnen"),row&&!page(d,index>0?row:nullptr).empty());
        updates.add(IDC_DOWNLOAD_FIXES,m.t(L"Get RoNFixes",L"RoNFixes laden"));
        menu.submenu(m.t(L"Updates and downloads",L"Updates und Downloads"),updates);
        filter.add(10,m.t(L"Show all mods",L"Alle Mods anzeigen"),true,!d.filter&&!d.source);
        filter.add(11,m.t(L"Enabled only",L"Nur aktive Mods"),true,d.filter==1);
        filter.add(12,m.t(L"Disabled only",L"Nur inaktive Mods"),true,d.filter==2);
        filter.add(13,m.t(L"Issues only",L"Nur Probleme"),true,d.filter==3);
        filter.add(14,m.t(L"Local packages only",L"Nur lokale Pakete"),true,d.source==1);
        filter.add(15,L"Steam Workshop",true,d.source==2);
        menu.submenu(m.t(L"Filter mods",L"Mods filtern"),filter);
        menu.line();
        menu.add(IDC_QUICK_START,m.t(L"Play directly next time",L"Künftig direkt spielen"),true,m.quick);
        menu.add(IDC_LARGE_ADDRESS_AWARE,m.t(L"Larger address space (LAA)",L"Größerer Adressraum (LAA)"),true,m.large_address_aware);
        menu.add(IDC_AUTOMATIC_SCRIPTS,m.t(L"Always-active scripts…",L"Dauerhaft aktive Skripte…"));
        if (!d.native_plugins.empty() && index==0)
            menu.add(IDC_EDIT_MOD_SETTINGS,m.t(L"Mod settings…",L"Mod-Einstellungen…"));
        menu.line();
        menu.add(IDC_REPORT,m.t(L"Last launch report",L"Letzter Startbericht"));
        menu.add(IDC_SETTINGS_FOLDER,m.t(L"Settings folder",L"Einstellungsordner"));
        menu.add(IDC_OPEN_LOG,m.t(L"Open log",L"Log öffnen"));
    } else if(cmd==IDC_ADD_MOD) {
        menu.add(IDC_MOD_FOLDER,m.t(L"Open mods folder",L"Mod-Ordner öffnen"));
        menu.add(IDC_DOWNLOAD_FIXES,m.t(L"Get RoNFixes",L"RoNFixes laden"));
        menu.add(16,m.t(L"Installation guide",L"Installationsanleitung"));
    } else if (cmd==IDC_PLAY_MENU) {
        const bool legacy=std::ranges::any_of(m.config.plugins,[](const auto& entry){ return entry.second; });
        menu.add(IDC_BASE_ONLY,legacy?m.t(L"Play once without listed mods",L"Einmal ohne gelistete Mods spielen"):
            m.t(L"Play once without patch mods",L"Einmal ohne Patch-Mods spielen"));
    }
    const auto id=menu.open(w,cmd);
    if(id==16) {
        MessageBoxW(w,m.t(L"Open the mods folder. Extract one folder per mod with ronmodbase-mod.ini directly inside it. Refresh the list and enable the mod.\n\nManage ordinary XML and script mods in the game.",
            L"Öffne den Mod-Ordner. Entpacke pro Mod einen Ordner, in dem direkt die Datei ronmodbase-mod.ini liegt. Aktualisiere die Liste und aktiviere die Mod.\n\nNormale XML- und Skript-Mods verwaltest du im Spiel."),L"RONModBase",MB_OK);
    } else if(id>=10 && id<=15) {
        leave_issues(w,d);
        d.filter=id<=13?id-10:0;
        d.source=id>=14?id-13:0;
        label(w,IDC_MOD_TITLE,d.filter||d.source?m.t(L"My mods (filtered)",L"Meine Mods (gefiltert)"):m.t(L"My mods",L"Meine Mods"));
        fill(w,d,index);
    } else if(id) PostMessageW(w,WM_COMMAND,id,0);
}

std::wstring tally(const Model& m,const Row& row) {
    size_t count=0,total=0;
    for(const auto& [id,v]:row.package.fixes) {
        const auto rule=row.package.rules.find(id);
        if(rule!=row.package.rules.end() && rule->second.category=="Diagnostics") continue;
        ++total;
        if(row.selected && row.features.contains(id) && row.features.at(id).effective) ++count;
    }
    if(!row.selected) return m.t(L"Disabled",L"Deaktiviert");
    if(!total) return m.t(L"Enabled",L"Aktiviert");
    return std::to_wstring(count)+m.t(L" of ",L" von ")+std::to_wstring(total)+m.t(L" active",L" aktiv");
}

bool needs_confirmation(const Model& m,const Row& row) {
    return row.selected && row.can_enable() && m.choices.contains(row.package.id) &&
           (!m.trusted(row) || m.choices.at(row.package.id).digest!=row.package.digest);
}

size_t decisions(const Model& m) {
    return std::ranges::count_if(m.alternatives,[](const auto& item){return item.first==item.second.capability && item.second.pending;});
}

void leave_issues(HWND w,ManagerDialog& d) {
    if (!d.all_problems) return;
    d.all_problems=false;
    SendDlgItemMessageW(w,IDC_FEATURE_STATUS,CB_SETCURSEL,d.previous_filter,0);
    d.restoring_view=true;
    label(w,IDC_FEATURE_SEARCH,d.previous_search.c_str());
    d.restoring_view=false;
}

void resolve_issue(HWND w,ManagerDialog& d) {
    auto& m=d.model;
    if (d.all_problems) {
        leave_issues(w,d);
        fill(w,d,selected(w));
        return;
    }
    if (decisions(m)) {
        const auto current=GetDlgItem(w,IDC_FEATURE_TREE);
        auto key=[&](HTREEITEM item){return d.tree_keys.contains(item)?d.tree_keys.at(item):std::string{};};
        d.previous_top=key(TreeView_GetFirstVisible(current));
        d.previous_focus=key(TreeView_GetSelection(current));
        d.previous_search=query(w,IDC_FEATURE_SEARCH);
        d.previous_filter=static_cast<int>(SendDlgItemMessageW(w,IDC_FEATURE_STATUS,CB_GETCURSEL,0,0));
        d.restoring_view=true;
        label(w,IDC_FEATURE_SEARCH,L"");
        d.restoring_view=false;
        SendDlgItemMessageW(w,IDC_FEATURE_STATUS,CB_SETCURSEL,3,0);
        auto index=selected(w);
        if (!row_at(m,index) || !row_at(m,index)->selected || !editable(m,*row_at(m,index))) {
            d.filter=d.source=0;
            label(w,IDC_MOD_SEARCH,L"");
            index=0;
        }
        d.all_problems=true;
        fill(w,d,index);
        auto tree=GetDlgItem(w,IDC_FEATURE_TREE);
        TreeView_SelectSetFirstVisible(tree,TreeView_GetRoot(tree));
        SetFocus(tree);
        return;
    }
    for (int i=0;i<=static_cast<int>(m.rows.size());++i) {
        const auto& row=*row_at(m,i);
        if ((i && !row.selected) || row.problem.empty()) continue;
        const auto issue=std::ranges::find_if(row.features,[](const auto& pair){ return pair.second.blocking; });
        const auto id=issue==row.features.end()?std::string{}:issue->first;
        d.filter=d.source=0;
        label(w,IDC_MOD_SEARCH,L"");
        label(w,IDC_FEATURE_SEARCH,L"");
        SendDlgItemMessageW(w,IDC_FEATURE_STATUS,CB_SETCURSEL,!row.invalid_values.empty()?6:0,0);
        fill(w,d,i,id);
        if (!row.invalid_values.empty()) PostMessageW(w,WM_COMMAND,IDC_EDIT_MOD_SETTINGS,0);
        else if (i && needs_confirmation(m,row)) PostMessageW(w,WM_COMMAND,IDC_ENABLE_MOD,0);
        else if (!id.empty()) {
            const auto tree=GetDlgItem(w,IDC_FEATURE_TREE);
            TreeView_EnsureVisible(tree,TreeView_GetSelection(tree));
            SetFocus(tree);
        } else SetFocus(GetDlgItem(w,IDC_MOD_DETAILS));
        return;
    }
}

void refresh_footer(HWND w,ManagerDialog& d) {
    auto& m=d.model;
    const auto row=row_at(m,selected(w));
    label(w,IDC_FEATURE_TITLE,d.all_problems?m.t(L"Open decisions",L"Offene Entscheidungen"):
        row?(row->name+L"    ·    "+tally(m,*row)).c_str():L"");
    const auto dirty=m.dirty();
    EnableWindow(GetDlgItem(w,IDC_DISCARD),dirty);
    EnableWindow(GetDlgItem(w,IDC_APPLY),dirty);
    EnableWindow(GetDlgItem(w,IDC_UNDO),m.can_undo());
    ShowWindow(GetDlgItem(w,IDC_UNDO),dirty||m.can_undo()?SW_SHOWNA:SW_HIDE);
    ShowWindow(GetDlgItem(w,IDC_CHANGES),dirty?SW_SHOWNA:SW_HIDE);
    ShowWindow(GetDlgItem(w,IDC_NOTICE),dirty||m.can_undo()?SW_HIDE:SW_SHOWNA);
    const auto count=dirty?m.change_count():0;
    label(w,IDC_CHANGES,(std::to_wstring(count)+(count==1?m.t(L" change…",L" Änderung…"):m.t(L" changes…",L" Änderungen…"))).c_str());
    const auto n=decisions(m);
    std::wstring action;
    if(d.all_problems) action=m.t(L"← Back to settings",L"← Zurück zu den Einstellungen");
    else if (n) action=std::to_wstring(n)+(n==1?m.t(L" decision needed →",L" Entscheidung offen →"):
        m.t(L" decisions needed →",L" Entscheidungen offen →"));
    else {
        action=m.t(L"Show what is missing →",L"Was fehlt? →");
        for (const auto& r:m.rows) if (r.selected && !r.problem.empty()) {
            if (!r.invalid_values.empty()) action=m.t(L"Correct mod settings →",L"Mod-Einstellungen korrigieren →");
            else if (needs_confirmation(m,r)) action=m.t(L"Confirm mod version →",L"Mod-Version bestätigen →");
            else if (r.missing) action=m.t(L"Show missing mod →",L"Fehlende Mod anzeigen →");
            else if (!r.package.requires_ids.empty()) action=m.t(L"Check required mods →",L"Benötigte Mods prüfen →");
            break;
        }
    }
    label(w,IDC_RESOLVE,action.c_str());
    ShowWindow(GetDlgItem(w,IDC_RESOLVE),m.ready() && !d.all_problems?SW_HIDE:SW_SHOWNA);
    d.layout.arrange(w,true);
}

void init_style(HWND w,ManagerDialog& d) {
    LOGFONTW f{};
    GetObjectW(reinterpret_cast<HFONT>(SendMessageW(w,WM_GETFONT,0,0)),sizeof(f),&f);
    f.lfWeight=FW_SEMIBOLD;
    d.bold=CreateFontIndirectW(&f);
    f.lfWeight=FW_NORMAL;
    // Keep explanations readable at the system text size.
    d.small=CreateFontIndirectW(&f);
    for(auto id:{IDC_FEATURE_TITLE,IDC_MOD_TITLE,IDC_PROFILE_LABEL,IDC_NOTICE,IDOK})
        SendDlgItemMessageW(w,id,WM_SETFONT,reinterpret_cast<WPARAM>(d.bold),TRUE);
    RECT units{0,0,24,29};
    MapDialogRect(w,&units);
    SendDlgItemMessageW(w,IDC_MOD_LIST,LB_SETITEMHEIGHT,0,units.bottom);
    d.tips=CreateWindowExW(WS_EX_TOPMOST,TOOLTIPS_CLASSW,nullptr,WS_POPUP|TTS_ALWAYSTIP|TTS_NOPREFIX,
        CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,w,nullptr,GetModuleHandleW(nullptr),nullptr);
    for(auto id:{IDC_ADD_MOD,IDC_REFRESH_MODS,IDC_UNDO,IDC_MARK_CLEAR,IDC_PLAY_MENU}) {
        TOOLINFOW tip{sizeof(tip)};
        tip.hwnd=w;
        tip.uFlags=TTF_IDISHWND|TTF_SUBCLASS;
        tip.uId=reinterpret_cast<UINT_PTR>(GetDlgItem(w,id));
        tip.lpszText=LPSTR_TEXTCALLBACKW;
        SendMessageW(d.tips,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&tip));
    }
    for (auto item=GetWindow(w,GW_CHILD);item;item=GetWindow(item,GW_HWNDNEXT)) {
        SetWindowSubclass(item,[](HWND child,UINT msg,WPARAM key,LPARAM lp,UINT_PTR,DWORD_PTR)->LRESULT {
            if (msg==WM_KEYDOWN) {
                const auto id=GetDlgCtrlID(child);
                const bool edit=id==IDC_MOD_SEARCH || id==IDC_FEATURE_SEARCH;
                int action=0;
                if (key==VK_F5) action=IDC_REFRESH_MODS;
                if (!edit && key=='Z' && (GetKeyState(VK_CONTROL)&0x8000)) action=IDC_UNDO;
                if (id==IDC_MOD_LIST && key==VK_SPACE) action=MAKEWPARAM(IDC_MOD_LIST,LBN_DBLCLK);
                if (action) {
                    if (action!=IDC_UNDO || IsWindowEnabled(GetDlgItem(GetParent(child),IDC_UNDO)))
                        PostMessageW(GetParent(child),WM_COMMAND,action,0);
                    return 0;
                }
            }
            return DefSubclassProc(child,msg,key,lp);
        },2,0);
    }
    SetWindowSubclass(GetDlgItem(w,IDC_MOD_LIST),[](HWND list,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR)->LRESULT {
        if(msg==WM_LBUTTONDOWN) {
            auto hit=SendMessageW(list,LB_ITEMFROMPOINT,0,lp);
            if(!HIWORD(hit) && GET_X_LPARAM(lp)<SendMessageW(list,LB_GETITEMHEIGHT,0,0)*2/3 &&
               SendMessageW(list,LB_GETITEMDATA,LOWORD(hit),0)>0) {
                SendMessageW(list,LB_SETCURSEL,LOWORD(hit),0);
                SendMessageW(GetParent(list),WM_COMMAND,MAKEWPARAM(IDC_MOD_LIST,LBN_SELCHANGE),reinterpret_cast<LPARAM>(list));
                SendMessageW(GetParent(list),WM_COMMAND,MAKEWPARAM(IDC_MOD_LIST,LBN_DBLCLK),reinterpret_cast<LPARAM>(list));
                return 0;
            }
        }
        return DefSubclassProc(list,msg,wp,lp);
    },1,0);
}

bool paint_manager(const DRAWITEMSTRUCT& p,ManagerDialog& d) {
    const auto dc=p.hDC;
    auto r=p.rcItem;
    if (p.CtlID==IDC_RESOLVE || p.CtlID==IDC_CHANGES || p.CtlID==IDC_REQUIREMENT || p.CtlID==IDC_PLAY_MENU) {
        const auto save=SaveDC(dc);
        const bool arrow=p.CtlID==IDC_PLAY_MENU;
        const bool warning=p.CtlID==IDC_RESOLVE && !d.all_problems;
        const bool pressed=p.itemState&ODS_SELECTED;
        SetDCBrushColor(dc,arrow?(pressed?RGB(0,77,70):RGB(0,109,98)):
            warning?RGB(255,230,207):pressed?RGB(225,243,240):RGB(255,255,255));
        FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        SetBkMode(dc,TRANSPARENT);
        SetTextColor(dc,arrow?RGB(255,255,255):warning?RGB(147,50,5):RGB(0,97,105));
        SelectObject(dc,d.bold);
        wchar_t text[512]{};
        GetWindowTextW(p.hwndItem,text,512);
        DrawTextW(dc,text,-1,&r,DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX|
            ((arrow || p.CtlID==IDC_RESOLVE)?DT_CENTER:DT_LEFT));
        if(p.itemState&ODS_FOCUS) DrawFocusRect(dc,&p.rcItem);
        RestoreDC(dc,save);
        return true;
    }
    const bool play=p.CtlID==IDOK;
    if(!play && p.CtlID!=IDC_MOD_LIST) return false;
    const bool sel=p.itemState&ODS_SELECTED;
    const int save=SaveDC(dc);
    SetBkMode(dc,TRANSPARENT);
    SetDCBrushColor(dc,play?((p.itemState&ODS_DISABLED)?RGB(113,131,140):sel?RGB(0,77,70):RGB(0,109,98)):
        sel?RGB(225,243,240):RGB(255,255,255));
    FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    SelectObject(dc,d.bold);
    if(play) {
        SetTextColor(dc,RGB(255,255,255));
        DrawTextW(dc,d.model.t(L"Play",L"Spielen"),-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
    } else if(p.itemID!=static_cast<UINT>(-1)) {
        auto row=row_at(d.model,static_cast<int>(p.itemData));
        if(row) {
            int h=r.bottom-r.top;
            if(p.itemData) {
                RECT box{r.left+h/6,r.top+h/3,r.left+h/2,r.top+2*h/3};
                DrawFrameControl(dc,&box,DFC_BUTTON,DFCS_BUTTONCHECK|(row->selected?DFCS_CHECKED:0));
            }
            r.left+=p.itemData?h*2/3:h/6;
            r.right-=4;
            r.bottom-=h/2;
            SetTextColor(dc,RGB(24,51,75));
            DrawTextW(dc,row->name.c_str(),-1,&r,DT_END_ELLIPSIS|DT_SINGLELINE|DT_BOTTOM|DT_NOPREFIX);
            r.top=r.bottom;
            r.bottom=p.rcItem.bottom;
            SelectObject(dc,d.small);
            SetTextColor(dc,row->problem.empty()?RGB(0,109,98):RGB(161,60,12));
            auto subtitle=row->problem.empty()?tally(d.model,*row):
                L"! "+row->problem.substr(0,row->problem.find_first_of(L"\r\n"));
            if (row->selected && !row->problem.empty()) {
                std::set<std::string> pending;
                for (const auto& [id,feature]:row->features)
                    for (const auto& [cap,mode]:feature.alternatives)
                        if (d.model.alternatives.at(cap).pending) pending.insert(cap);
                if (!pending.empty()) subtitle=std::to_wstring(pending.size())+(pending.size()==1?
                    d.model.t(L" decision needed",L" Entscheidung offen"):d.model.t(L" decisions needed",L" Entscheidungen offen"));
            }
            if(p.itemData) subtitle+=L"  ·  "+source_label(d.model,*row);
            DrawTextW(dc,subtitle.c_str(),-1,&r,DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
        }
    }
    if(p.itemState&ODS_FOCUS) DrawFocusRect(dc,&p.rcItem);
    RestoreDC(dc,save);
    return true;
}
