#include <windows.h>
#include <commctrl.h>
#include <windowsx.h>
#include <algorithm>
#include <cstdio>
#include <map>
#include "launcher/manager_resource.h"
#include "launcher/manager_layout.hpp"

namespace {
INT_PTR CALLBACK dialog(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    auto* layout=reinterpret_cast<Layout*>(GetWindowLongPtrW(w,DWLP_USER));
    if (msg==WM_INITDIALOG) {
        SetWindowLongPtrW(w,DWLP_USER,lp);
        reinterpret_cast<Layout*>(lp)->capture(w);
        return TRUE;
    }
    return layout && layout->handle(w,msg,wp,lp);
}

RECT bounds(HWND w,int id) {
    RECT r{};
    GetWindowRect(GetDlgItem(w,id),&r);
    MapWindowPoints(nullptr,w,reinterpret_cast<POINT*>(&r),2);
    return r;
}

bool check(HWND w,const Layout& layout) {
    std::map<int,RECT> visible;
    for (const auto& [id,original]:layout.controls) {
        if (!(GetWindowLongPtrW(GetDlgItem(w,id),GWL_STYLE)&WS_VISIBLE)) continue;
        auto r=bounds(w,id);
        OffsetRect(&r,layout.offset.x,layout.offset.y);
        if (IsRectEmpty(&r) || r.left<0 || r.top<0 || r.right>layout.content.cx || r.bottom>layout.content.cy) {
            std::printf("Control %d outside content\n",id);
            return false;
        }
        for (const auto& [other,box]:visible) {
            RECT overlap{};
            if (IntersectRect(&overlap,&r,&box) && overlap.right-overlap.left>1 && overlap.bottom-overlap.top>1) {
                std::printf("Overlap %d and %d\n",id,other);
                return false;
            }
        }
        visible[id]=r;
    }
    return visible.contains(IDOK);
}

bool run(int resource) {
    Layout layout;
    HWND w=CreateDialogParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(resource),nullptr,dialog,
                              reinterpret_cast<LPARAM>(&layout));
    if (!w) return false;
    const auto resize=[&](LONG width,LONG height) {
        return SetWindowPos(w,nullptr,0,0,width+layout.frame.cx,height+layout.frame.cy,
                            SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOZORDER);
    };
    bool ok=true;
    if (layout.manager) ShowWindow(GetDlgItem(w,IDC_NOTICE),SW_HIDE);
    for (const auto size:{layout.minimum,SIZE{(layout.minimum.cx+layout.client.cx)/2,
                                               (layout.minimum.cy+layout.client.cy)/2},layout.client}) {
        ok=ok && resize(size.cx,size.cy) && check(w,layout);
        if (layout.manager) {
            ok=ok && bounds(w,IDC_FEATURE_TITLE).right==bounds(w,IDC_FEATURE_TREE).right;
            for (int id:{IDC_RESOLVE,IDC_REQUIREMENT}) ShowWindow(GetDlgItem(w,id),SW_SHOWNA);
            layout.arrange(w,true);
            ok=ok && check(w,layout);
            for (int id:{IDC_RESOLVE,IDC_REQUIREMENT}) ShowWindow(GetDlgItem(w,id),SW_HIDE);
        }
    }
    if (layout.manager) {
        ok=ok && resize(350,225);
        SendMessageW(w,WM_VSCROLL,SB_BOTTOM,0);
        SendMessageW(w,WM_HSCROLL,SB_BOTTOM,0);
        RECT view{};
        GetClientRect(w,&view);
        const auto play=bounds(w,IDC_PLAY_MENU);
        ok=ok && layout.offset.x>0 && layout.offset.y>0 && play.right<=view.right && play.bottom<=view.bottom &&
           check(w,layout) && resize(layout.minimum.cx,layout.minimum.cy) &&
           !layout.offset.x && !layout.offset.y && !(GetWindowLongPtrW(w,GWL_STYLE)&(WS_HSCROLL|WS_VSCROLL));
    }
    DestroyWindow(w);
    return ok;
}
}

int main() {
    INITCOMMONCONTROLSEX init{sizeof(init),ICC_TREEVIEW_CLASSES};
    if (!InitCommonControlsEx(&init)) return 1;
    for (int id:{IDD_MANAGER,IDD_REPORT,IDD_NAME,IDD_TRUST,IDD_COUNTDOWN}) {
        if (!run(id)) {
            std::printf("Layout failed for dialog %d\n",id);
            return 1;
        }
    }
    return 0;
}
