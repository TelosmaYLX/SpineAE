#include "panel/popup.h"
#include "shared/text.h"
#include <algorithm>
#include <commctrl.h>
#include <windowsx.h>
#include <stdexcept>

namespace sae::ae::panel {
namespace theme {
int scaledDpi(int dpi) {
    DWORD percent=100,size=sizeof(percent);
    if (RegGetValueW(HKEY_CURRENT_USER,preferences,L"Zoom",RRF_RT_REG_DWORD,nullptr,&percent,&size) ||
        percent<80 || percent>150) percent=100;
    return MulDiv(dpi,percent,100);
}
void buffered(HWND w) {
    PAINTSTRUCT ps{};
    auto target=BeginPaint(w,&ps);
    RECT r{};GetClientRect(w,&r);
    auto dc=CreateCompatibleDC(target);
    auto bitmap=CreateCompatibleBitmap(target,r.right,r.bottom);
    if (dc && bitmap) {
        auto old=SelectObject(dc,bitmap);
        SendMessageW(w,WM_PRINTCLIENT,WPARAM(dc),PRF_CLIENT);
        BitBlt(target,0,0,r.right,r.bottom,dc,0,0,SRCCOPY);
        SelectObject(dc,old);
    } else SendMessageW(w,WM_PRINTCLIENT,WPARAM(target),PRF_CLIENT);
    DeleteObject(bitmap);DeleteDC(dc);EndPaint(w,&ps);
}
HFONT font(int dpi,int size,int weight) {
    return CreateFontW(-MulDiv(size,dpi,96),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
}
void box(HDC dc,RECT r,COLORREF fill,COLORREF edge,int radius) {
    auto brush=SelectObject(dc,GetStockObject(DC_BRUSH));
    auto pen=SelectObject(dc,GetStockObject(DC_PEN));
    SetDCBrushColor(dc,fill);SetDCPenColor(dc,edge);
    if (radius) RoundRect(dc,r.left,r.top,r.right,r.bottom,radius,radius);
    else Rectangle(dc,r.left,r.top,r.right,r.bottom);
    SelectObject(dc,pen);SelectObject(dc,brush);
}
void stroke(HDC dc,int x,int y,int u,int v,COLORREF color,int width) {
    auto pen=CreatePen(PS_SOLID,width,color);
    auto old=SelectObject(dc,pen);
    MoveToEx(dc,x,y,nullptr);LineTo(dc,u,v);
    SelectObject(dc,old);DeleteObject(pen);
}
void roundWindow(HWND w,int width,int height,int radius) {
    auto region=CreateRoundRectRgn(0,0,width+1,height+1,radius,radius);
    if (region && !SetWindowRgn(w,region,FALSE)) DeleteObject(region);
}
INT_PTR modal(HWND owner,DLGPROC proc,void* data) {
    struct { DLGTEMPLATE dlg; WORD menu,cls,title; } layout{};
    layout.dlg.style=WS_POPUP|DS_CENTER|WS_CLIPCHILDREN;
    auto result=DialogBoxIndirectParamW(GetModuleHandleW(nullptr),&layout.dlg,owner,proc,LPARAM(data));
    if (result<0) throw std::runtime_error(tr("无法打开 SpineAE 窗口","Cannot open SpineAE"));
    return result;
}
}

namespace {
struct Popup {
    const std::vector<Menu::Item>& rows;
    POINT anchor;
    bool alignRight;
    int minimum,above;
    HWND window{};
    HFONT face{};
    int dpi=96,width=0,height=0,scroll=0,active=-1,pressed=-1;
    std::vector<int> offset{0};
    std::wstring prefix;
    ULONGLONG typed=0;
    ~Popup() {DeleteObject(face);}
    int px(int n) const {return MulDiv(n,dpi,96);}
    bool available(int i) const {
        return i>=0 && i<int(rows.size()) && !(rows[i].flags&(MF_SEPARATOR|MF_DISABLED|MF_GRAYED));
    }
    int limit() const {return std::max(0,offset.back()+2*px(5)-height);}
    void select(int i,bool reveal) {
        if (reveal && i>=0) {
            scroll=std::min(scroll,offset[i]);
            scroll=std::max(scroll,offset[i+1]+2*px(5)-height);
        }
        active=i;
        InvalidateRect(window,nullptr,FALSE);
    }
    void init(HWND w,int scale=0) {
        window=w;
        offset.assign(1,0);scroll=0;
        DeleteObject(face);
        dpi=theme::scaledDpi(scale?scale:GetDpiForWindow(w));
        face=theme::font(dpi,13);
        MONITORINFO info{sizeof(info)};
        GetMonitorInfoW(MonitorFromPoint(anchor,MONITOR_DEFAULTTONEAREST),&info);
        auto area=info.rcWork;
        auto dc=GetDC(w);
        auto old=SelectObject(dc,face);
        int label=0,hint=0,checked=-1;
        for (int i=0;i<int(rows.size());++i) {
            auto& r=rows[i];
            auto split=r.label.find(L'\t');
            auto measure=[&](const std::wstring& str) {
                SIZE size{};GetTextExtentPoint32W(dc,str.c_str(),int(str.size()),&size);
                return int(size.cx);
            };
            label=std::max(label,measure(r.label.substr(0,split)));
            if (split!=std::wstring::npos) hint=std::max(hint,measure(r.label.substr(split+1))+px(28));
            offset.push_back(offset.back()+px((r.flags&MF_SEPARATOR)?9:26));
            if ((r.flags&MF_CHECKED) && checked<0) checked=i;
        }
        SelectObject(dc,old);ReleaseDC(w,dc);
        width=std::min<int>(area.right-area.left,std::max({minimum,px(148),label+hint+px(52)}));
        int below=area.bottom-anchor.y,over=anchor.y-above-area.top;
        height=std::min<int>(offset.back()+px(5)*2,area.bottom-area.top);
        if (height>below && above) height=std::min(height,std::max(below,over));
        int x=std::clamp<int>(anchor.x-(alignRight?width:0),area.left,area.right-width);
        int y=std::clamp<int>(below<height && over>=height?anchor.y-above-height:anchor.y,area.top,area.bottom-height);
        SetWindowPos(w,nullptr,x,y,width,height,SWP_NOZORDER);
        theme::roundWindow(w,width,height,px(9));
        if (checked>=0 && limit()) scroll=std::clamp(offset[checked]-height/2,0,limit());
        if (scale) return;
        SetWindowSubclass(w,keys,1,0);
        // Wait until the modal owner has finished deactivating before taking capture.
        PostMessageW(w,WM_APP+1,0,0);
    }
    static LRESULT CALLBACK keys(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR) {
        if (msg==WM_GETDLGCODE) return DLGC_WANTALLKEYS;
        return DefSubclassProc(w,msg,wp,lp);
    }
    void paint(HDC dc) {
        using namespace theme;
        auto saved=SaveDC(dc);
        SelectObject(dc,face);SetBkMode(dc,TRANSPARENT);
        box(dc,{0,0,width,height},surface,rim,px(9));
        IntersectClipRect(dc,1,px(4),width-1,height-px(4));
        int first=std::max(0,int(std::upper_bound(offset.begin(),offset.end(),scroll)-offset.begin())-1);
        for (int i=first;i<int(rows.size());++i) {
            auto& row=rows[i];
            int y=px(5)+offset[i]-scroll,bottom=px(5)+offset[i+1]-scroll,mid=(y+bottom)/2;
            if (y>height) break;
            if (row.flags&MF_SEPARATOR) {
                stroke(dc,px(12),mid,width-px(12),mid,rim);
                continue;
            }
            bool hot=i==active && available(i);
            if (hot) box(dc,{px(5),y,width-px(5),bottom},accent,accent,px(6));
            if (row.flags&MF_CHECKED) {
                auto color=hot?text:blue;
                stroke(dc,px(12),mid,px(15),mid+px(3),color,px(2));
                stroke(dc,px(15),mid+px(3),px(21),mid-px(4),color,px(2));
            }
            RECT bounds{px(30),y,width-px(16),bottom};
            auto split=row.label.find(L'\t');
            constexpr UINT format=DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS;
            if (split!=std::wstring::npos) {
                auto hint=row.label.c_str()+split+1;
                SetTextColor(dc,!available(i)?RGB(136,136,136):hot?text:muted);
                DrawTextW(dc,hint,-1,&bounds,format|DT_RIGHT);
                SIZE size{};GetTextExtentPoint32W(dc,hint,lstrlenW(hint),&size);
                bounds.right-=size.cx+px(18);
            }
            SetTextColor(dc,available(i)?text:row.id?RGB(136,136,136):muted);
            DrawTextW(dc,row.label.c_str(),split==std::wstring::npos?-1:int(split),&bounds,format);
        }
        if (limit()) {
            int span=height-2*px(6),size=std::max(px(14),MulDiv(span,span,offset.back()));
            int y=px(6)+MulDiv(scroll,span-size,limit());
            box(dc,{width-px(5),y,width-px(2),y+size},muted,muted,px(3));
        }
        RestoreDC(dc,saved);
    }
    int hit(int x,int y) const {
        if (x<0 || x>=width || y<0 || y>=height) return -1;
        return int(std::upper_bound(offset.begin(),offset.end(),y+scroll-px(5))-offset.begin())-1;
    }
    void finish(int id=0) {
        auto w=window;
        window=nullptr;
        if (GetCapture()==w) ReleaseCapture();
        EndDialog(w,id);
    }
    void key(int code) {
        if (code==VK_ESCAPE || code==VK_TAB) {finish();return;}
        if (code==VK_RETURN || code==VK_SPACE) {
            if (available(active)) finish(rows[active].id);
            return;
        }
        int step=code==VK_UP || code==VK_END || code==VK_PRIOR?-1:1;
        if (step>0 && code!=VK_DOWN && code!=VK_HOME && code!=VK_NEXT) return;
        int n=int(rows.size()),i=active;
        if (code==VK_HOME || code==VK_END || i<0) i=step>0?-1:n;
        else if (code==VK_PRIOR || code==VK_NEXT) i=std::clamp(i+step*(height/px(26)-1),-1,n);
        for (int j=0;j<n;++j) {
            i=(i+step+n)%n;
            if (available(i)) {select(i,true);break;}
        }
    }
    static INT_PTR CALLBACK proc(HWND w,UINT m,WPARAM wp,LPARAM lp) {
        auto p=reinterpret_cast<Popup*>(GetWindowLongPtrW(w,DWLP_USER));
        try {
            if (m==WM_INITDIALOG) {
                p=reinterpret_cast<Popup*>(lp);SetWindowLongPtrW(w,DWLP_USER,lp);
                p->init(w);return FALSE;
            }
            if (!p || !p->window) return FALSE;
            switch (m) {
            case WM_APP+1:
                SetFocus(w);SetCapture(w);
                SetCursor(LoadCursorW(nullptr,IDC_ARROW));return TRUE;
            case WM_DPICHANGED: p->init(w,HIWORD(wp));return TRUE;
            case WM_SETCURSOR:
                SetCursor(LoadCursorW(nullptr,IDC_ARROW));return TRUE;
            case WM_PAINT: {
                theme::buffered(w);return TRUE;
            }
            case WM_ERASEBKGND: return TRUE;
            case WM_PRINTCLIENT: p->paint(HDC(wp));return TRUE;
            case WM_MOUSEMOVE:case WM_LBUTTONDOWN:case WM_RBUTTONDOWN:case WM_LBUTTONUP:case WM_RBUTTONUP: {
                // Mouse capture suppresses normal WM_SETCURSOR updates.
                if (m==WM_MOUSEMOVE) SetCursor(LoadCursorW(nullptr,IDC_ARROW));
                int index=p->hit(GET_X_LPARAM(lp),GET_Y_LPARAM(lp));
                if (m==WM_LBUTTONDOWN || m==WM_RBUTTONDOWN) {
                    if (index<0) {p->finish();return TRUE;}
                    p->pressed=index;
                }
                if (m==WM_LBUTTONUP || m==WM_RBUTTONUP) {
                    if (p->available(index) && index==p->pressed) p->finish(p->rows[index].id);
                    p->pressed=-1;
                } else if (index!=p->active) p->select(index,false);
                return TRUE;
            }
            case WM_MOUSEWHEEL:
                p->scroll=std::clamp(p->scroll-MulDiv(GET_WHEEL_DELTA_WPARAM(wp),p->px(78),WHEEL_DELTA),0,p->limit());
                p->select(-1,false);return TRUE;
            case WM_KEYDOWN: p->key(int(wp));return TRUE;
            case WM_CHAR:
                if (wp>=32) {
                    auto now=GetTickCount64();
                    if (now-p->typed>850) p->prefix.clear();
                    p->typed=now;p->prefix+=wchar_t(wp);
                    for (int i=0;i<int(p->rows.size());++i)
                        if (p->available(i) && !_wcsnicmp(p->rows[i].label.c_str(),p->prefix.c_str(),p->prefix.size())) {
                            p->select(i,true);break;
                        }
                }
                return TRUE;
            case WM_COMMAND: if (LOWORD(wp)==IDOK) p->key(VK_RETURN);else p->finish();return TRUE;
            case WM_ACTIVATE: if (LOWORD(wp)==WA_INACTIVE) p->finish();break;
            case WM_CANCELMODE:case WM_CAPTURECHANGED:case WM_CLOSE:p->finish();return TRUE;
            }
        } catch (...) {EndDialog(w,-1);return TRUE;}
        return FALSE;
    }
};
}

void editMenu(HWND edit,LPARAM location) {
    POINT p{GET_X_LPARAM(location),GET_Y_LPARAM(location)};
    if (location==-1) {
        if (!GetCaretPos(&p)) p={0,0};
        p.y+=MulDiv(18,GetDpiForWindow(edit),96);
        ClientToScreen(edit,&p);
    }
    DWORD start=0,end=0;
    SendMessageW(edit,EM_GETSEL,WPARAM(&start),LPARAM(&end));
    bool fixed=(GetWindowLongW(edit,GWL_STYLE)&ES_READONLY)!=0;
    Menu menu;
    if (!fixed) {
        menu.add(SendMessageW(edit,EM_CANUNDO,0,0)?0:MF_GRAYED,WM_UNDO,tr(L"撤销\tCtrl+Z",L"Undo\tCtrl+Z"));
        menu.add(MF_SEPARATOR,0,nullptr);
        menu.add(start==end?MF_GRAYED:0,WM_CUT,tr(L"剪切\tCtrl+X",L"Cut\tCtrl+X"));
    }
    menu.add(start==end?MF_GRAYED:0,WM_COPY,tr(L"复制\tCtrl+C",L"Copy\tCtrl+C"));
    if (!fixed) {
        menu.add(IsClipboardFormatAvailable(CF_UNICODETEXT)?0:MF_GRAYED,WM_PASTE,tr(L"粘贴\tCtrl+V",L"Paste\tCtrl+V"));
        menu.add(start==end?MF_GRAYED:0,WM_CLEAR,tr(L"删除\tDel",L"Delete\tDel"));
    }
    menu.add(MF_SEPARATOR,0,nullptr);
    menu.add(GetWindowTextLengthW(edit)?0:MF_GRAYED,EM_SETSEL,tr(L"全选\tCtrl+A",L"Select all\tCtrl+A"));
    int result=menu.show(GetParent(edit),p);
    if (!IsWindow(edit)) return;
    SetFocus(edit);
    SendMessageW(edit,EM_SETSEL,start,end);
    if (result) SendMessageW(edit,result,0,result==EM_SETSEL?-1:0);
}

Menu Menu::choices(const std::vector<std::string>& names,int current) {
    Menu menu;
    for (size_t i=0;i<names.size();++i) menu.add(int(i)==current?MF_CHECKED:0,int(i)+1,wide(names[i]).c_str());
    return menu;
}
int Menu::show(HWND owner,POINT anchor,bool alignRight,int minWidth,int above) const {
    if (items.empty()) return 0;
    Popup menu{items,anchor,alignRight,minWidth,above};
    return int(theme::modal(owner,Popup::proc,&menu));
}

std::vector<std::string> chooseSkeletons(HWND parent,const std::vector<std::string>& names,bool allowAll) {
    if (names.size()<2) return names;
    auto menu=Menu::choices(names,-1);
    menu.items.insert(menu.items.begin(),{MF_GRAYED,0,tr(L"选择骨架",L"Choose skeleton")});
    int all=int(names.size())+1;
    if (allowAll) {
        menu.add(MF_SEPARATOR,0,nullptr);
        menu.add(0,all,tr(L"导入全部",L"Import all"));
    }
    POINT p{};GetCursorPos(&p);
    int id=menu.show(parent,p);
    if (allowAll && id==all) return names;
    if (id<=0 || id>=all) return {};
    return {names[id-1]};
}
}

// Implement the host's synchronous choice prompt without bringing the AE SDK into the UI.
namespace sae::ae {
int chooseItem(HWND owner,const std::vector<std::string>& names,int current) {
    auto menu=panel::Menu::choices(names,current);
    POINT p{};GetCursorPos(&p);
    return menu.show(owner,p)-1;
}
}
