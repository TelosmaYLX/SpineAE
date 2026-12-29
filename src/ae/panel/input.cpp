#include "panel/view.h"
#include "panel/popup.h"
#include "model/params.h"
#include "shared/text.h"
#include <windowsx.h>
#include <shellapi.h>
#include <algorithm>
#include <cmath>

namespace sae::ae::panel {
int View::rowAt(POINT client,RECT* bounds) const {
    auto list=get(List);
    auto hit=SendMessageW(list,LB_ITEMFROMPOINT,0,MAKELPARAM(client.x,client.y));
    int row=LOWORD(hit);
    if (HIWORD(hit) || row>=int(visible.size())) return -1;
    // LB_ITEMFROMPOINT returns the nearest row even below the last item.
    RECT rect{};
    SendMessageW(list,LB_GETITEMRECT,row,LPARAM(&rect));
    if (!PtInRect(&rect,client)) return -1;
    if (bounds) *bounds=rect;
    return row;
}
int View::contextRow(POINT& screen) const {
    auto list=get(List);
    if (screen.x!=-1 || screen.y!=-1) {
        auto client=screen;
        ScreenToClient(list,&client);
        return rowAt(client);
    }
    int row=int(SendMessageW(list,LB_GETCURSEL,0,0));
    RECT rect{};
    if (row>=0) SendMessageW(list,LB_GETITEMRECT,row,LPARAM(&rect));
    screen={px(42),rect.bottom};
    ClientToScreen(list,&screen);
    return row<int(visible.size())?row:-1;
}
int View::hoveredRow() const {
    if (!listMouse || GetCapture()) return -1;
    auto bar=scroll();
    if (bar.maxTop && GET_X_LPARAM(*listMouse)>=bar.thumb.left-px(2)) return -1;
    return rowAt({GET_X_LPARAM(*listMouse),GET_Y_LPARAM(*listMouse)});
}

void View::invalidateRow(int index) const {
    auto list=get(List);
    RECT r{};
    if (index>=0 && SendMessageW(list,LB_GETITEMRECT,index,LPARAM(&r))!=LB_ERR)
        InvalidateRect(list,&r,false);
}

GuideHover View::hoveredGuide() const {
    int index=hoveredRow();
    if (index<0 || !guidePage()) return {};
    auto& row=data[visible[index].index];
    if (constraintPage() && row.parent>=0) return {{},{},state.drivenBones({{row.kind,row.target.name}})};
    if (row.pin()) return {row.target,{}};
    if (row.kind==Node::slot) return {{},row.target.name};
    return {};
}

View::Scroll View::scroll() const {
    RECT r{};GetClientRect(get(List),&r);
    int page=std::max(1,int(r.bottom)/rowHeight()),height=r.bottom-px(10);
    int count=int(visible.size());
    if (count<=page || height<=px(16)) return {};
    int size=std::max(px(16),MulDiv(height,page,count)),travel=height-size;
    int top=px(5)+MulDiv(int(SendMessageW(get(List),LB_GETTOPINDEX,0,0)),travel,count-page);
    return {count-page,travel,{r.right-px(6),top,r.right-px(2),top+size}};
}
void View::scrollTo(int top) {
    if (clipTip.hwnd==get(List)) hideClipTip();
    SendMessageW(get(List),LB_SETTOPINDEX,std::clamp(top,0,scroll().maxTop),0);
}
LRESULT CALLBACK View::relay(HWND hwnd,UINT msg,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data) {
    auto self=reinterpret_cast<View*>(data);
    if (msg==WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd,relay,id);
        if (hwnd==self->container) self->container=nullptr;
        if (hwnd==self->root) self->root=nullptr;
        if (hwnd==self->editor) self->editor=nullptr;
        if (hwnd==self->dockHint) self->dockHint=nullptr;
    }
    try { return self->handle(hwnd,msg,w,l); }
    catch (const std::exception& e) { self->message(e.what());return 0; }
}
void View::hideClipTip() {
    for (int index:clipEndRows) invalidateRow(index);
    clipEndRows.clear();
    if (tipTrack<0) return;
    tipTrack=-1;
    SendMessageW(tips,TTM_DELTOOLW,0,LPARAM(&clipTip));
}
void View::hoverClip(WPARAM w,LPARAM l) {
    POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
    if (tipTrack<0 || !PtInRect(&clipTip.rect,p)) {
        hideClipTip();
        RECT rect{};
        std::wstring text;
        int n=trackAt(p);
        if (n>=0 && currentLane().end>currentLane().start) {
            // Follow painted pixels exactly, even for one-pixel clips beside a trim target.
            int i=clipAt(p.x,n,0);
            if (i<0) return;
            auto& clips=state.lanes[n].clips;
            auto& clip=clips[i];
            text=wide(clip.name);
            if (state.missingAction(clip.name)) text+=tr(L"  （缺失，Alt 拖入动画替换）",L"  (Missing, Alt+drag to replace)");
            else if (clip.range.in>1e-6 || std::abs(clip.range.rate-1.)>1e-5 || clip.range.fadeOut>1e-6) {
                if (clip.range.in>1e-6) text+=tr(L"  裁入 ",L"  Trim ")+formatTime(clip.range.in);
                if (std::abs(clip.range.rate-1.)>1e-5) {
                    wchar_t buf[32]{};
                    std::swprintf(buf,std::size(buf),L"  %ls %.4g%%",labels::animationSpeed(),clip.range.rate*100);
                    text+=buf;
                }
                if (clip.range.fadeOut>1e-6) text+=tr(L"  淡出 ",L"  Fade ")+formatTime(clip.range.fadeOut);
            }
            rect=strip(n);
            rect.left=timeX(clip.at);
            rect.right=timeX(shownEnd(n,i));
            if (i+1<int(clips.size())) rect.right=std::min(rect.right,LONG(timeX(clips[i+1].at)));
        } else if (state.rig) {
            RECT client{};GetClientRect(root,&client);
            int y=client.bottom-footerHeight(),row=propertyTop();
            int r1t=y+px(row),r1b=y+px(row+23);
            int r2t=inlineFields?r1t:y+px(row+24),r2b=inlineFields?r1b:y+px(row+47);
            const RECT boxes[]={
                {px(narrow?5:8),r1t,mixLabel(),r1b},
                {mixLabel(),r1t,std::min<int>(client.right,mixLeft()+mixWidth()+px(12)),r1b},
                {inLabelX(),r2t,rateLabelX(),r2b},
                {rateLabelX(),r2t,fadeLabelX(),r2b},
                {fadeLabelX(),r2t,inlineFields?fadeEditX()+fadeEditW()+px(12):client.right-px(2),r2b}
            };
            static_assert(std::size(boxes)==std::size(fieldTips));
            for (size_t k=0;k<std::size(fieldTips);++k) {
                if (PtInRect(&boxes[k],p)) { rect=boxes[k]; text=fieldTips[k].tip; n=int(Binding::trackCount); break; }
            }
            if (text.empty()) {
                rect={std::max(trackRateX(),int(client.right)-px(110)),r1t,client.right,r1b};
                if (!PtInRect(&rect,p)) return;
                text=tr(L"轨道速度可在 AE 效果控件的「播放速度」中调整",L"Adjust track speed with Playback Speed in AE Effect Controls.");
                n=int(Binding::trackCount);
            }
        } else return;
        showTip(root,rect,text,n);
    }
    relayTip(w,l);
}
void View::showTip(HWND owner,RECT rect,std::wstring& text,int track) {
    clipTip.hwnd=owner;
    clipTip.uFlags=TTF_TRANSPARENT;
    clipTip.uId=1;
    clipTip.rect=rect;
    clipTip.lpszText=text.data();
    auto added=SendMessageW(tips,TTM_ADDTOOLW,0,LPARAM(&clipTip));
    clipTip.lpszText=nullptr;
    if (!added) return;
    tipTrack=track;
    TRACKMOUSEEVENT leave{sizeof(leave),TME_LEAVE,owner,0};
    TrackMouseEvent(&leave);
}
void View::relayTip(WPARAM w,LPARAM l) {
    MSG mouse{clipTip.hwnd,WM_MOUSEMOVE,w,l,DWORD(GetMessageTime()),{GET_X_LPARAM(l),GET_Y_LPARAM(l)}};
    ClientToScreen(clipTip.hwnd,&mouse.pt);
    SendMessageW(tips,TTM_RELAYEVENT,0,LPARAM(&mouse));
}
bool View::skinsInput(UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_KEYDOWN && w==VK_INSERT && GetKeyState(VK_CONTROL)>=0 && GetKeyState(VK_SHIFT)>=0 && GetKeyState(VK_MENU)>=0) {
        if (!folderRow(int(SendMessageW(get(List),LB_GETCURSEL,0,0)))) click(KeySkin);
        return true;
    }
    if (msg!=WM_CONTEXTMENU) return false;
    auto list=get(List);
    POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
    int row=contextRow(p);
    if (folderRow(row)) return true;
    if (l!=-1 && row>=0) {
        auto& name=data[visible[row].index].target.name;
        if (std::find(skins.begin(),skins.end(),name)==skins.end()) {
            SendMessageW(list,LB_SETCURSEL,row,0);
            select(row,0,true);
        }
    }
    Menu menu;
    menu.add(IsWindowEnabled(get(Apply))?MF_STRING:MF_GRAYED,1,tr(L"应用皮肤\tEnter",L"Apply skins\tEnter"));
    menu.add(MF_STRING,2,tr(L"添加关键帧\tIns",L"Add Keyframe\tIns"));
    menu.add(!skins.empty() || !state.currentSkins().empty()?MF_STRING:MF_GRAYED,3,labels::resetSkins());
    if (state.skinKeyed) {
        menu.add(MF_SEPARATOR,0,nullptr);
        menu.add(MF_STRING,4,tr(L"清除全部皮肤关键帧",L"Clear all skin keys"));
    }
    switch (menu.show(root,p)) {
    case 1: click(Apply);break;
    case 2: click(KeySkin);break;
    case 3: click(ResetSkins);break;
    case 4: send(Command::clearSkinKeys);break;
    }
    return true;
}
void View::revealDriver(const Row& row) {
    focusRequested=false;
    Request request{Command::revealDriver,state.layer};
    request.constraints.emplace_back(row.kind,row.target.name);
    submit(std::move(request));
}
bool View::constraintsInput(UINT msg,WPARAM w,LPARAM l) {
    auto list=get(List);
    if (msg==WM_LBUTTONDBLCLK) {
        POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        int row=rowAt(p);
        if (row<0) return false;
        auto& item=data[visible[row].index];
        if (item.parent<0) return false;
        if (w&(MK_SHIFT|MK_CONTROL)) return true;
        select(row,0,true);
        if (!ikControls.empty()) selectIKControls();
        else if (!toUnbind.empty()) revealDriver(item);
        else requestConstraints(true);
        return true;
    }
    if (msg!=WM_CONTEXTMENU) return false;
    POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
    int row=contextRow(p);
    if (row<0) return false;
    auto& item=data[visible[row].index];
    if (item.parent<0) return false;
    SendMessageW(list,LB_SETCURSEL,row,0);
    if (!constraintPicked(item)) select(row,0,true);
    if (toBind.empty() && toUnbind.empty()) return true;
    Menu menu;
    if (std::any_of(toBind.begin(),toBind.end(),[](auto& k){return k.first==Node::ik;})) {
        menu.add(MF_STRING,1,tr(L"绑定（IK 叠加）",L"Bind (additive IK)"));
        menu.add(MF_STRING,2,tr(L"绑定（IK 接管）",L"Bind (override IK)"));
    } else if (!toBind.empty()) menu.add(MF_STRING,1,tr(L"绑定效果控件",L"Bind effect controls"));
    if (!ikControls.empty()) menu.add(MF_STRING,3,labels::selectControl());
    if (state.constraintSlot(item.kind,item.target.name)>=0)
        menu.add(MF_STRING,5,tr(L"定位效果参数",L"Reveal effect parameter"));
    if (!toUnbind.empty()) menu.add(MF_STRING,4,labels::unbindConstraint());
    switch (menu.show(root,p)) {
    case 1: requestConstraints(true);break;
    case 2: requestConstraints(true,SA_BONE_TAKEOVER);break;
    case 3: selectIKControls();break;
    case 4: requestConstraints(false);break;
    case 5: revealDriver(item);break;
    }
    return true;
}
bool View::bonesInput(UINT msg,WPARAM,LPARAM l) {
    if (msg!=WM_CONTEXTMENU) return false;
    auto list=get(List);
    POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
    int row=contextRow(p);
    if (row<0) return false;
    auto& item=data[visible[row].index];
    if (!item.pin()) return false;
    if (std::find(selected.begin(),selected.end(),item.target)==selected.end()) {
        SendMessageW(list,LB_SETCURSEL,row,0);
        select(row,0,true);
    }
    Menu menu;
    auto action=[&](int id,std::wstring text,size_t count) {
        if (selected.size()>1) text+=L" × "+std::to_wstring(count);
        menu.add(MF_STRING,id,text.c_str());
    };
    if (item.kind==Node::bone) {
        if (!uncontrolledBones.empty()) {
            std::wstring create=labels::createControl();
            action(1,create+tr(L"（叠加）",L" (additive)"),uncontrolledBones.size());
            action(2,create+tr(L"（接管）",L" (override)"),uncontrolledBones.size());
        }
        if (!controlledBones.empty()) {
            action(4,labels::selectControl(),controlledBones.size());
            if (state.boneDriverSlot(item.target.name)>=0)
                menu.add(MF_STRING,3,tr(L"定位效果参数",L"Reveal effect parameter"));
            action(5,labels::unbindBone(),controlledBones.size());
        }
        menu.add(MF_SEPARATOR,0,nullptr);
    }
    if (IsWindowEnabled(get(Create))) menu.add(MF_STRING,6,tr(L"烘焙到空对象",L"Bake to nulls"));
    if (IsWindowEnabled(get(Refresh))) {
        menu.add(MF_STRING,7,tr(L"重新烘焙所选",L"Rebake selection"));
        action(8,tr(L"选中烘焙空对象",L"Select baked nulls"),std::count_if(selected.begin(),selected.end(),[&](auto& t){return state.bound(t);}));
    }
    switch (menu.show(root,p)) {
    case 1: requestBoneControls(SA_BONE_ADDITIVE);break;
    case 2: requestBoneControls(SA_BONE_TAKEOVER);break;
    case 3: revealDriver(item);break;
    case 4: send(Command::selectBoneControl,controlledBones);break;
    case 5: send(Command::unbindBone,controlledBones);break;
    case 6: send(Command::create);break;
    case 7: send(Command::refresh);break;
    case 8: send(Command::selectBaked);break;
    }
    return true;
}
bool View::commitNumber(HWND hwnd) {
    bool cycles=hwnd==get(Cycles),inEdit=hwnd==get(InEdit),rateEdit=hwnd==get(RateEdit),fadeEdit=hwnd==get(FadeEdit);
    wchar_t buf[24]{},*end=nullptr;
    GetWindowTextW(hwnd,buf,24);
    if (cycles) {
        auto count=std::wcstol(buf,&end,10);
        if (end==buf || *end || count<1) { message(tr("请输入正整数","Enter a positive integer"));return false; }
        editCycles.passes=int(count);
        submit(editCycles);
        return true;
    }
    if (inEdit || rateEdit || fadeEdit) {
        auto req=editSpan;
        if (rateEdit) {
            double pct=std::wcstod(buf,&end);
            if (end==buf || *end || !std::isfinite(pct) || pct<-1000 || pct>1000) {
                message(tr("请输入 -1000 到 1000","Enter -1000 to 1000"));return false;
            }
            req.range.rate=pct*.01;
        } else {
            bool ok=false;
            double sec=parseTime(buf,ok);
            if (!ok || sec<0 || (fadeEdit && sec>60)) {
                message(fadeEdit?tr("请输入 0 到 60 秒","Enter 0 to 60 seconds"):tr("请输入非负数值","Enter a nonnegative value"));return false;
            }
            if (inEdit) req.range.in=sec;
            else {
                req.range.fadeOut=sec;
                int idx=clipIndex();
                if (sec>0 && req.range.length<=0 && idx>=0)
                    req.range.length=std::max(currentLane().frame,shownEnd(activeTrack,idx)-req.at);
            }
        }
        submit(req);
        return true;
    }
    bool ok=false;
    editMix.mix=parseTime(buf,ok);
    if (!ok || !std::isfinite(editMix.mix) || editMix.mix<0 || editMix.mix>maxMix) {
        message(tr("请输入 0 到 60 秒","Enter 0 to 60 seconds"));return false;
    }
    submit(editMix);
    return true;
}

// A click starts text editing. A horizontal drag adjusts the displayed value
// and posts a single edit on release, keeping one undo step per gesture.
bool View::numberInput(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_SETFOCUS) {
        wheelDelta=0;
        editing=hwnd;original=windowText(hwnd);
        PostMessageW(hwnd,EM_SETSEL,0,-1);
    }
    if (msg==WM_KILLFOCUS) {
        bool save=editing==hwnd && IsWindowEnabled(hwnd) && windowText(hwnd)!=original;
        editing=nullptr;
        if (save) commitNumber(hwnd);
        showCycles();showMix();showClipProps();InvalidateRect(hwnd,nullptr,true);
    }
    if (msg==WM_KEYDOWN && (w==VK_RETURN || w==VK_ESCAPE || w==VK_TAB)) {
        HWND next=get(List);
        if (w==VK_TAB) {
            constexpr Id fields[]={Cycles,MixEdit,InEdit,RateEdit,FadeEdit};
            int step=GetKeyState(VK_SHIFT)<0?-1:1;
            int i=0;
            while (get(fields[i])!=hwnd) ++i;
            for (i+=step;i>=0 && i<int(std::size(fields));i+=step)
                if (IsWindowEnabled(get(fields[i]))) {next=get(fields[i]);break;}
        }
        if (w!=VK_ESCAPE && (editing!=hwnd || original!=windowText(hwnd)) && !commitNumber(hwnd)) return true;
        editing=nullptr;
        if (GetCapture()==hwnd) ReleaseCapture();
        SetFocus(next);timelineKeys=true;return true;
    }
    if (msg==WM_CHAR && (w==VK_RETURN || w==VK_ESCAPE || w==VK_TAB)) return true;
    if (msg==WM_SETCURSOR && GetFocus()!=hwnd) { SetCursor(LoadCursorW(nullptr,IDC_SIZEWE));return true; }
    if (msg==WM_LBUTTONDOWN && GetFocus()!=hwnd) {
        SetFocus(hwnd);
        numberStart=GET_X_LPARAM(l);numberBase=std::wcstod(original.c_str(),nullptr);
        numberDrag=hwnd;sliding=false;SetCapture(hwnd);return true;
    }
    bool wheel=msg==WM_MOUSEWHEEL;
    if (wheel || (msg==WM_MOUSEMOVE && GetCapture()==hwnd && numberDrag==hwnd)) {
        int steps;
        if (wheel) {
            if (GetFocus()!=hwnd) SetFocus(hwnd);
            wheelDelta+=GET_WHEEL_DELTA_WPARAM(w);
            steps=wheelDelta/WHEEL_DELTA;wheelDelta%=WHEEL_DELTA;
            if (!steps) return true;
            numberBase=std::wcstod(windowText(hwnd).c_str(),nullptr);
        } else {
            steps=(GET_X_LPARAM(l)-numberStart)/std::max(1,px(3));
            if (!steps && !sliding) return true;
            sliding=true;SetCursor(LoadCursorW(nullptr,IDC_SIZEWE));
        }
        bool count=hwnd==get(Cycles),rate=hwnd==get(RateEdit);
        double step=count || rate || showFrames?1.:.01;
        if (w&MK_SHIFT) step*=10;
        double limit=count || hwnd==get(InEdit)?1e6:rate?1000.:60.;
        if (showFrames && !rate && !count && currentLane().frame>0) limit=std::floor(limit/currentLane().frame);
        double value=std::clamp(numberBase+steps*step,count?1.:rate?-1000.:0.,limit);
        wchar_t buf[32]{};
        std::swprintf(buf,std::size(buf),count?L"%.0f":L"%.8g",value);
        SetWindowTextW(hwnd,buf);
        if (wheel && commitNumber(hwnd)) original=windowText(hwnd);
        return true;
    }
    if (msg==WM_LBUTTONUP && numberDrag==hwnd) {
        bool commit=sliding;
        numberDrag=nullptr;ReleaseCapture();
        if (commit) SetFocus(get(List));
        return true;
    }
    if (msg==WM_CAPTURECHANGED && numberDrag==hwnd) {
        numberDrag=nullptr;SetWindowTextW(hwnd,original.c_str());
    }
    return false;
}

LRESULT View::handle(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    if (hwnd==editor || hwnd==dockHint) return editorInput(hwnd,msg,w,l);
    if (msg==WM_CONTEXTMENU && (hwnd==get(Search) || hwnd==get(MixEdit) || hwnd==get(Cycles) ||
        hwnd==get(InEdit) || hwnd==get(RateEdit) || hwnd==get(FadeEdit))) {
        editingMenu=true;
        try {editMenu(hwnd,l);}
        catch (...) {editingMenu=false;throw;}
        editingMenu=false;
        return 0;
    }
    bool track=animating() && currentLane().end>currentLane().start;
    if (auto result=timelineInput(hwnd,msg,w,l,track)) return *result;
    if (hwnd==container) {
        if (msg==WM_DESTROY && editor) DestroyWindow(editor);
        if (msg==WM_SIZE) {
            if (dockHint) MoveWindow(dockHint,0,0,LOWORD(l),HIWORD(l),true);
            else resize();
        }
        if (!editor && (msg==WM_DPICHANGED_AFTERPARENT || msg==WM_DPICHANGED)) layout();
    } else if ((hwnd==root || hwnd==get(List)) && msg==WM_ERASEBKGND) {
        return 1;
    } else if ((hwnd==root || hwnd==get(List)) && msg==WM_PAINT) {
        PAINTSTRUCT ps{};
        // Present the rows, text and scrollbar together after the native list has finished drawing.
        auto target=BeginPaint(hwnd,&ps);
        RECT r{};GetClientRect(hwnd,&r);
        auto dc=CreateCompatibleDC(target);
        auto& bitmap=buffers[hwnd==root];
        BITMAP size{};
        // Keep spare capacity through small dock and splitter moves.
        if (!GetObjectW(bitmap,sizeof(size),&size) || size.bmWidth<r.right || size.bmHeight<r.bottom ||
            size.bmWidth>r.right+256 || size.bmHeight>r.bottom+256) {
            DeleteObject(bitmap);bitmap=CreateCompatibleBitmap(target,r.right+64,r.bottom+64);
        }
        if (dc && bitmap) {
            auto old=SelectObject(dc,bitmap);
            auto b=ps.rcPaint;
            IntersectClipRect(dc,b.left,b.top,b.right,b.bottom);
            SendMessageW(hwnd,WM_PRINTCLIENT,WPARAM(dc),PRF_CLIENT);
            BitBlt(target,b.left,b.top,b.right-b.left,b.bottom-b.top,dc,b.left,b.top,SRCCOPY);
            SelectObject(dc,old);
        } else SendMessageW(hwnd,WM_PRINTCLIENT,WPARAM(target),PRF_CLIENT);
        DeleteDC(dc);
        EndPaint(hwnd,&ps);
        return 0;
    } else if (hwnd==get(MixEdit) || hwnd==get(Cycles) || hwnd==get(InEdit) || hwnd==get(RateEdit) || hwnd==get(FadeEdit)) {
        bool cycles=hwnd==get(Cycles),inEdit=hwnd==get(InEdit),rateEdit=hwnd==get(RateEdit),fadeEdit=hwnd==get(FadeEdit);
        if (editingMenu && (msg==WM_SETFOCUS || msg==WM_KILLFOCUS)) return DefSubclassProc(hwnd,msg,w,l);
        if ((msg==WM_PAINT || msg==WM_PRINTCLIENT) && GetFocus()!=hwnd) {
            PAINTSTRUCT ps{};
            auto dc=msg==WM_PAINT?BeginPaint(hwnd,&ps):HDC(w);
            RECT r{};GetClientRect(hwnd,&r);FillRect(dc,&r,editBrush);
            wchar_t label[32]{};
            GetWindowTextW(hwnd,label,32);
            bool custom=(!cycles && !inEdit && !rateEdit && !fadeEdit && editMix.mix>=0) ||
                        (inEdit && editSpan.range.in>1e-6) ||
                        (rateEdit && std::abs(editSpan.range.rate-1.)>1e-5) ||
                        (fadeEdit && editSpan.range.fadeOut>1e-6);
            text(dc,IsWindowEnabled(hwnd)?label:L"—",r,IsWindowEnabled(hwnd)?
                 (custom?RGB(255,208,128):RGB(127,191,253)):muted,DT_CENTER,numberFont);
            if (msg==WM_PAINT) EndPaint(hwnd,&ps);
            return 0;
        }
        if (msg==WM_GETDLGCODE) return DefSubclassProc(hwnd,msg,w,l)|DLGC_WANTTAB;
        if (numberInput(hwnd,msg,w,l)) return 0;
    } else if (hwnd==get(Search)) {
        if ((msg==WM_PAINT || msg==WM_PRINTCLIENT) && !GetWindowTextLengthW(hwnd) && GetFocus()!=hwnd) {
            PAINTSTRUCT ps{};
            auto dc=msg==WM_PAINT?BeginPaint(hwnd,&ps):HDC(w);
            RECT r{};GetClientRect(hwnd,&r);FillRect(dc,&r,editBrush);
            auto hint=state.retained?tr(L"编辑中  ",L"Editing  ")+state.binding.file.stem().wstring():std::wstring(tr(L"搜索",L"Search"));
            text(dc,hint,r,state.retained?RGB(255,208,128):RGB(130,130,130));
            if (msg==WM_PAINT) EndPaint(hwnd,&ps);
            return 0;
        }
        if (msg==WM_KILLFOCUS && searchPending) rebuild();
        if (msg==WM_SETFOCUS || msg==WM_KILLFOCUS) InvalidateRect(hwnd,nullptr,true);
        if (msg==WM_KEYDOWN && w==VK_ESCAPE) {
            if (GetWindowTextLengthW(hwnd)) SetWindowTextW(hwnd,L"");
            else deselect();
            return 0;
        }
        if (msg==WM_KEYDOWN && w==VK_DOWN) {
            SetFocus(get(List));SendMessageW(get(List),LB_SETCURSEL,0,0);
            if ((animating() || tab()==Order || tab()==Events) && !folderRow(0)) select(0,0,true);
            return 0;
        }
    } else if (hwnd==get(List)) {
        // SetFocus below can synchronously rebuild the list on search blur.
        // Finish filtering before hit testing or borrowing any row.
        if (searchPending && (msg==WM_LBUTTONDOWN || msg==WM_LBUTTONDBLCLK)) rebuild();
        if (msg==WM_MOUSEMOVE && !(w&(MK_LBUTTON|MK_RBUTTON|MK_MBUTTON))) {
            int before=hoveredRow();
            auto beforeBadge=hoveredBadge();
            if (!listMouse) {
                TRACKMOUSEEVENT leave{sizeof(leave),TME_LEAVE,hwnd,0};
                TrackMouseEvent(&leave);
            }
            listMouse=l;
            int now=hoveredRow();
            if (before!=now) {
                if (constraintPage() && before<0 && hoveredBadge()==BadgeKind::none) focusRequested=true;
                invalidateRow(before);invalidateRow(now);
            } else if (beforeBadge!=hoveredBadge()) {
                invalidateRow(now);
            }
        } else if (listMouse && (msg==WM_MOUSELEAVE || msg==WM_CANCELMODE || msg==WM_LBUTTONDOWN ||
                   msg==WM_RBUTTONDOWN || msg==WM_MBUTTONDOWN)) {
            invalidateRow(hoveredRow());listMouse.reset();
            if (msg==WM_MOUSELEAVE || msg==WM_CANCELMODE) hideClipTip();
        }
        if (sweepFirst<0 && draggingPart<0 &&
            (msg==WM_LBUTTONDOWN || msg==WM_LBUTTONDBLCLK || (msg==WM_MOUSEMOVE && listMouse && !GetCapture())) &&
            rowBadgeInput(msg,w,l)) return 0;
        if (tab()==Order && orderInput(msg,w,l)) return 0;
        if (tab()==Skins && skinsInput(msg,w,l)) return 0;
        if (tab()==Constraints && constraintsInput(msg,w,l)) return 0;
        if (tab()==Bones && bonesInput(msg,w,l)) return 0;
        if (msg==WM_MOUSEWHEEL) {
            wheel+=GET_WHEEL_DELTA_WPARAM(w);
            int lines=wheel/WHEEL_DELTA;
            wheel%=WHEEL_DELTA;
            if (lines) scrollTo(int(SendMessageW(hwnd,LB_GETTOPINDEX,0,0))-3*lines);
            return 0;
        }
        if (msg==WM_LBUTTONUP && GetCapture()==hwnd) { ReleaseCapture();return 0; }
        if (msg==WM_MOUSEMOVE && GetCapture()==hwnd) {
            auto bar=scroll();
            if (bar.travel) scrollTo(MulDiv(GET_Y_LPARAM(l)-drag-px(5),bar.maxTop,bar.travel));
            return 0;
        }
        if (msg==WM_LBUTTONDOWN || (msg==WM_LBUTTONDBLCLK && (animating() || tab()==Skins || tab()==Order))) {
            group.clear();timelineKeys=clipFocus=false;clipAnchor.reset();pendingGroup.reset();
            auto bar=scroll();
            if (bar.maxTop && GET_X_LPARAM(l)>=bar.thumb.left-px(2)) {
                int y=GET_Y_LPARAM(l),size=bar.thumb.bottom-bar.thumb.top;
                drag=y>=bar.thumb.top && y<bar.thumb.bottom?y-bar.thumb.top:size/2;
                SetCapture(hwnd);
                scrollTo(MulDiv(y-drag-px(5),bar.maxTop,bar.travel));
                return 0;
            }
            int row=rowAt({GET_X_LPARAM(l),GET_Y_LPARAM(l)});
            if (row>=0) {
                SetFocus(hwnd);
                SendMessageW(hwnd,LB_SETCURSEL,row,0);
                if (folderRow(row)) {
                    if (msg==WM_LBUTTONDOWN) fold(row);
                    return 0;
                }
                int x=GET_X_LPARAM(l);
                bool skinDot=tab()==Skins && x<railWidth();
                if (skinDot && msg==WM_LBUTTONDBLCLK) return 0;
                select(row,x,false,w);
                if ((w&(MK_SHIFT|MK_CONTROL)) && (!animating() || msg==WM_LBUTTONDBLCLK)) return 0;
                if (tab()==Order && msg==WM_LBUTTONDBLCLK) {
                    addParts(false);
                }
                if (skinDot || (tab()==Skins && msg==WM_LBUTTONDBLCLK)) click(Apply);
                if (animating()) {
                    if (msg==WM_LBUTTONDBLCLK) appendActions();
                    else if (track) {
                        press={x,GET_Y_LPARAM(l)};
                        MapWindowPoints(hwnd,root,&press,1);
                        dragState.replacing=GetKeyState(VK_MENU)<0;
                        dragState.kind=Gesture::pick;SetCapture(hwnd);
                    }
                }
                return 0;
            }
            if (!(w&(MK_CONTROL|MK_SHIFT))) deselect();
            return 0;
        }
        WPARAM mods=(GetKeyState(VK_CONTROL)<0?MK_CONTROL:0)|(GetKeyState(VK_SHIFT)<0?MK_SHIFT:0);
        bool alt=GetKeyState(VK_MENU)<0 || (msg==WM_SYSKEYDOWN && (l&(1L<<29)));
        if (msg==WM_KEYDOWN || msg==WM_SYSKEYDOWN) {
            if (shortcut(w,mods,alt,(l&(1L<<30))!=0)) return 0;
            if (alt || (mods && (w==VK_INSERT || w==VK_RETURN || w==VK_DELETE)))
                return DefSubclassProc(hwnd,msg,w,l);
        }
        if (msg==WM_CHAR && (w==1 || (w==4 && clipFocus && !selection().empty()) || w==26)) return 0;
        if (animating() && !mods && (w=='P' || w=='N' || w=='p' || w=='n')) {
            if (msg==WM_CHAR) return 0;
            if (msg==WM_KEYDOWN && (w=='P' || w=='N')) {
                if (dragState.kind==Gesture::none && !(l&(1L<<30))) click(w=='P'?MainSnap:AutoSnap);
                return 0;
            }
        }
        if (msg==WM_CHAR && (w==VK_SPACE || w==VK_RETURN)) return 0;
        if (msg==WM_KEYDOWN) {
            int row=int(SendMessageW(hwnd,LB_GETCURSEL,0,0));
            if (animating() && clipFocus && !group.empty() && w==VK_DELETE) {
                if (!(l&(1L<<30))) deleteGroup();
                return 0;
            }
            if (animating() && clipFocus && clipIndex()>=0) {
                int i=clipIndex();
                if (w==VK_DELETE) { if (!(l&(1L<<30))) editClip(Command::removeSwitch);return 0; }
                if (w==VK_ESCAPE) { selectedClip=-1;clipFocus=false;deselect();return 0; }
                if (w==VK_LEFT || w==VK_RIGHT) {
                    int to=i+(w==VK_LEFT?-1:1);
                    if (to>=0 && to<int(currentLane().clips.size())) {
                        selectedClip=to;clipAnchor=std::make_pair(activeTrack,to);revealClip(to);buttons();
                    }
                    return 0;
                }
                if (w==VK_UP || w==VK_DOWN || w==VK_HOME || w==VK_END) clipFocus=false;
            }
            if (w==VK_ESCAPE) { deselect();return 0; }
            if (w=='A' && mods==MK_CONTROL) { select(0,0,true,0,true);return 0; }
            if (tab()==Order && w==VK_RETURN) {
                addParts(false);return 0;
            }
            if (folderRow(row) && (w==VK_RETURN || w==VK_SPACE || w==VK_INSERT)) {
                if (w!=VK_INSERT && !(l&(1L<<30))) fold(row);
                return 0;
            }
            if (tab()==Skins && w==VK_RETURN) { click(Apply);return 0; }
            if (w==VK_SPACE) { select(row,0,true,mods);return 0; }
            if (animating() && w==VK_INSERT && actions.size()==1) {
                send(Command::insert,actions);return 0;
            }
            if (animating() && w==VK_RETURN && row>=0 && row<int(visible.size())) {
                if (actions.size()<2) select(row,0,true);
                appendActions();return 0;
            }
            if (w==VK_RETURN) { select(row,0,true);return 0; }
            if ((w==VK_LEFT || w==VK_RIGHT) && row>=0 && row<int(visible.size()) && visible[row].children) {
                auto& item=data[visible[row].index];
                if ((w==VK_LEFT)!=bool(folds().count({item.kind,item.target.name}))) fold(row);
                return 0;
            }
        }
        if (msg==WM_KEYDOWN && (w==VK_UP || w==VK_DOWN || w==VK_HOME ||
            w==VK_END || w==VK_PRIOR || w==VK_NEXT)) {
            auto result=DefSubclassProc(hwnd,msg,w,l);
            int row=int(SendMessageW(hwnd,LB_GETCURSEL,0,0));
            if (row>=0 && row<int(visible.size()) && !folderRow(row) && (tab()!=Bones || data[visible[row].index].pin()))
                select(row,0,true,mods==MK_CONTROL?0:mods);
            return result;
        }
        if (msg==WM_SETFOCUS || msg==WM_KILLFOCUS) InvalidateRect(root,nullptr,false);
        if (msg==WM_KEYDOWN || msg==WM_CHAR || msg==LB_SETTOPINDEX || msg==LB_SETCURSEL ||
            msg==WM_SETFOCUS || msg==WM_KILLFOCUS)
            InvalidateRect(hwnd,nullptr,false);
        if (msg==WM_PRINTCLIENT) {
            RECT r{};GetClientRect(hwnd,&r);
            FillRect(HDC(w),&r,listBrush);
            DefSubclassProc(hwnd,msg,w,l);
            drawTrack(HDC(w));
            if (GetFocus()==hwnd && (!animating() || !timelineKeys)) {
                SetDCBrushColor(HDC(w),theme::blue);
                FrameRect(HDC(w),&r,HBRUSH(GetStockObject(DC_BRUSH)));
            }
            return 0;
        }
    } else if (hwnd==root) {
        switch (msg) {
        case WM_DROPFILES: {
            auto files=reinterpret_cast<HDROP>(w);
            struct Finish { HDROP files; ~Finish(){ DragFinish(files); } } finish{files};
            bool accepted=false;
            auto count=DragQueryFileW(files,0xffffffff,nullptr,0);
            for (UINT i=0;i<count;++i) {
                std::wstring path(DragQueryFileW(files,i,nullptr,0)+1,0);
                path.resize(DragQueryFileW(files,i,path.data(),UINT(path.size())));
                auto ext=fs::path(path).extension().wstring();
                if (_wcsicmp(ext.c_str(),L".json") && _wcsicmp(ext.c_str(),L".skel") &&
                    _wcsicmp(ext.c_str(),L".bytes") && _wcsicmp(ext.c_str(),L".spine")) continue;
                Request request{Command::importFile};
                request.importPath=std::move(path);
                submit(std::move(request));
                accepted=true;
            }
            if (!accepted) message(tr("请拖入 Spine 骨架或工程","Drop a Spine skeleton or project"));
            return 0;
        }
        case previewButton:
            if (dragState.kind==Gesture::none && state.layer) submit({Command::preview,state.layer});
            return 0;
        case WM_SIZE: layout();return 0;
        case WM_COMMAND:
            if (LOWORD(w)==Search && HIWORD(w)==EN_CHANGE && !changing) {
                if (GetFocus()==get(Search) && GetWindowTextLengthW(get(Search)) && SetTimer(root,2,100,nullptr)) {
                    searchPending=true;syncSearch();
                } else rebuild();
            }
            else if (HIWORD(w)==BN_CLICKED && LOWORD(w)>=Import && LOWORD(w)<End) click(Id(LOWORD(w)));
            return 0;
        case WM_TIMER:
            if (w==2 && searchPending) rebuild();
            if (w==1) { KillTimer(root,1);message({}); }
            return 0;
        case WM_PRINTCLIENT: paint(HDC(w));return 0;
        case WM_CTLCOLOREDIT:case WM_CTLCOLORLISTBOX: {
            bool edit=msg==WM_CTLCOLOREDIT;
            auto dc=HDC(w);SetTextColor(dc,ink);SetBkColor(dc,edit?field:background);
            return LRESULT(edit?editBrush:listBrush);
        }
        case WM_DRAWITEM: {
            auto& info=*reinterpret_cast<const DRAWITEMSTRUCT*>(l);
            if (info.CtlID!=List) drawControl(info);
            else if (info.itemAction&ODA_DRAWENTIRE) drawRow(info);
            else if (info.itemAction&ODA_SELECT) InvalidateRect(info.hwndItem,&info.rcItem,false);
            return TRUE;
        }
        }
    }
    return DefSubclassProc(hwnd,msg,w,l);
}
}
