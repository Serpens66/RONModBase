// Keep the dialog's font and native control heights. Below the resource size,
// interpolate towards a compact arrangement before resorting to scrolling.
struct Layout {
    SIZE client{}, minimum{}, frame{}, content{};
    POINT offset{};
    bool manager{}, report{}, resizing{};
    std::map<int,RECT> controls;
    static constexpr UINT reveal=WM_APP+137;

    static RECT units(HWND w,LONG x,LONG y,LONG width,LONG height) {
        RECT box{x,y,x+width,y+height};
        MapDialogRect(w,&box);
        return box;
    }
    void capture(HWND w) {
        manager=GetDlgItem(w,IDC_FEATURE_TREE)!=nullptr;
        report=GetDlgItem(w,IDC_REPORT_BODY)!=nullptr;
        RECT bounds{},area{};
        GetWindowRect(w,&bounds);
        GetClientRect(w,&area);
        frame={bounds.right-bounds.left-area.right,bounds.bottom-bounds.top-area.bottom};
        // Windows can already have limited the outer window to the monitor
        // during creation, while its children still use the full template.
        if (manager) area=units(w,0,0,606,350);
        if (report) area=units(w,0,0,470,257);
        client={area.right,area.bottom};
        for (auto child=GetWindow(w,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT)) {
            const auto id=GetDlgCtrlID(child);
            auto& box=controls[id];
            if (id==IDC_PROFILE || id==IDC_FEATURE_STATUS)
                SendMessageW(child,CB_GETDROPPEDCONTROLRECT,0,reinterpret_cast<LPARAM>(&box));
            else GetWindowRect(child,&box);
            MapWindowPoints(nullptr,w,reinterpret_cast<POINT*>(&box),2);
            if (!manager && !report) {
                client.cx=std::max(client.cx,box.right);
                client.cy=std::max(client.cy,box.bottom);
            }
            SetWindowSubclass(child,[](HWND item,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR)->LRESULT {
                if (msg==WM_SETFOCUS) PostMessageW(GetParent(item),reveal,0,0);
                return DefSubclassProc(item,msg,wp,lp);
            },137,0);
        }
        const auto compact=manager?units(w,0,0,360,211):report?units(w,0,0,204,115):area;
        minimum=manager || report ? SIZE{compact.right,compact.bottom}:client;
        fit(w);
        resize(w);
    }

    void fit(HWND w) const {
        if ((GetWindowLongPtrW(w,GWL_STYLE)&WS_CHILD) || IsIconic(w) || IsZoomed(w)) return;
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(MonitorFromWindow(w,MONITOR_DEFAULTTONEAREST),&info)) return;
        const auto& work=info.rcWork;
        RECT box{};
        GetWindowRect(w,&box);
        const auto width=std::min(box.right-box.left,work.right-work.left);
        const auto height=std::min(box.bottom-box.top,work.bottom-work.top);
        const auto x=std::clamp(box.left,work.left,work.right-width);
        const auto y=std::clamp(box.top,work.top,work.bottom-height);
        if (x!=box.left || y!=box.top || width!=box.right-box.left || height!=box.bottom-box.top)
            SetWindowPos(w,nullptr,x,y,width,height,SWP_NOZORDER|SWP_NOACTIVATE);
    }

    // Positions at 360 x 211 dialog units. Share edges so rounding cannot
    // separate Play from its menu arrow or let neighboring buttons overlap.
    static RECT compact_box(HWND w,int id) {
        switch (id) {
        case IDC_PROFILE_LABEL: return units(w,5,7,33,12);
        case IDC_PROFILE: return units(w,40,4,126,115);
        case IDC_PROFILES: return units(w,169,3,72,17);
        case IDC_OPTIONS: return units(w,277,3,78,17);
        case IDC_MOD_TITLE: return units(w,5,25,64,13);
        case IDC_ADD_MOD: return units(w,70,21,19,16);
        case IDC_REFRESH_MODS: return units(w,91,21,19,16);
        case IDC_MOD_SEARCH: return units(w,5,40,105,16);
        case IDC_MOD_LIST: return units(w,5,59,105,57);
        case IDC_MOD_DETAILS: return units(w,5,119,105,62);
        case IDC_FEATURE_TITLE: return units(w,115,25,98,13);
        case IDC_RESOLVE: return units(w,215,21,140,17);
        case IDC_FEATURE_SEARCH: return units(w,115,40,75,16);
        case IDC_FEATURE_STATUS: return units(w,193,40,102,145);
        case IDC_MARK_MENU: return units(w,298,39,57,17);
        case IDC_FEATURE_TREE: return units(w,115,59,240,57);
        case IDC_MARK_COUNT: return units(w,115,122,56,14);
        case IDC_MARK_ON: return units(w,173,119,57,17);
        case IDC_MARK_OFF: return units(w,232,119,60,17);
        case IDC_MARK_MORE: return units(w,294,119,40,17);
        case IDC_MARK_CLEAR: return units(w,336,119,19,17);
        case IDC_FEATURE_DETAILS: return units(w,115,119,240,62);
        case IDC_REQUIREMENT: return units(w,115,166,240,15);
        case IDC_SEPARATOR: return units(w,5,184,350,1);
        case IDC_NOTICE: return units(w,5,188,135,20);
        case IDC_CHANGES: return units(w,5,188,100,19);
        case IDC_UNDO: return units(w,107,188,23,19);
        case IDC_DISCARD: return units(w,143,188,65,19);
        case IDC_APPLY: return units(w,211,188,65,19);
        case IDOK: return units(w,279,188,56,19);
        case IDC_PLAY_MENU: return units(w,335,188,20,19);
        default: return {};
        }
    }

    RECT position(HWND w,int id) const {
        auto box=controls.at(id);
        const auto dx=content.cx-client.cx,dy=content.cy-client.cy;
        if (report) {
            if (id!=IDC_REPORT_BODY) {box.left+=dx; box.top+=dy;}
            box.right+=dx; box.bottom+=dy;
        }
        if (!manager) return box;
        const auto small=compact_box(w,id);
        const auto blend=[](LONG a,LONG b,LONG delta,LONG span) {
            return delta>=0?a:a+MulDiv(a-b,delta,span);
        };
        const auto left=std::max(0L,dx)/3, split=std::max(0L,dy)*2/3;
        const auto x=[&](LONG p,LONG target){
            if (dx<0) return blend(p,target,dx,client.cx-minimum.cx);
            if (id==IDC_PROFILE || id==IDC_PROFILES || id==IDC_PROFILE_LABEL) return p;
            switch(id) {
            case IDC_MOD_TITLE: case IDC_MOD_SEARCH: case IDC_MOD_LIST: case IDC_MOD_DETAILS:
                return p+(p==box.left?0:left);
            case IDC_ADD_MOD: case IDC_REFRESH_MODS: return p+left;
            case IDC_FEATURE_TITLE: case IDC_FEATURE_SEARCH: case IDC_FEATURE_TREE:
            case IDC_FEATURE_DETAILS: case IDC_MARK_COUNT: case IDC_REQUIREMENT:
                return p+(p==box.left?left:dx);
            case IDC_NOTICE: case IDC_UNDO: case IDC_CHANGES: return p;
            case IDC_SEPARATOR: return p+(p==box.left?0:dx);
            default: return p+dx;
            }
        };
        const auto y=[&](LONG p,LONG target){
            if (dy<0) return blend(p,target,dy,client.cy-minimum.cy);
            if (id==IDC_FEATURE_TREE || id==IDC_MOD_LIST) return p+(p==box.top?0:split);
            if (id==IDC_MOD_DETAILS || id==IDC_FEATURE_DETAILS) return p+(p==box.top?split:dy);
            if (id==IDC_MARK_ON || id==IDC_MARK_OFF || id==IDC_MARK_MORE || id==IDC_MARK_CLEAR || id==IDC_MARK_COUNT)
                return p+split;
            return p+(box.top>=controls.at(IDC_REQUIREMENT).top?dy:0);
        };
        return {x(box.left,small.left),y(box.top,small.top),x(box.right,small.right),y(box.bottom,small.bottom)};
    }

    void arrange(HWND w,bool dynamic_only=false) const {
        for (const auto& [id,unused]:controls) {
            if (dynamic_only && id!=IDC_FEATURE_DETAILS && id!=IDC_FEATURE_TITLE) continue;
            auto box=position(w,id);
            if (manager && id==IDC_FEATURE_TITLE &&
                !(GetWindowLongPtrW(GetDlgItem(w,IDC_RESOLVE),GWL_STYLE)&WS_VISIBLE))
                box.right=position(w,IDC_FEATURE_TREE).right;
            if (manager && id==IDC_FEATURE_DETAILS) {
                if (GetWindowLongPtrW(GetDlgItem(w,IDC_MARK_ON),GWL_STYLE)&WS_VISIBLE)
                    box.top+=position(w,IDC_MARK_ON).bottom-position(w,IDC_FEATURE_TREE).bottom;
                if (GetWindowLongPtrW(GetDlgItem(w,IDC_REQUIREMENT),GWL_STYLE)&WS_VISIBLE)
                    box.bottom=position(w,IDC_REQUIREMENT).top;
            }
            MoveWindow(GetDlgItem(w,id),box.left-offset.x,box.top-offset.y,
                       box.right-box.left,box.bottom-box.top,TRUE);
        }
    }

    void resize(HWND w) {
        if (resizing || !minimum.cx || IsIconic(w)) return;
        resizing=true;
        // A newly visible scrollbar takes space from the other axis. Start
        // with both removed from the calculation to avoid sticky scrollbars.
        RECT area{};
        GetClientRect(w,&area);
        const auto style=GetWindowLongPtrW(w,GWL_STYLE);
        const auto sw=GetSystemMetrics(SM_CXVSCROLL),sh=GetSystemMetrics(SM_CYHSCROLL);
        auto width=area.right+((style&WS_VSCROLL)?sw:0);
        auto height=area.bottom+((style&WS_HSCROLL)?sh:0);
        const bool horizontal=width-(height<minimum.cy?sw:0)<minimum.cx;
        const bool vertical=height-(horizontal?sh:0)<minimum.cy;
        if (horizontal!=bool(style&WS_HSCROLL)) ShowScrollBar(w,SB_HORZ,horizontal);
        if (vertical!=bool(style&WS_VSCROLL)) ShowScrollBar(w,SB_VERT,vertical);
        GetClientRect(w,&area);
        content={std::max(minimum.cx,area.right),std::max(minimum.cy,area.bottom)};
        const auto axis=[&](int bar,LONG length,LONG page,LONG& pos) {
            pos=std::clamp(pos,0L,length-page);
            if (length>page) {
                SCROLLINFO info{sizeof(info),SIF_RANGE|SIF_PAGE|SIF_POS,0,length-1,static_cast<UINT>(page),pos};
                SetScrollInfo(w,bar,&info,TRUE);
            }
        };
        axis(SB_HORZ,content.cx,area.right,offset.x);
        axis(SB_VERT,content.cy,area.bottom,offset.y);
        arrange(w);
        resizing=false;
    }

    bool handle(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
        if (!minimum.cx || resizing) return false;
        if (msg==WM_GETMINMAXINFO) {
            auto& size=reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize;
            size={std::min(320L,minimum.cx)+frame.cx,std::min(200L,minimum.cy)+frame.cy};
            return true;
        }
        if (msg==WM_SIZE && wp!=SIZE_MINIMIZED) { resize(w); return true; }
        if (msg==WM_DISPLAYCHANGE || (msg==WM_SETTINGCHANGE && wp==SPI_SETWORKAREA) ||
            msg==WM_EXITSIZEMOVE) { fit(w); resize(w); return false; }
        if (msg!=reveal && msg!=WM_HSCROLL && msg!=WM_VSCROLL && msg!=WM_MOUSEWHEEL && msg!=WM_MOUSEHWHEEL)
            return false;
        RECT view{};
        GetClientRect(w,&view);
        if (view.right>=content.cx && view.bottom>=content.cy) return false;
        auto next=offset;
        if (msg==reveal) {
            const auto focused=GetFocus();
            if (!focused || GetParent(focused)!=w) return false;
            RECT item{};
            GetWindowRect(focused,&item);
            MapWindowPoints(nullptr,w,reinterpret_cast<POINT*>(&item),2);
            const auto adjust=[](LONG start,LONG stop,LONG page) {
                return start<0 || stop-start>page ? start:std::max(0L,stop-page);
            };
            next.x+=adjust(item.left,item.right,view.right);
            next.y+=adjust(item.top,item.bottom,view.bottom);
        } else {
            const bool wheel=msg==WM_MOUSEWHEEL || msg==WM_MOUSEHWHEEL;
            if (!wheel && lp) return false;
            const bool horizontal=msg==WM_HSCROLL || msg==WM_MOUSEHWHEEL ||
                (wheel && (view.bottom>=content.cy || (GET_KEYSTATE_WPARAM(wp)&MK_SHIFT)));
            auto& pos=horizontal?next.x:next.y;
            const auto page=horizontal?view.right:view.bottom;
            const auto step=units(w,0,0,10,12).bottom;
            if (wheel) pos+=MulDiv(GET_WHEEL_DELTA_WPARAM(wp),step*(msg==WM_MOUSEWHEEL?-3:3),WHEEL_DELTA);
            else switch (LOWORD(wp)) {
            case SB_TOP: pos=0; break;
            case SB_BOTTOM: pos=horizontal?content.cx:content.cy; break;
            case SB_LINEUP: pos-=step; break;
            case SB_LINEDOWN: pos+=step; break;
            case SB_PAGEUP: pos-=page; break;
            case SB_PAGEDOWN: pos+=page; break;
            case SB_THUMBTRACK: case SB_THUMBPOSITION: {
                SCROLLINFO info{sizeof(info),SIF_TRACKPOS};
                GetScrollInfo(w,horizontal?SB_HORZ:SB_VERT,&info);
                pos=info.nTrackPos;
                break;
            }
            default: return true;
            }
        }
        next.x=std::clamp(next.x,0L,std::max(0L,content.cx-view.right));
        next.y=std::clamp(next.y,0L,std::max(0L,content.cy-view.bottom));
        if (next.x!=offset.x || next.y!=offset.y) {
            offset=next;
            resize(w);
            RedrawWindow(w,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN);
        }
        return true;
    }
};
