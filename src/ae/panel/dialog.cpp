#include "panel/dialog.h"
#include "model/params.h"
#include "shared/text.h"
#include <commctrl.h>
#include <windowsx.h>
#include <algorithm>
#include <stdexcept>

namespace sae::ae::panel {
namespace {
constexpr int closeId=40;
std::wstring content(HWND w) {
    std::wstring s(GetWindowTextLengthW(w)+1,L'\0');
    s.resize(GetWindowTextW(w,s.data(),int(s.size())));
    return s;
}
void openChoice(HWND w) {
    Menu menu;
    int current=ComboBox_GetCurSel(w);
    for (int i=0;i<ComboBox_GetCount(w);++i) {
        std::wstring s(ComboBox_GetLBTextLen(w,i)+1,L'\0');
        ComboBox_GetLBText(w,i,s.data());
        menu.add(i==current?MF_CHECKED:0,i+1,s.c_str());
    }
    RECT r{};GetWindowRect(w,&r);
    auto owner=GetParent(w);
    int next=menu.show(owner,{r.left,r.bottom+2},false,r.right-r.left,r.bottom-r.top+4)-1;
    if (!IsWindow(w)) return;
    SetFocus(w);
    if (next<0 || next==current) return;
    ComboBox_SetCurSel(w,next);
    SendMessageW(owner,WM_COMMAND,MAKEWPARAM(GetDlgCtrlID(w),CBN_SELCHANGE),LPARAM(w));
}
}

Dialog::~Dialog() {
    DeleteObject(font);DeleteObject(heading);DeleteObject(background);
}
void Dialog::style(HWND w,Field type) {
    if (!SetWindowSubclass(w,field,UINT_PTR(type),DWORD_PTR(this))) throw std::runtime_error(tr("无法设置窗口样式","Cannot style window"));
}
HWND Dialog::add(const wchar_t* cls,int id,const std::wstring& name,DWORD flags,int x,int y,int width,int h) {
    auto child=CreateWindowExW(0,cls,name.c_str(),WS_CHILD|WS_VISIBLE|flags,px(x),px(header+y),
        px(width),px(h),window,HMENU(INT_PTR(id)),nullptr,nullptr);
    if (!child) throw std::runtime_error(tr("无法创建控件","Cannot create control"));
    SendMessageW(child,WM_SETFONT,WPARAM(font),TRUE);
    return child;
}
void Dialog::label(int id,const std::wstring& name,int x,int y,int width) {
    add(L"STATIC",id,name,SS_NOPREFIX|SS_CENTERIMAGE|SS_ENDELLIPSIS,x,y,width,25);
}
void Dialog::button(int id,const wchar_t* name,int x,int y,int width) {
    auto w=add(L"BUTTON",id,name,WS_TABSTOP|(id==IDOK?BS_DEFPUSHBUTTON:BS_PUSHBUTTON),x,y,width,29);
    style(w,Field::button);
}
HWND Dialog::combo(int id,int x,int y,int width) {
    auto w=add(L"COMBOBOX",id,L"",CBS_DROPDOWNLIST|WS_VSCROLL|WS_TABSTOP,x,y,width,255);
    style(w,Field::choice);
    SendMessageW(w,CB_SETITEMHEIGHT,-1,px(21));
    return w;
}
void Dialog::setup(HWND w,const wchar_t* caption,int width,int height) {
    window=w;title=caption;
    SetWindowTextW(w,caption);
    auto parent=GetWindow(w,GW_OWNER);
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(MonitorFromWindow(parent?parent:w,MONITOR_DEFAULTTONEAREST),&info);
    auto area=info.rcWork,owner=area;
    if (parent) GetWindowRect(parent,&owner);
    dpi=theme::scaledDpi(GetDpiForWindow(parent?parent:w));
    dpi=std::min({dpi,MulDiv(area.right-area.left,96,width),MulDiv(area.bottom-area.top,96,height+header)});
    font=theme::font(dpi,13);
    heading=theme::font(dpi,15,FW_SEMIBOLD);
    int cx=px(width),cy=px(height+header);
    int x=std::max(area.left,std::min(area.right-cx,(owner.left+owner.right-cx)/2));
    int y=std::max(area.top,std::min(area.bottom-cy,(owner.top+owner.bottom-cy)/2));
    SetWindowPos(w,nullptr,x,y,cx,cy,SWP_NOZORDER|SWP_NOACTIVATE);
    theme::roundWindow(w,cx,cy,px(12));
    style(add(L"BUTTON",closeId,tr(L"关闭",L"Close"),BS_PUSHBUTTON,width-42,7-header,30,30),Field::close);
}
void Dialog::draw(HDC dc) {
    using namespace theme;
    auto saved=SaveDC(dc);
    RECT r{};GetClientRect(window,&r);
    box(dc,r,surface,rim,px(12));
    box(dc,{0,0,r.right,px(header)},theme::title,rim,px(12));
    box(dc,{1,px(header-9),r.right-1,px(header)},theme::title,theme::title);
    stroke(dc,1,px(header)-1,r.right-1,px(header)-1,theme::field,1);
    SetBkMode(dc,TRANSPARENT);
    SelectObject(dc,heading);
    RECT label{px(20),0,r.right-px(53),px(header)};
    SetTextColor(dc,text);
    DrawTextW(dc,title.c_str(),-1,&label,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS);
    RestoreDC(dc,saved);
}
RECT Dialog::thumb() const {
    RECT r=rail;
    int h=r.bottom-r.top;
    int size=std::min(h-1,std::max(px(22),MulDiv(h,pageLines,pageLines+limit)));
    r.top+=MulDiv(first,h-size,limit);
    r.bottom=r.top+size;
    return r;
}
void Dialog::drawContent(HDC dc) {
    if (!limit) return;
    auto r=thumb();
    InflateRect(&r,-px(5),0);
    auto color=grab<0?RGB(112,112,112):theme::muted;
    theme::box(dc,r,color,color,px(6));
}
bool Dialog::input(UINT msg,WPARAM wp,LPARAM lp) {
    if (!limit) return false;
    if (msg==WM_MOUSEWHEEL) {
        wheel+=GET_WHEEL_DELTA_WPARAM(wp);
        scroll(first-wheel/WHEEL_DELTA);
        wheel%=WHEEL_DELTA;
        return true;
    }
    if (msg==WM_LBUTTONDOWN) {
        POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
        auto bar=thumb();
        if (!PtInRect(&rail,p)) return false;
        if (PtInRect(&bar,p)) {
            grab=p.y-bar.top;
            SetCapture(window);
            InvalidateRect(window,&rail,FALSE);
        } else scroll(first+(p.y<bar.top?-pageLines:pageLines));
        return true;
    }
    if (grab<0) return false;
    if (msg==WM_MOUSEMOVE) {
        auto bar=thumb();
        int travel=(rail.bottom-rail.top)-(bar.bottom-bar.top);
        scroll(MulDiv(GET_Y_LPARAM(lp)-grab-rail.top,limit,travel));
        return true;
    }
    if (msg==WM_LBUTTONUP || msg==WM_CAPTURECHANGED || msg==WM_CANCELMODE) {
        grab=-1;
        if (GetCapture()==window) ReleaseCapture();
        InvalidateRect(window,&rail,FALSE);
        return true;
    }
    return false;
}
void Dialog::drawField(HWND w,HDC dc,Field type) {
    using namespace theme;
    RECT r{};GetClientRect(w,&r);
    auto saved=SaveDC(dc);
    bool focus=GetFocus()==w,over=hot==w,primary=GetDlgCtrlID(w)==IDOK;
    bool pressed=type!=Field::choice && (SendMessageW(w,BM_GETSTATE,0,0)&BST_PUSHED);
    auto ink=IsWindowEnabled(w)?text:RGB(127,130,132);
    auto base=type==Field::close?theme::title:surface;
    box(dc,r,base,base);
    SetBkMode(dc,TRANSPARENT);SelectObject(dc,font);SetTextColor(dc,ink);
    int mid=r.bottom/2;
    auto name=content(w);
    UINT flags=DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS;
    if (type==Field::close) {
        if (over || pressed) box(dc,r,hover,hover,px(7));
        int c=r.right/2,t=px(5);
        stroke(dc,c-t,mid-t,c+t,mid+t,ink,px(1));
        stroke(dc,c-t,mid+t,c+t,mid-t,ink,px(1));
    } else if (type==Field::check) {
        int x=px(1),y=mid-px(7);
        bool checked=Button_GetCheck(w)==BST_CHECKED;
        box(dc,{x,y,x+px(14),y+px(14)},checked?accent:theme::field,
            focus || over?blue:checked?accent:RGB(120,120,120),px(4));
        if (checked) {
            stroke(dc,x+px(3),mid,x+px(6),mid+px(3),ink,px(2));
            stroke(dc,x+px(6),mid+px(3),x+px(11),mid-px(3),ink,px(2));
        }
        r.left=px(23);
        DrawTextW(dc,name.c_str(),-1,&r,flags);
    } else if (type==Field::radio) {
        int x=px(1),d=px(14),y=mid-d/2;
        bool checked=Button_GetCheck(w)==BST_CHECKED;
        box(dc,{x,y,x+d,y+d},checked?accent:theme::field,
            focus || over?blue:checked?accent:RGB(120,120,120),d);
        if (checked) {
            int inset=std::max(px(4),d/4);
            auto dot=IsWindowEnabled(w)?RGB(255,255,255):ink;
            box(dc,{x+inset,y+inset,x+d-inset,y+d-inset},dot,dot,d);
        }
        r.left=px(23);
        DrawTextW(dc,name.c_str(),-1,&r,flags);
    } else if (type==Field::choice) {
        box(dc,r,theme::field,focus?blue:over?muted:rim,px(7));
        int x=r.right-px(14),t=px(4);
        stroke(dc,x-t,mid-t/2,x,mid+t/2,ink,px(1));
        stroke(dc,x,mid+t/2,x+t,mid-t/2,ink,px(1));
        r.left=px(9);r.right=x-px(10);
        DrawTextW(dc,name.c_str(),-1,&r,flags);
    } else {
        auto color=primary?(pressed?RGB(27,88,146):over?RGB(43,126,199):accent):
                           (pressed?RGB(52,52,52):over?RGB(82,82,82):RGB(63,63,63));
        box(dc,r,color,focus?blue:primary?color:RGB(86,86,86),px(9));
        if (primary) SetTextColor(dc,RGB(255,255,255));
        DrawTextW(dc,name.c_str(),-1,&r,flags|DT_CENTER);
    }
    RestoreDC(dc,saved);
}
LRESULT CALLBACK Dialog::field(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR ref,DWORD_PTR data) {
    auto& d=*reinterpret_cast<Dialog*>(data);
    auto type=Field(ref);
    if (msg==WM_MOUSEWHEEL) return SendMessageW(d.window,msg,wp,lp);
    if (msg==WM_MOUSEMOVE && d.hot!=w) {
        d.hot=w;
        TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,w,0};TrackMouseEvent(&track);
        InvalidateRect(w,nullptr,FALSE);
    }
    if ((msg==WM_MOUSELEAVE || msg==WM_NCDESTROY) && d.hot==w) {
        d.hot=nullptr;InvalidateRect(w,nullptr,FALSE);
    }
    if (type==Field::choice && (msg==WM_LBUTTONDOWN || msg==WM_LBUTTONDBLCLK ||
        (msg==WM_KEYDOWN && (wp==VK_SPACE || wp==VK_F4)) ||
        (msg==WM_SYSKEYDOWN && wp==VK_DOWN) || (msg==CB_SHOWDROPDOWN && wp))) {
        try {SetFocus(w);openChoice(w);}
        catch (...) {EndDialog(d.window,-1);}
        return TRUE;
    }
    if (msg==WM_PAINT || msg==WM_PRINT || msg==WM_PRINTCLIENT) {
        PAINTSTRUCT paint{};
        auto dc=msg==WM_PAINT?BeginPaint(w,&paint):HDC(wp);
        d.drawField(w,dc,type);
        if (msg==WM_PAINT) EndPaint(w,&paint);
        return 0;
    }
    auto result=DefSubclassProc(w,msg,wp,lp);
    if (msg==CB_SETCURSEL || msg==WM_SETFOCUS || msg==WM_KILLFOCUS || msg==WM_ENABLE ||
        msg==BM_SETSTATE || msg==BM_SETCHECK || msg==WM_KEYDOWN || msg==WM_CHAR || msg==WM_MOUSEWHEEL)
        if (IsWindow(w)) InvalidateRect(w,nullptr,FALSE);
    return result;
}
INT_PTR Dialog::show(HWND owner) {return theme::modal(owner,proc,this);}
INT_PTR CALLBACK Dialog::proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    auto self=reinterpret_cast<Dialog*>(GetWindowLongPtrW(w,DWLP_USER));
    try {
        if (msg==WM_INITDIALOG) {
            self=reinterpret_cast<Dialog*>(lp);SetWindowLongPtrW(w,DWLP_USER,lp);
            self->init(w);
            return TRUE;
        }
        if (!self) return FALSE;
        if (msg==WM_DPICHANGED && self->font) {
            auto suggested=*reinterpret_cast<RECT*>(lp);
            int previous=self->dpi;
            self->dpi=theme::scaledDpi(HIWORD(wp));
            auto scale=[&](int value){return MulDiv(value,self->dpi,previous);};
            auto old=self->font;
            self->font=theme::font(self->dpi,13);
            DeleteObject(self->heading);self->heading=theme::font(self->dpi,15,FW_SEMIBOLD);
            for (auto child=GetWindow(w,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT)) {
                RECT r{};GetWindowRect(child,&r);MapWindowPoints(nullptr,w,reinterpret_cast<POINT*>(&r),2);
                SendMessageW(child,WM_SETFONT,WPARAM(self->font),FALSE);
                wchar_t type[32]{};GetClassNameW(child,type,32);
                if (!_wcsicmp(type,L"COMBOBOX")) SendMessageW(child,CB_SETITEMHEIGHT,-1,self->px(21));
                MoveWindow(child,scale(r.left),scale(r.top),scale(r.right-r.left),scale(r.bottom-r.top),FALSE);
            }
            DeleteObject(old);
            auto& rail=self->rail;
            rail={scale(rail.left),scale(rail.top),scale(rail.right),scale(rail.bottom)};
            int width=suggested.right-suggested.left,height=suggested.bottom-suggested.top;
            SetWindowPos(w,nullptr,suggested.left,suggested.top,width,height,SWP_NOZORDER|SWP_NOACTIVATE);
            theme::roundWindow(w,width,height,self->px(12));
            RedrawWindow(w,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
            return TRUE;
        }
        if (self->input(msg,wp,lp)) return TRUE;
        if (msg==WM_CONTEXTMENU && (HWND(wp)==GetDlgItem(w,50) || HWND(wp)==GetDlgItem(w,51))) {
            editMenu(HWND(wp),lp);return TRUE;
        }
        if (msg==WM_NCHITTEST) {
            POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};ScreenToClient(w,&p);
            RECT r{};GetClientRect(w,&r);
            if (p.y<self->px(header) && p.x<r.right-self->px(46)) {
                SetWindowLongPtrW(w,DWLP_MSGRESULT,HTCAPTION);
                return TRUE;
            }
        }
        if (msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(wp)==closeId)) {
            EndDialog(w,IDCANCEL);return TRUE;
        }
        if (msg==WM_COMMAND) { self->command(LOWORD(wp),HIWORD(wp));return TRUE; }
        if (msg==WM_ERASEBKGND) return TRUE;
        if (msg==WM_PAINT) {theme::buffered(w);return TRUE;}
        if (msg==WM_PRINTCLIENT) {
            self->draw(HDC(wp));self->drawContent(HDC(wp));
            return TRUE;
        }
        if (msg==WM_CTLCOLOREDIT) {
            SetTextColor(HDC(wp),theme::text);
            SetBkColor(HDC(wp),theme::field);
            SetDCBrushColor(HDC(wp),theme::field);
            return INT_PTR(GetStockObject(DC_BRUSH));
        }
        if (msg==WM_CTLCOLORDLG) return INT_PTR(self->background);
        if (msg==WM_CTLCOLORSTATIC || msg==WM_CTLCOLORBTN || msg==WM_CTLCOLORLISTBOX) {
            int id=GetDlgCtrlID(HWND(lp));
            SetTextColor(HDC(wp),id>=200 && id<300?theme::warning:id==10 || id==11?theme::muted:theme::text);
            SetBkColor(HDC(wp),theme::surface);
            return INT_PTR(self->background);
        }
    } catch (...) {EndDialog(w,-1);return TRUE;}
    return FALSE;
}

namespace {
struct Notice final : Dialog {
    const wchar_t* caption;
    std::wstring body;
    const wchar_t* action;
    bool confirm,report;
    Notice(const wchar_t* title,const std::wstring& text,const wchar_t* button=tr(L"确定",L"OK"),bool cancel=false,bool report=false)
        :caption(title),body(text),action(button),confirm(cancel),report(report) {}
    void init(HWND w) override {
        int width=report?510:430;
        int scale=theme::scaledDpi(GetDpiForWindow(w));
        auto dc=GetDC(w);
        auto face=theme::font(scale,13);
        auto old=SelectObject(dc,face);
        RECT bounds{0,0,MulDiv(width-46,scale,96),0};
        DrawTextW(dc,body.c_str(),-1,&bounds,DT_CALCRECT|DT_WORDBREAK|DT_NOPREFIX|DT_EDITCONTROL);
        SelectObject(dc,old);DeleteObject(face);ReleaseDC(w,dc);
        int h=std::clamp(MulDiv(bounds.bottom,96,scale)+6,26,290);
        setup(w,caption,width,h+90);
        for (size_t at=0;(at=body.find(L'\n',at))!=body.npos;at+=2) body.insert(at,1,L'\r');
        auto text=add(L"EDIT",50,body,ES_MULTILINE|ES_READONLY|ES_AUTOVSCROLL,20,17,width-40,h);
        SendMessageW(text,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,0);
        dc=GetDC(text);
        old=SelectObject(dc,font);
        TEXTMETRICW metrics{};
        GetTextMetricsW(dc,&metrics);
        SelectObject(dc,old);ReleaseDC(text,dc);
        pageLines=std::max<int>(1,px(h)/metrics.tmHeight);
        if (Edit_GetLineCount(text)>pageLines) {
            rail={px(width-36),px(header+17),px(width-20),px(header+17)+px(h)};
            SetWindowPos(text,nullptr,0,0,px(width-56),px(h),SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
            limit=Edit_GetLineCount(text)-pageLines;
        }
        SetWindowSubclass(text,[](HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR)->LRESULT {
            if (msg==WM_CONTEXTMENU) return SendMessageW(GetParent(w),msg,WPARAM(w),lp);
            if (msg==WM_MOUSEWHEEL) return SendMessageW(GetParent(w),msg,wp,lp);
            return DefSubclassProc(w,msg,wp,lp);
        },1,0);
        if (confirm) button(IDCANCEL,tr(L"取消",L"Cancel"),width-214,h+42,90);
        button(IDOK,action,width-114,h+42,94);
    }
    void scroll(int offset) override {
        SendDlgItemMessageW(window,50,EM_LINESCROLL,0,std::clamp(offset,0,limit)-first);
    }
    void command(int id,int event) override {
        if (id==50 && event==EN_VSCROLL) {
            first=Edit_GetFirstVisibleLine(GetDlgItem(window,50));
            InvalidateRect(window,&rail,FALSE);
        }
        if (id==IDCANCEL || id==IDOK) EndDialog(window,id);
    }
};
}
bool editLayerName(HWND owner,std::wstring& value) {
    struct Rename final:Dialog {
        std::wstring name;
        void init(HWND w) override {
            setup(w,tr(L"图层名称",L"Layer name"),340,104);
            auto edit=add(L"EDIT",50,name,ES_AUTOHSCROLL|WS_TABSTOP,20,18,300,23);
            SendMessageW(edit,EM_SETLIMITTEXT,128,0);
            SendMessageW(edit,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,MAKELPARAM(px(6),px(6)));
            SetWindowSubclass(edit,[](HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR)->LRESULT {
                if (msg==WM_CONTEXTMENU) {editMenu(w,lp);return 0;}
                return DefSubclassProc(w,msg,wp,lp);
            },1,0);
            button(IDCANCEL,tr(L"取消",L"Cancel"),132,58,88);button(IDOK,tr(L"确定",L"OK"),230,58,90);
        }
        void command(int id,int) override {
            if (id==IDCANCEL) EndDialog(window,id);
            if (id!=IDOK) return;
            name=content(GetDlgItem(window,50));
            auto first=name.find_first_not_of(L" \t");
            if (first==name.npos) return;
            name=name.substr(first,name.find_last_not_of(L" \t")-first+1);
            EndDialog(window,id);
        }
    } dialog;
    dialog.name=value;
    if (dialog.show(owner)!=IDOK) return false;
    value=dialog.name;return true;
}
bool confirmClear(HWND owner) {
    return Notice(tr(L"清除动画",L"Clear animation"),tr(L"清除当前图层的素材和编排？已烘焙的空对象将保留。",L"Remove the asset and clips from this layer? Baked nulls will stay."),tr(L"清除",L"Clear"),true).show(owner)==IDOK;
}
void missingSplit(HWND owner) {
    Notice(tr(L"缺少分层插槽",L"Missing slots"),tr(L"请选择新的插槽，或取消更新后先移除对应的分层。",L"Choose new slots or cancel and remove the affected splits first.")).show(owner);
}
void wrongJson(HWND owner) {
    Notice(tr(L"⚠ 导入动画失败",L"⚠ Animation import failed"),
           tr(L"当前 JSON 文件中未找到有效的 Spine 动画数据，可能选择了错误的文件。\n\n"
              L"请检查并重新选择 Spine 导出的骨架文件，或直接导入 .spine 工程文件。",
              L"No valid Spine animation data was found in this JSON file. You may have selected the wrong file.\n\n"
              L"Choose a skeleton file exported from Spine or import the .spine project directly."),
           tr(L"确定",L"OK"),false,true).show(owner);
}
void showError(HWND owner,const std::wstring& text) {
    Notice(tr(L"操作失败",L"Operation failed"),text).show(owner);
}
bool fileReport(HWND owner,const std::wstring& text,const wchar_t* action) {
    return Notice(tr(L"Spine 工程素材",L"Spine project assets"),text,action?action:tr(L"关闭",L"Close"),action!=nullptr,true).show(owner)==IDOK;
}
void textureReport(HWND owner,const std::wstring& text) {
    Notice(wide(labels::textureReport()).c_str(),text,tr(L"关闭",L"Close"),false,true).show(owner);
}
namespace {
const wchar_t* modeHint(int primary) {
    switch (primary) {
    case 0: return tr(L"贴入原附件网格与轮廓，适合同尺寸重绘",L"Fits into the original mesh and outline");
    case 1: return tr(L"按新图尺寸刚性跟随，适合武器、饰品，可超出原轮廓",L"Rigidly follows at the new image size, great for props");
    default: return tr(L"保持新图尺寸并跟随原网格弯曲，适合飘带、披风",L"Preserves image size while bending smoothly with the mesh");
    }
}
}
std::wstring textureLayerLabel(int number,const std::wstring& name) {
    return std::to_wstring(number)+L". "+name;
}
SlotTextureResult editSlotTexture(HWND owner,const SlotTextureInfo& info,const PickTextureFile& pickFile) {
    constexpr int restoreId=66;
    struct Editor final : Dialog {
        const SlotTextureInfo& info;
        const PickTextureFile& pickFile;
        SlotTextureResult result{};
        bool useComp=false,modeTouched=false,hasPlaceholder=false;
        int importIndex=-1;
        fs::path importPath;
        Editor(const SlotTextureInfo& i,const PickTextureFile& pick):info(i),pickFile(pick) {}
        int primaryForMode(int mode) const {
            return mode==SA_FREE?1:mode==SA_ADAPTIVE?2:0;
        }
        int currentTextureMode() const {
            int primary=int(SendDlgItemMessageW(window,61,CB_GETCURSEL,0,0));
            if (primary==1) return SA_FREE;
            if (primary==2) return SA_ADAPTIVE;
            return IsDlgButtonChecked(window,67)==BST_CHECKED?SA_TRIMMED:SA_INHERIT;
        }
        void applyMode(int mode) {
            int primary=primaryForMode(mode);
            SendDlgItemMessageW(window,61,CB_SETCURSEL,primary,0);
            CheckDlgButton(window,67,mode==SA_TRIMMED?BST_CHECKED:BST_UNCHECKED);
            syncModeUi();
        }
        void syncModeUi() {
            int primary=int(SendDlgItemMessageW(window,61,CB_GETCURSEL,0,0));
            SetDlgItemTextW(window,11,modeHint(primary));
            ShowWindow(GetDlgItem(window,67),primary==0?SW_SHOWNA:SW_HIDE);
            InvalidateRect(GetDlgItem(window,61),nullptr,FALSE);
            InvalidateRect(GetDlgItem(window,11),nullptr,TRUE);
        }
        int smartLayerMode() const {
            int sel=int(SendDlgItemMessageW(window,60,CB_GETCURSEL,0,0));
            if (!hasPlaceholder && sel>=0 && size_t(sel)<info.candidates.size()) {
                const auto& c=info.candidates[size_t(sel)];
                if (info.origWidth>0 && info.origHeight>0 && c.width==info.origWidth && c.height==info.origHeight)
                    return SA_INHERIT;
            }
            return SA_FREE;
        }
        void syncHideCheck() {
            int sel=int(SendDlgItemMessageW(window,60,CB_GETCURSEL,0,0));
            bool hide=true;
            if (!hasPlaceholder && sel>=0 && size_t(sel)<info.candidates.size()) {
                const auto& c=info.candidates[size_t(sel)];
                if (c.id==info.currentLayer && c.visible) hide=false;
            }
            CheckDlgButton(window,62,hide?BST_CHECKED:BST_UNCHECKED);
            InvalidateRect(GetDlgItem(window,62),nullptr,FALSE);
        }
        void syncSourceUi() {
            CheckDlgButton(window,70,useComp?BST_UNCHECKED:BST_CHECKED);
            CheckDlgButton(window,71,useComp?BST_CHECKED:BST_UNCHECKED);
            for (int id:{12,60,62}) ShowWindow(GetDlgItem(window,id),useComp?SW_HIDE:SW_SHOWNA);
            ShowWindow(GetDlgItem(window,65),(!useComp && pickFile)?SW_SHOWNA:SW_HIDE);
            for (int id:{15,50,16,51,17,63,64}) ShowWindow(GetDlgItem(window,id),useComp?SW_SHOWNA:SW_HIDE);
            SetDlgItemTextW(window,IDOK,useComp?tr(L"创建",L"Create"):tr(L"应用",L"Apply"));
            bool canSubmit=useComp || !hasPlaceholder;
            EnableWindow(GetDlgItem(window,IDOK),canSubmit);
            if (!modeTouched && !info.hasReplacement)
                applyMode(useComp?SA_INHERIT:smartLayerMode());
            RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
        }
        void init(HWND w) override {
            setup(w,labels::textureReplacement(info.hasReplacement),456,246);
            label(18,tr(L"贴图来源",L"Source"),20,14,76);
            auto radio=[&](int id,const wchar_t* text,int x,int width) {
                auto ctl=add(L"BUTTON",id,text,WS_TABSTOP|BS_RADIOBUTTON,x,14,width,25);
                style(ctl,Field::radio);
                return ctl;
            };
            radio(70,tr(L"合成图层",L"Comp layer"),102,116);
            radio(71,tr(L"新建替换合成",L"New comp"),226,144);

            label(12,tr(L"替换图层",L"Layer"),20,46,76);
            auto layers=combo(60,102,46,pickFile?232:334);
            auto importBtn=add(L"BUTTON",65,tr(L"导入图片",L"Import"),WS_TABSTOP|BS_PUSHBUTTON,342,46,94,25);
            style(importBtn,Field::button);
            if (info.candidates.empty()) {
                hasPlaceholder=true;
                SendMessageW(layers,CB_ADDSTRING,0,LPARAM(tr(L"当前合成没有可用图层",L"No available layers in this comp")));
                SendMessageW(layers,CB_SETCURSEL,0,0);
                EnableWindow(layers,FALSE);
            } else {
                int active=0;
                for (size_t i=0;i<info.candidates.size();++i) {
                    const auto& c=info.candidates[i];
                    auto text=textureLayerLabel(c.layerNumber,c.name);
                    SendMessageW(layers,CB_ADDSTRING,0,LPARAM(text.c_str()));
                    if (c.id==info.currentLayer) active=int(i);
                }
                SendMessageW(layers,CB_SETCURSEL,active,0);
            }
            auto hide=add(L"BUTTON",62,tr(L"隐藏所选图层",L"Hide selected layer in comp"),
                          WS_TABSTOP|BS_AUTOCHECKBOX,102,77,334,25);
            style(hide,Field::check);
            syncHideCheck();

            label(15,tr(L"合成尺寸",L"Size"),20,46,76);
            int defW=info.origWidth>=4?info.origWidth:512;
            int defH=info.origHeight>=4?info.origHeight:512;
            auto edit=[&](int id,int value,int x) {
                auto e=add(L"EDIT",id,std::to_wstring(value),ES_NUMBER|ES_AUTOHSCROLL|WS_TABSTOP,x,47,88,23);
                SendMessageW(e,EM_SETLIMITTEXT,5,0);
                SendMessageW(e,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,MAKELPARAM(px(6),px(6)));
                return e;
            };
            edit(50,defW,102);
            label(16,L"×",196,46,16);
            edit(51,defH,214);
            label(17,L"px",308,46,36);
            auto ref=add(L"BUTTON",63,tr(L"加入原图参考层",L"Include reference art"),
                         WS_TABSTOP|BS_AUTOCHECKBOX,102,77,164,25);
            style(ref,Field::check);
            bool hasRef=!info.regionName.empty();
            CheckDlgButton(w,63,hasRef?BST_CHECKED:BST_UNCHECKED);
            if (!hasRef) EnableWindow(ref,FALSE);
            auto open=add(L"BUTTON",64,tr(L"创建后打开合成",L"Open comp"),
                          WS_TABSTOP|BS_AUTOCHECKBOX,272,77,164,25);
            style(open,Field::check);
            CheckDlgButton(w,64,BST_CHECKED);

            label(13,tr(L"替换模式",L"Mode"),20,112,76);
            auto mode=combo(61,102,112,334);
            SendMessageW(mode,CB_ADDSTRING,0,LPARAM(tr(L"继承原网格",L"Inherit mesh")));
            SendMessageW(mode,CB_ADDSTRING,0,LPARAM(tr(L"自由替换",L"Free")));
            SendMessageW(mode,CB_ADDSTRING,0,LPARAM(tr(L"自适应网格",L"Adaptive mesh")));
            add(L"STATIC",11,L"",SS_NOPREFIX|SS_CENTERIMAGE|SS_ENDELLIPSIS,102,141,334,22);
            auto trimmed=add(L"BUTTON",67,tr(L"按裁剪边界贴合",L"Fit to trimmed bounds"),
                             WS_TABSTOP|BS_AUTOCHECKBOX,102,165,334,24);
            style(trimmed,Field::check);

            if (info.hasReplacement) button(restoreId,labels::restoreTexture(),20,200,104);
            button(IDCANCEL,tr(L"取消",L"Cancel"),250,200,86);
            button(IDOK,tr(L"应用",L"Apply"),344,200,92);

            useComp=info.candidates.empty() && !info.currentLayer;
            applyMode(info.hasReplacement?info.currentMode:(useComp?SA_INHERIT:smartLayerMode()));
            syncSourceUi();
        }
        void command(int id,int event) override {
            if (event==CBN_SELCHANGE || event==CBN_CLOSEUP) InvalidateRect(GetDlgItem(window,id),nullptr,FALSE);
            if ((id==70 || id==71) && event==BN_CLICKED) {
                bool next=id==71;
                if (useComp!=next) { useComp=next; syncSourceUi(); }
                return;
            }
            if (id==60 && event==CBN_SELCHANGE) {
                syncHideCheck();
                if (!modeTouched && !info.hasReplacement) applyMode(smartLayerMode());
                return;
            }
            if (id==61 && event==CBN_SELCHANGE) {
                modeTouched=true;
                syncModeUi();
                return;
            }
            if (id==67 && event==BN_CLICKED) {
                modeTouched=true;
                return;
            }
            if (id==65 && event==BN_CLICKED && pickFile) {
                auto picked=pickFile(window);
                if (picked.empty()) return;
                importPath=std::move(picked);
                auto layers=GetDlgItem(window,60);
                if (hasPlaceholder) {
                    SendMessageW(layers,CB_RESETCONTENT,0,0);
                    hasPlaceholder=false;
                }
                auto text=tr(L"[导入] ",L"[Import] ")+importPath.filename().wstring();
                if (importIndex>=0) SendMessageW(layers,CB_DELETESTRING,importIndex,0);
                importIndex=int(SendMessageW(layers,CB_ADDSTRING,0,LPARAM(text.c_str())));
                EnableWindow(layers,TRUE);
                SendMessageW(layers,CB_SETCURSEL,importIndex,0);
                CheckDlgButton(window,62,BST_CHECKED);
                if (!modeTouched && !info.hasReplacement) applyMode(SA_FREE);
                EnableWindow(GetDlgItem(window,IDOK),TRUE);
                InvalidateRect(layers,nullptr,FALSE);
                InvalidateRect(GetDlgItem(window,62),nullptr,FALSE);
                return;
            }
            if (id==restoreId && event==BN_CLICKED) {
                result.action=SlotTextureAction::restore;
                EndDialog(window,restoreId);
                return;
            }
            if (id==IDCANCEL) { EndDialog(window,IDCANCEL); return; }
            if (id!=IDOK) return;
            result.textureMode=currentTextureMode();
            if (useComp) {
                auto parse=[&](int ctrl,int& value)->bool {
                    auto s=content(GetDlgItem(window,ctrl));
                    wchar_t* end=nullptr;
                    long v=std::wcstol(s.c_str(),&end,10);
                    if (end==s.c_str() || *end || v<4 || v>30000) {
                        SetFocus(GetDlgItem(window,ctrl));
                        return false;
                    }
                    value=int(v);
                    return true;
                };
                if (!parse(50,result.width) || !parse(51,result.height)) return;
                result.action=SlotTextureAction::createComp;
                result.includeReference=!info.regionName.empty() && IsDlgButtonChecked(window,63)==BST_CHECKED;
                result.openComp=IsDlgButtonChecked(window,64)==BST_CHECKED;
                EndDialog(window,IDOK);
                return;
            }
            if (hasPlaceholder) return;
            int sel=int(SendDlgItemMessageW(window,60,CB_GETCURSEL,0,0));
            result.hideLayer=IsDlgButtonChecked(window,62)==BST_CHECKED;
            if (importIndex>=0 && sel==importIndex && !importPath.empty()) {
                result.action=SlotTextureAction::importFile;
                result.importPath=importPath;
                EndDialog(window,IDOK);
                return;
            }
            if (sel<0 || size_t(sel)>=info.candidates.size()) return;
            result.action=SlotTextureAction::bindLayer;
            result.layerId=info.candidates[size_t(sel)].id;
            EndDialog(window,IDOK);
        }
    } dialog(info,pickFile);
    auto code=dialog.show(owner);
    if (code!=IDOK && code!=restoreId) return {};
    return dialog.result;
}
}
