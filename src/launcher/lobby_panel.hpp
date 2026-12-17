#pragma once
#include "core/lobby_share.hpp"
#include "manager_ui.hpp"

namespace rf::launcher {
class LobbyPanel {
    sharing::Channel channel_;
    sharing::Offers local_;
    sharing::View visible_;
    HWND panel_{}, text_{}, action_{}, choice_{};
    bool full_{}, available_{}, different_{};
    std::string dismissed_, queued_scope_;
    ULONGLONG queued_until_{};
    unsigned starts_{};
    const wchar_t* t(const wchar_t* en,const wchar_t* de) const {return manager::playing->t(en,de);}
    static LRESULT CALLBACK dispatch(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
        auto self=reinterpret_cast<LobbyPanel*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if (msg==WM_NCCREATE) {
            self=static_cast<LobbyPanel*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        if (self && (msg==WM_CLOSE || (msg==WM_COMMAND && HIWORD(wp)==BN_CLICKED))) {
            try {
                if (msg==WM_CLOSE) {
                    manager::pending_share.clear();
                    self->dismissed_=self->visible_.scope;
                    ShowWindow(w,SW_HIDE);
                } else self->click(LOWORD(wp));
            } catch (...) {}
            return 0;
        }
        return DefWindowProcW(w,msg,wp,lp);
    }
    void open() {
        if (panel_) return;
        WNDCLASSW cls{};
        cls.lpfnWndProc=dispatch;
        cls.hInstance=GetModuleHandleW(nullptr);
        cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        cls.hbrBackground=GetSysColorBrush(COLOR_BTNFACE);
        cls.lpszClassName=L"RONModBase.Lobby.1";
        if (!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
        const auto scale=[](int n){return MulDiv(n,static_cast<int>(GetDpiForSystem()),96);};
        const auto style=WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX;
        RECT r{0,0,scale(428),scale(190)};
        AdjustWindowRect(&r,style,FALSE);
        panel_=CreateWindowExW(0,cls.lpszClassName,t(L"RONModBase · Lobby settings",L"RONModBase · Lobby-Einstellungen"),
            style,work.right-(r.right-r.left)-16,work.top+16,r.right-r.left,r.bottom-r.top,
            nullptr,nullptr,cls.hInstance,this);
        if (!panel_) return;
        const auto control=[&](const wchar_t* kind,DWORD flags,int id,int y,int h){
            auto child=CreateWindowExW(0,kind,L"",WS_CHILD|WS_VISIBLE|flags,scale(10),scale(y),scale(408),scale(h),
                panel_,reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)),cls.hInstance,nullptr);
            SendMessageW(child,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
            return child;
        };
        text_=control(L"EDIT",ES_MULTILINE|ES_READONLY|WS_VSCROLL,10,10,102);
        choice_=control(L"BUTTON",BS_CHECKBOX|WS_TABSTOP,11,114,28);
        action_=control(L"BUTTON",BS_PUSHBUTTON|WS_TABSTOP,12,146,34);
    }
    void click(int id) {
        if (id!=11 && id!=12) return;
        if (!manager::pending_share.empty()) {
            manager::pending_share.clear();
            visible_={};
            refresh(true);
            return;
        }
        if (visible_.scope.empty() || channel_.view()!=visible_) return;
        if (visible_.host) channel_.allow(visible_.scope,!visible_.enabled);
        else if (id==11) full_=!full_;
        else if (different_) {
            manager::pending_share=full_?visible_.full:visible_.required;
            manager::pending_full=full_;
            queued_scope_=visible_.scope;
            queued_until_=GetTickCount64()+180000;
            starts_=channel_.starts();
        }
        refresh(true);
    }
public:
    ~LobbyPanel(){ if (panel_) DestroyWindow(panel_); }
    void connect(DWORD pid) noexcept {
        if (!manager::playing) return;
        try {
            local_.required=manager::playing->share(false);
            local_.full=manager::playing->share(true);
            channel_.start(pid,local_);
            available_=true;
        } catch (...) {}
    }
    bool keyboard(MSG& msg) {return panel_ && IsDialogMessageW(panel_,&msg);}
    void refresh(bool manual=false) noexcept {
        if (!available_) return;
        try {
            bool queued=!manager::pending_share.empty();
            auto next=channel_.view();
            if (queued) {
                // Leave time to exit normally, but never carry a decision into another match.
                const bool changed=!next.scope.empty() && (next.host || next.scope!=queued_scope_ ||
                    (!next.required.empty() && (manager::pending_full?next.full:next.required)!=manager::pending_share));
                if (changed || GetTickCount64()>=queued_until_ || starts_!=channel_.starts()) {
                    manager::pending_share.clear();
                    queued=false;
                    visible_={};
                    if (panel_) ShowWindow(panel_,SW_HIDE);
                } else if (!manual) return;
            }
            if (!manual && next==visible_) return;
            if (next.scope!=visible_.scope || next.full.empty()) full_=false;
            if (next.scope!=visible_.scope) dismissed_.clear();
            visible_=next;
            if (!queued && next.scope.empty()) {
                if (panel_) ShowWindow(panel_,SW_HIDE);
                if (manual) MessageBoxW(nullptr,t(L"Join a multiplayer lobby first.",L"Tritt zuerst einer Mehrspieler-Lobby bei."),L"RONModBase",MB_OK);
                return;
            }
            if (!manual && (dismissed_==next.scope || (!next.host && !full_ && next.full.empty() &&
                (next.required.empty() || next.required==local_.required)))) {
                if (panel_) ShowWindow(panel_,SW_HIDE);
                return;
            }
            open();
            if (!panel_) return;
            std::wstring body;
            different_=false;
            const wchar_t* label{};
            if (queued) {
                body=t(L"Exit the game normally within 3 minutes. ModBase will save a separate multiplayer profile and restart the game. Rejoin the same lobby manually.",
                    L"Beende das Spiel innerhalb von 3 Minuten regulär. ModBase speichert ein eigenes Mehrspielerprofil und startet das Spiel neu. Tritt danach derselben Lobby wieder bei.");
                label=t(L"Cancel transfer",L"Übernahme abbrechen");
                different_=true;
            } else if (next.host) {
                body=t(L"Required settings are offered automatically. Sharing your full profile also makes local options visible to everyone in this lobby.",
                    L"Pflichtwerte werden automatisch angeboten. Wenn du das ganze Profil teilst, sehen alle in dieser Lobby auch deine lokalen Einstellungen.");
                if (next.enabled)
                    body=t(L"Full sharing is enabled for this lobby. If space is limited, only required settings can be sent.",
                        L"Die Freigabe des ganzen Profils ist für diese Lobby aktiv. Bei Platzmangel können nur Pflichtwerte übertragen werden.");
                if (local_.required.size()+local_.full.size()>2850)
                    body=t(L"Profile too large for sharing in full.",L"Das Profil ist zu groß für die vollständige Freigabe.");
                if (local_.required.size()>2850)
                    body=t(L"Too many mods to share automatically. Compare settings manually.",
                        L"Zu viele Mods zum automatischen Teilen. Vergleicht die Einstellungen manuell.");
                label=next.enabled?t(L"Stop sharing full profile",L"Vollständige Freigabe beenden"):t(L"Share full profile in this lobby",L"Ganzes Profil in dieser Lobby teilen");
                different_=local_.required.size()+local_.full.size()<=2850;
            } else {
                const auto& packet=full_?next.full:next.required;
                label=t(L"Use after exiting and restart",L"Nach Beenden übernehmen und neu starten");
                if (packet.empty()) body=t(L"No compatible offer yet.",L"Noch kein passendes Angebot.");
                else if (packet==(full_?local_.full:local_.required))
                    body=t(L"Launcher settings match. The lobby checks installed content separately.",
                        L"Die Launcher-Einstellungen stimmen überein. Die Lobby prüft zusätzlich die installierten Inhalte.");
                else try {
                    auto draft=*manager::playing;
                    draft.saved=draft.snapshot();
                    draft.remember_baseline();
                    draft.receive(packet,full_);
                    body=t(L"Changes in a new profile:\r\n",L"Änderungen in einem neuen Profil:\r\n")+draft.changes();
                    different_=true;
                } catch (const std::exception& e) {
                    body=std::string_view(e.what()).starts_with("Invalid or incompatible") ?
                        t(L"Profile incompatible. Check your mod versions.",L"Das Profil passt nicht. Prüfe deine Mod-Versionen.") :
                        manager::wide(e.what());
                }
            }
            SetWindowTextW(text_,body.c_str());
            SetWindowTextW(action_,label);
            EnableWindow(action_,different_);
            SetWindowTextW(choice_,t(L"Include local settings (full profile)",L"Lokale Einstellungen mit übernehmen (ganzes Profil)"));
            SendMessageW(choice_,BM_SETCHECK,full_?BST_CHECKED:BST_UNCHECKED,0);
            ShowWindow(choice_,!queued && !next.host && !next.full.empty()?SW_SHOW:SW_HIDE);
            ShowWindow(panel_,manual?SW_RESTORE:SW_SHOWNOACTIVATE);
            if (manual) SetForegroundWindow(panel_);
        } catch (...) {}
    }
};
}
