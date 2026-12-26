#include "panel/view.h"
#include "panel/drawing.h"
#include <algorithm>

namespace sae::ae::panel {
void View::openEditor() {
    if (!container || !root || !animating() || dragState.kind!=Gesture::none) return;
    hideClipTip();
    SetFocus(get(List));timelineKeys=true;
    MONITORINFO monitor{sizeof(monitor)};
    if (!GetMonitorInfoW(MonitorFromWindow(container,MONITOR_DEFAULTTONEAREST),&monitor)) return;
    auto work=monitor.rcWork;
    int w=work.right-work.left,h=work.bottom-work.top;
    RECT dock{};
    GetClientRect(container,&dock);
    int width=std::min(w,std::max<int>(px(1024),dock.right+px(240)));
    int height=std::min(h,px(480));

    // Keep one live view and one controller while AE owns the original dock.
    WNDCLASSW cls{};
    cls.lpszClassName=L"SpineAE.Timeline";
    cls.hInstance=GetModuleHandleW(nullptr);
    cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    cls.lpfnWndProc=DefWindowProcW;
    RegisterClassW(&cls);
    auto title=std::wstring(L"SpineAE · ")+labels::floatingTimeline();
    editor=CreateWindowExW(WS_EX_TOOLWINDOW,cls.lpszClassName,title.c_str(),
                           WS_POPUP|WS_CAPTION|WS_THICKFRAME|WS_SYSMENU|WS_MAXIMIZEBOX|WS_CLIPCHILDREN,
                           work.left+(w-width)/2,work.top+(h-height)/2,width,height,
                           GetAncestor(container,GA_ROOT),nullptr,cls.hInstance,nullptr);
    dockHint=CreateWindowExW(0,cls.lpszClassName,L"",WS_CHILD,0,0,dock.right,dock.bottom,
                             container,nullptr,cls.hInstance,nullptr);
    if (!editor || !dockHint || !SetWindowSubclass(editor,relay,UINT_PTR(this),DWORD_PTR(this)) ||
        !SetWindowSubclass(dockHint,relay,UINT_PTR(this),DWORD_PTR(this)) || !SetParent(root,editor)) {
        if (editor) DestroyWindow(editor);
        if (dockHint) DestroyWindow(dockHint);
        editor=dockHint=nullptr;
        message(tr("无法打开浮动时间轴","Could not open the floating timeline"));
        return;
    }
    resize();
    ShowWindow(dockHint,SW_SHOWNA);
    if (IsWindowVisible(container)) ShowWindow(editor,SW_SHOW);
    SetFocus(get(List));timelineKeys=true;
}

void View::dockEditor() {
    if (!editor || !container || !root) return;
    hideClipTip();
    if (dragState.kind!=Gesture::none) ReleaseCapture();
    SetFocus(get(List));timelineKeys=true;
    if (!SetParent(root,container)) return;
    DestroyWindow(dockHint);
    DestroyWindow(editor);
    resize();
    SetFocus(get(List));timelineKeys=true;
}

LRESULT View::editorInput(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_ERASEBKGND) return 1;
    if (hwnd==dockHint) {
        if (msg==WM_LBUTTONDOWN) { dockEditor();return 0; }
        if (msg==WM_SETCURSOR) { SetCursor(LoadCursorW(nullptr,IDC_HAND));return TRUE; }
        if (msg==WM_PAINT) {
            PAINTSTRUCT ps{};
            HDC dc=BeginPaint(hwnd,&ps);
            RECT r{};GetClientRect(hwnd,&r);
            fill(dc,r,background);
            int mid=r.bottom/2;
            text(dc,std::wstring(labels::floatingTimeline())+tr(L"已打开",L" is open"),{0,mid-px(24),r.right,mid},gray(205),DT_CENTER);
            text(dc,tr(L"点击返回停靠面板",L"Click to dock"),{0,mid,r.right,mid+px(24)},blue,DT_CENTER);
            EndPaint(hwnd,&ps);
            return 0;
        }
    } else {
        if (msg==WM_CLOSE) { dockEditor();return 0; }
        if (msg==WM_SIZE && w!=SIZE_MINIMIZED) { resize();return 0; }
        if (msg==WM_GETMINMAXINFO) {
            auto& limits=*reinterpret_cast<MINMAXINFO*>(l);
            int scale=GetDpiForWindow(hwnd);
            limits.ptMinTrackSize={MulDiv(540,scale,96),MulDiv(390,scale,96)};
            return 0;
        }
        if (msg==WM_DPICHANGED) {
            auto r=*reinterpret_cast<RECT*>(l);
            SetWindowPos(hwnd,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
            return 0;
        }
    }
    return DefSubclassProc(hwnd,msg,w,l);
}
}
