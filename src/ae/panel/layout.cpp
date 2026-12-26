#include "panel/view.h"
#include <algorithm>

namespace sae::ae::panel {
void View::typography(int width,int height) {
    // Leave room for the wrapped tabs, footer and at least two rows in a short dock.
    int system=GetDpiForWindow(root);
    int minHeight=animating()?std::max(312,260+rowCount()*16):276;
    int limit=std::max(MulDiv(system,80,100),std::min(width*96/158,height*96/minHeight));
    int next=std::min(MulDiv(system,zoom,100),limit);
    if (next==dpi) return;
    clearSymbols();
    dpi=next;
    auto make=[&](int size,int weight,const wchar_t* family=L"Segoe UI") {
        return CreateFontW(-px(size),0,0,0,weight,0,0,0,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_NATURAL_QUALITY,DEFAULT_PITCH,family);
    };
    auto normal=make(11,FW_NORMAL);
    if (tips) {
        RECT pad{px(7),px(4),px(7),px(4)};
        SendMessageW(tips,TTM_SETMARGIN,0,LPARAM(&pad));
        SendMessageW(tips,WM_SETFONT,WPARAM(normal),FALSE);
        SendMessageW(tips,TTM_SETMAXTIPWIDTH,0,px(420));
    }
    for (auto w:controls) SendMessageW(w,WM_SETFONT,WPARAM(normal),false);
    DeleteObject(font);DeleteObject(strong);DeleteObject(detailFont);DeleteObject(numberFont);
    font=normal;strong=make(11,FW_BOLD);detailFont=make(10,FW_NORMAL);
    // Match the native single-line edit height to its font so focus doesn't move the text.
    numberFont=make(12,FW_NORMAL,L"Segoe UI");
    auto dc=GetDC(root);
    auto old=SelectObject(dc,numberFont);
    TEXTMETRICW metrics{};
    GetTextMetricsW(dc,&metrics);
    SelectObject(dc,old);
    ReleaseDC(root,dc);
    numberHeight=metrics.tmHeight;
    for (auto id:{Cycles,MixEdit,InEdit,RateEdit,FadeEdit}) {
        SendMessageW(get(id),WM_SETFONT,WPARAM(numberFont),false);
        SendMessageW(get(id),EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,0);
    }
    SendMessageW(get(List),LB_SETITEMHEIGHT,0,rowHeight());
    SendMessageW(get(Search),EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,0);
}
void View::resize() {
    if (!root || !container) return;
    RECT r{};
    GetClientRect(GetParent(root),&r);
    MoveWindow(root,0,0,r.right,r.bottom,false);
}
struct View::Positions {
    View& view;
    UINT flags=SWP_NOZORDER|SWP_NOACTIVATE;
    WINDOWPOS positions[End-Import];
    int count=0;
    void operator()(Id id,bool show,int x,int y,int cx,int cy) {
        auto ctl=view.get(id);
        bool visible=(GetWindowLongW(ctl,GWL_STYLE)&WS_VISIBLE)!=0;
        if (!show && !visible) return;
        UINT options=flags;
        if (!show) options|=SWP_HIDEWINDOW|SWP_NOMOVE|SWP_NOSIZE;
        else if (!visible) options|=SWP_SHOWWINDOW;
        positions[count++]={ctl,nullptr,x,y,std::max(1,cx),std::max(1,cy),options};
    }
    void apply() {
        // A failed defer discards all earlier positions.
        auto batch=BeginDeferWindowPos(count);
        for (int i=0;batch && i<count;++i) {
            auto& p=positions[i];
            batch=DeferWindowPos(batch,p.hwnd,nullptr,p.x,p.y,p.cx,p.cy,p.flags);
        }
        if (!batch || !EndDeferWindowPos(batch)) {
            for (int i=0;i<count;++i) {
                auto& p=positions[i];
                SetWindowPos(p.hwnd,nullptr,p.x,p.y,p.cx,p.cy,p.flags);
            }
        }
    }
};
int View::fitLaneHeight(int available,int desired) const {
    int room=available-px(25)-splitterHeight()-ruler-2*rowHeight();
    int fit=std::max(px(12),room/rowCount());
    return std::clamp(desired,std::min(fit,px(19)),fit);
}
void View::placeTracks(Positions& place,int w,int bottom,bool show) {
    timelineTop=bottom-rowCount()*laneHeight-px(25)-ruler;
    int barY=timelineTop+px(2),tool=px(narrow?19:22);
    constexpr Id tools[]={WideTimeline,TimelineRange,AddLane,MainSnap,AutoSnap};
    toolLeft=w-px(5)-int(std::size(tools))*tool;
    for (int i=0;i<int(std::size(tools));++i) place(tools[i],show,toolLeft+i*tool,barY,tool,px(19));
    for (size_t n=0;n<std::size(laneIds);++n) {
        auto r=strip(n);
        int x=n?px(20):px(6);
        bool visible=show && openTracks[n];
        place(laneIds[n],visible,x,r.top,r.left-x-px(3),r.bottom-r.top);
        if (n) {
            bool empty=state.lanes[n].clips.empty();
            place(Id(Enable1+n-1),visible && !empty,px(3),r.top,x-px(3),r.bottom-r.top);
            place(Id(Close1+n-1),visible && empty,px(3),r.top,x-px(3),r.bottom-r.top);
        }
    }
    if (show) place(List,true,0,listTop(),w,timelineTop-splitterHeight()-listTop());
}
void View::resizeTracks(int height) {
    if (height==laneHeight) return;
    RECT area{};GetClientRect(root,&area);
    area.top=listTop();
    area.bottom-=footerHeight();
    int next=fitLaneHeight(area.bottom-area.top,height);
    if (next==laneHeight) return;
    int oldTop=timelineTop;
    laneHeight=next;
    Positions place{*this,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOREDRAW};
    placeTracks(place,area.right,area.bottom,true);
    place.apply();
    // When every action and the hint fit, only the list's lower edge moves.
    int edge=std::min(oldTop,timelineTop)-splitterHeight();
    if (!visible.empty() && edge-area.top>(int(visible.size())+1)*rowHeight())
        area.top=edge-1;
    RedrawWindow(root,&area,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}
void View::layout() {
    if (!root) return;
    if (resizingTracks() && GetCapture()==root) ReleaseCapture();
    hideClipTip();
    RECT r{};GetClientRect(root,&r);
    typography(r.right,r.bottom);
    int w=r.right,h=r.bottom,m=px(6),gap=px(4),button=px(24);
    bool empty=state.binding.file.empty(),ready=bool(state.rig);
    bool bones=ready && tab()==Bones,animation=ready && tab()==Actions;
    bool skin=ready && tab()==Skins;
    Positions place{*this};
    place(LockTarget,!empty,0,ready?px(28):0,ready?w:w-px(76),px(ready?22:28));
    place(Relink,!empty && !ready,(w-px(92))/2,h/2+px(28),px(92),button);
    place(Import,empty,(w-px(66))/2,h/2+px(14),px(66),button);
    bool hasQuery=ready && GetWindowTextLengthW(get(Search))>0;
    int searchEnd=searchRight(w);
    place(Search,ready,px(28),px(5),searchEnd-px(hasQuery?49:32),px(17));
    place(ClearSearch,hasQuery,searchEnd-px(20),px(5),px(18),px(18));
    place(UndoAction,ready,w-px(123),px(4),px(20),px(20));
    place(RedoAction,ready,w-px(101),px(4),px(20),px(20));
    place(Settings,true,w-px(26),px(4),px(20),px(20));
    place(Replace,!empty,w-px(50),px(4),px(20),px(20));
    place(Reload,!empty,w-px(74),px(4),px(20),px(20));
    narrow=w<px(language==Language::english?254:212);
    wrapFooterButtons=w<px(skin?254:316);
    wrapEvents=hasAudio && w<px(254);
    compactFields=w<px(269);
    inlineFields=animation && w>=px(580);
    int tabCount=int(std::size(tabs)),cols=narrow?(tabCount+1)/2:tabCount;
    for (int first=0;first<tabCount;first+=cols) {
        int n=std::min(cols,tabCount-first),extra=0;
        for (int j=0;j<n;++j) if (tabs[first+j].id==Order && language==Language::chinese) extra=px(22);
        int left=0;
        for (int j=0;j<n;++j) {
            auto id=tabs[first+j].id;
            int width=(j+1)*(w-extra)/n-j*(w-extra)/n+(id==Order?extra:0);
            place(id,ready,left,px(searchHeight+tabHeight*(first/cols)),width,px(tabHeight));
            left+=width;
        }
    }
    // Reserve the coordinate label even when the filters collapse to icons.
    int room=bones?axesLeft(w):w;
    place(BoneAxes,bones,room,toolbar()+px(1),w-room-px(4),px(20));
    int compact=std::min(24,(MulDiv(room,96,dpi)-20)/5);
    int left=4;
    for (auto& tool:tools) if (tool.label) {
        auto id=tool.id;
        bool shared=tool.filter==Scope::bones;
        bool show=ready && (shared?(bones || constraintPage()):pageScope(tool.filter)==pageScope(scope));
        if (!show) { place(id,false,0,0,0,0);continue; }
        if (id==Points || id==BoundConstraints) left+=6;
        int width=slotPage()?std::min(language==Language::english?70:59,(MulDiv(room,96,dpi)-10)/2):
                  shared?(room>=px(296)?48:compact):
                  id==BoundConstraints || room>=px(248)?59:room>=px(194)?41:compact;
        place(id,true,px(left),toolbar()+px(1),px(width),px(20));
        left+=width+2;
    }
    toolsRight=px(left+4);
    int top=h-footerHeight();
    int rows=rowCount();
    int available=top-listTop();
    ruler=px(12)+(available>=px(113+30*rows)?px(21):px(6));
    int size=editor?editorLaneSize:laneSize;
    int desired=size?px(size):editor?std::min(px(86),(available-px(136))/rows):
                                   std::min(px(30),(available-px(88))/rows);
    laneHeight=fitLaneHeight(available,desired);
    placeTracks(place,w,top,animation);
    EnableWindow(get(AddLane),rows<int(openTracks.size()));
    EnableWindow(get(TimelineRange),viewport.span<1 || lastDetail.span<1);
    if (!status.empty() && buttonFooter()) top-=px(24);
    if (!animation) place(List,ready,0,listTop(),w,top-listTop());
    bool events=ready && tab()==Events;
    bool order=ready && tab()==Order;
    // Keep the two marker actions together when the three buttons no longer fit.
    int section=(w-2*m-2*gap)/3;
    bool three=hasAudio && !wrapEvents;
    int half=(w-2*m-gap)/2;
    int eventWidth=three?section:half;
    if (tab()==Events && tips) {
        TOOLINFOW ti{TTTOOLINFOW_V2_SIZE};
        ti.hwnd=root; ti.uId=UINT_PTR(get(WriteMarkers));
        ti.lpszText=const_cast<wchar_t*>(state.eventsDirty
            ?tr(L"动画已变更，更新所选事件的标记。未选择时更新全部",L"Animation changed. Update selected event markers, or all if none are selected")
            :tr(L"将所选事件写入 AE 图层标记。未选择时写入全部",L"Write selected events as AE layer markers, or all if none are selected"));
        SendMessageW(tips,TTM_UPDATETIPTEXTW,0,LPARAM(&ti));
    }
    place(WriteMarkers,events,m,h-px(27),eventWidth,button);
    place(ArrangeAudio,events && hasAudio,wrapEvents?m:m+section+gap,
          h-px(wrapEvents?55:27),wrapEvents?w-2*m:section,button);
    int actionLeft=three?w-m-section:m+eventWidth+gap;
    place(ClearMarkers,events,actionLeft,h-px(27),w-m-actionLeft,button);
    int checkX=bakeOptionsLeft(w),step=std::min(px(53),(w-checkX)/3);
    int x=checkX;
    for (auto id:{Rotate,ScaleInherit,ThreeD}) {
        place(id,bones,x,top+px(23),step,px(23));
        x+=step;
    }
    int fieldY=top+(px(propertyTop())+px(propertyTop()+23)-numberHeight)/2;
    place(Cycles,animation,cycleLeft(),fieldY,cycleWidth(),numberHeight);
    place(MixEdit,animation,mixLeft(),fieldY,mixWidth(),numberHeight);
    int fieldY2=inlineFields?fieldY:fieldY+px(23);
    place(InEdit,animation,inEditX(),fieldY2,inEditW(),numberHeight);
    place(RateEdit,animation,rateEditX(),fieldY2,rateEditW(),numberHeight);
    place(FadeEdit,animation,fadeEditX(),fieldY2,fadeEditW(),numberHeight);

    int y=h-px(27),width=w-2*m-2*gap;
    // Selection changes only enablement. Keep both actions in the same two columns.
    place(BindControl,ready && constraintPage(),m,y,half,button);
    place(UnbindControl,ready && constraintPage(),m+half+gap,y,w-2*m-gap-half,button);
    int cell=wrapFooterButtons?half:(width-gap-px(16))/4;
    int extra=wrapFooterButtons?0:width-gap-4*cell;
    int row=wrapFooterButtons?y-px(28):y;
    int second=m+cell+extra+gap,third=wrapFooterButtons?m:w-m-2*cell-gap,last=w-m-cell;
    place(Create,bones,m,row,cell+extra,button);
    place(Refresh,bones,second,row,cell,button);
    place(ControlBone,bones,third,y,cell,button);
    place(UnbindBone,bones,last,y,cell,button);
    int pairGap=px(8);
    int orderCell=wrapFooterButtons?half:(w-2*m-2*gap-pairGap)/4;
    int orderSecond=m+orderCell+gap;
    int orderThird=wrapFooterButtons?m:orderSecond+orderCell+pairGap;
    int orderLast=wrapFooterButtons?m+half+gap:orderThird+orderCell+gap;
    place(AddCut,order,m,row,orderCell,button);
    place(MergeViews,order,orderSecond,row,wrapFooterButtons?w-2*m-gap-half:orderCell,button);
    place(ReplaceTexture,order,orderThird,y,orderCell,button);
    place(ClearTexture,order,orderLast,y,w-m-orderLast,button);
    int skinCell=wrapFooterButtons?half:section;
    place(Apply,skin,m,row,wrapFooterButtons?w-2*m:section,button);
    place(KeySkin,skin,wrapFooterButtons?m:m+section+gap,y,skinCell,button);
    place(ResetSkins,skin,w-m-skinCell,y,skinCell,button);
    place.apply();
    buttons();
}
void View::syncSearch() {
    if (!root) return;
    RECT r{};GetClientRect(root,&r);
    bool ready=bool(state.rig);
    bool clear=ready && GetWindowTextLengthW(get(Search))>0;
    int end=searchRight(r.right);
    int editW=std::max(1,end-px(clear?49:32));
    EnableWindow(get(ClearSearch),clear);
    auto resizeEdit=[&] {
        if (!ready) return;
        RECT cur{};GetWindowRect(get(Search),&cur);
        if (cur.right-cur.left==editW) return;
        SetWindowPos(get(Search),nullptr,0,0,editW,px(17),SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
        InvalidateRect(get(Search),nullptr,true);
    };
    if (clear) {
        resizeEdit();
        SetWindowPos(get(ClearSearch),nullptr,end-px(20),px(5),px(18),px(18),
                     SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW);
    } else {
        if (GetWindowLongW(get(ClearSearch),GWL_STYLE)&WS_VISIBLE) ShowWindow(get(ClearSearch),SW_HIDE);
        resizeEdit();
    }
}
}
