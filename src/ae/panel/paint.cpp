#include "panel/drawing.h"
#include <windowsx.h>
#include "panel/view.h"
#include "shared/text.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace sae::ae::panel {
namespace {
void drawRail(HDC dc,int width,int top,int bottom) {
    fill(dc,{0,top,width,bottom},gray(39));
    fill(dc,{width-1,top,width,bottom},gray(34));
}

COLORREF filterTint(Id id,bool active) {
    if (id==Controlled) return active?RGB(238,218,255):RGB(207,164,255);
    if (id==Linked || id==BoundConstraints || id==LayeredSlots) return active?RGB(183,244,208):green;
    if (id==ReplacedSlots) return active?white:RGB(102,217,239);
    return active?RGB(255,232,180):amber;
}
}
void View::text(HDC dc,std::wstring_view title,RECT r,COLORREF color,UINT align,HFONT face) const {
    if (r.right<=r.left) return;
    auto previous=SelectObject(dc,face?face:font);
    SetBkMode(dc,TRANSPARENT);
    SetTextColor(dc,color);
    DrawTextW(dc,title.data(),int(title.size()),&r,DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX|align);
    SelectObject(dc,previous);
}
int View::fittedText(HDC dc,std::wstring_view title,RECT r,COLORREF color,UINT align) const {
    if (title.empty() || r.right<=r.left) return 0;
    auto previous=SelectObject(dc,font);
    SIZE size{};
    GetTextExtentPoint32W(dc,title.data(),int(title.size()),&size);
    auto face=font;
    if (size.cx>r.right-r.left) {
        face=detailFont;
        SelectObject(dc,face);
        GetTextExtentPoint32W(dc,title.data(),int(title.size()),&size);
    }
    SelectObject(dc,previous);
    text(dc,title,r,color,align,face);
    return std::min(size.cx,r.right-r.left);
}
void View::checkbox(HDC dc,int x,int y,bool on,bool over) const {
    int d=px(6);
    RECT r{x-d,y-d,x+d,y+d};
    surface(dc,r,over?gray(48):field,over?blue:gray(99),px(3));
    if (on) icon(dc,Icon::check,x,y,over?white:gray(232));
}
void View::paint(HDC dc) {
    RECT r{};GetClientRect(root,&r);
    RECT dirty{};
    if (GetClipBox(dc,&dirty)==NULLREGION) return;
    int w=r.right,h=r.bottom,m=px(6);
    fill(dc,r,background);
    if (state.binding.file.empty()) {
        icon(dc,Icon::tree,w/2,h/2-px(34),gray(119));
        text(dc,status.empty()?tr(L"选择图层或拖入 Spine 骨架",L"Select a layer or drop a Spine file"):wide(status),
             {m,h/2-px(13),w-m,h/2+px(7)},gray(200),DT_CENTER);
        return;
    }
    if (!state.rig) {
        auto message=wide(status.empty()?state.error:status);
        auto detail=message.find(L'\n');
        auto title=message.substr(0,detail);
        auto previous=SelectObject(dc,font);
        SetBkMode(dc,TRANSPARENT);
        SetTextColor(dc,ink);
        RECT box{m,0,w-m,0};
        constexpr UINT flags=DT_CENTER|DT_WORDBREAK|DT_NOPREFIX;
        DrawTextW(dc,title.c_str(),-1,&box,flags|DT_CALCRECT);
        int bottom=h/2+px(detail==message.npos?13:1);
        box={m,bottom-std::min<int>(box.bottom,px(34)),w-m,bottom};
        icon(dc,Icon::missingFile,w/2,box.top-px(25),gray(185));
        DrawTextW(dc,title.c_str(),-1,&box,flags|DT_END_ELLIPSIS);
        SelectObject(dc,previous);
        if (detail!=message.npos)
            text(dc,message.substr(detail+1),{m,bottom+px(2),w-m,bottom+px(19)},muted,DT_CENTER,detailFont);
        return;
    }
    if (dirty.top<listTop()) {
        fill(dc,{0,0,w,listTop()-1},gray(30));
        fill(dc,{0,0,w,px(searchHeight)-1},gray(56));
        if (guidePage()) fill(dc,{0,toolbar(),w,toolbar()+px(22)},gray(49));
        surface(dc,{m,px(4),searchRight(w),px(24)},field,gray(24),px(4));
        icon(dc,Icon::search,px(18),px(14),gray(123));
        fill(dc,{w-px(78),px(7),w-px(77),px(21)},gray(76));
    }
    if (animating() && dirty.bottom>timelineTop-splitterHeight() && dirty.top<h-footerHeight()) {
        drawSequence(dc);
        int mid=w/2,grip=timelineTop-splitterHeight()/2;
        fill(dc,{mid-px(16),grip-px(1),mid+px(16),grip+px(1)},gray(122));
        if (GetFocus()==get(List) && timelineKeys) {
            RECT edge{0,timelineTop,w,timelineBottom()+px(2)};
            SetDCBrushColor(dc,blue);FrameRect(dc,&edge,HBRUSH(GetStockObject(DC_BRUSH)));
        }
    }
    if (constraintPage() && !constraints.empty())
        text(dc,tr(L"已选 ",L"Selected ")+std::to_wstring(constraints.size()),{toolsRight,toolbar(),w-px(8),toolbar()+px(22)},muted,DT_RIGHT,detailFont);
    if (!buttonFooter()) {
        if (dirty.bottom>h-footerHeight()) footer(dc,w,h-footerHeight());
    } else if (!status.empty()) text(dc,wide(status),{m,h-footerHeight()-px(24),w-m,h-footerHeight()},amber,DT_CENTER);
}
void View::footer(HDC dc,int w,int y) {
    auto band=[&](int t,int b,COLORREF c) { fill(dc,{0,y+px(t),w,y+px(b)},c); };
    int row=propertyTop();
    fill(dc,{0,y,w,y+footerHeight()},gray(48));
    band(0,row+24,gray(30));
    if (!animating()) band(1,22,gray(41));
    band(row,row+23,gray(53));
    RECT property{px(8),y+px(row),px(46),y+px(row+23)};
    if (tab()==Actions) {
        if (!inlineFields) band(row+24,row+47,gray(47));
        auto face=narrow?detailFont:font;
        text(dc,tr(compactFields?L"循环":L"循环次数",L"Loops"),{px(narrow?5:8),property.top,cycleLeft(),property.bottom},ink,DT_LEFT,face);
        text(dc,tr(L"过渡",L"Mix"),{mixLabel(),property.top,mixLeft(),property.bottom},ink,DT_LEFT,face);
        const wchar_t* unit=showFrames && currentLane().frame>0?L"f":L"s";
        int end=mixLeft()+mixWidth();
        text(dc,unit,{end+px(3),property.top,end+px(12),property.bottom},muted);
        wchar_t rate[32];
        RECT track{trackRateX(),property.top,w-px(narrow?5:8),property.bottom};
        std::swprintf(rate,std::size(rate),tr(L"轨道速度 %.4g%%",L"Track speed %.4g%%"),currentLane().rate);
        auto old=SelectObject(dc,detailFont);
        SIZE size{};
        GetTextExtentPoint32W(dc,rate,int(std::wcslen(rate)),&size);
        SelectObject(dc,old);
        if (compactFields || size.cx>track.right-track.left)
            std::swprintf(rate,std::size(rate),tr(L"轨道 %.4g%%",L"Track %.4g%%"),currentLane().rate);
        text(dc,rate,track,gray(171),DT_RIGHT,detailFont);
        RECT row2=inlineFields?property:RECT{0,y+px(row+24),w,y+px(row+47)};
        text(dc,tr(L"裁入",L"In"),{inLabelX(),row2.top,inEditX(),row2.bottom},ink,DT_LEFT,face);
        if (!narrow) text(dc,unit,{inEditX()+inEditW()+px(2),row2.top,rateLabelX()-px(2),row2.bottom},muted,DT_LEFT,detailFont);
        text(dc,compactFields?tr(L"动画",L"Clip"):labels::animationSpeed(),{rateLabelX(),row2.top,rateEditX(),row2.bottom},ink,DT_LEFT,face);
        text(dc,L"%",{rateEditX()+rateEditW()+px(2),row2.top,fadeLabelX()-px(1),row2.bottom},muted,DT_LEFT,detailFont);
        text(dc,tr(L"淡出",L"Out"),{fadeLabelX(),row2.top,fadeEditX(),row2.bottom},ink,DT_LEFT,face);
        text(dc,unit,{fadeEditX()+fadeEditW()+px(2),row2.top,w-px(2),row2.bottom},muted,DT_LEFT,detailFont);
        return;
    }
    if (!narrow) {
        fill(dc,{0,property.top,px(48),property.bottom},gray(47));
        fill(dc,{px(48),property.top,px(48)+1,property.bottom},gray(36));
    }
    int right=w-px(8),center=y+px(12);
    std::wstring title;
    bool point=!selected.empty() && !selected.front().slot.empty();
    icon(dc,point?pointsFilter.icon:Icon::bone,px(14),center,point?filterTint(Points,false):gray(200));
    if (selected.empty()) title=state.dirty?tr(L"动画已更改，请重新烘焙",L"Animation changed. Rebake to update."):tr(L"选择骨骼或点附件",L"Select a bone or point");
    else {
        title=(point?tr(L"点附件: ",L"Point  "):tr(L"骨骼: ",L"Bone  "))+wide(selected.front().name);
        if (selected.size()>1) title+=tr(L" 等 ",L"  (")+std::to_wstring(selected.size())+tr(L" 项",L" total)");
        else if (point) title+=L"（"+wide(selected.front().slot)+L"）";
    }
    property.right=bakeOptionsLeft(w)-px(3);
    fittedText(dc,tr(L"烘焙继承",L"Inherit"),property,muted);
    bool notice=!status.empty();
    fittedText(dc,notice?wide(status):title,{px(24),y+px(1),right,y+px(22)},notice?amber:gray(214));
}
void View::drawControl(const DRAWITEMSTRUCT& info) {
    auto dc=info.hDC;
    auto r=info.rcItem;
    auto id=Id(info.CtlID);
    int x=(r.left+r.right)/2,y=(r.top+r.bottom)/2;
    bool disabled=info.itemState&ODS_DISABLED,pressed=info.itemState&ODS_SELECTED;
    bool focus=(info.itemState&ODS_FOCUS) && !(info.itemState&ODS_NOFOCUSRECT);
    bool over=!disabled && hoveredButton==info.hwndItem;
    wchar_t label[96]{};
    GetWindowTextW(info.hwndItem,label,96);
    if (auto page=std::find_if(std::begin(tabs),std::end(tabs),[&](auto& p){return p.id==id;});page!=std::end(tabs)) {
        bool on=id==tab();
        fill(dc,r,on?gray(58):pressed?gray(65):over?gray(54):gray(47));
        if (on) fill(dc,{0,r.bottom-px(2),r.right,r.bottom},blue);
        RECT client{};GetClientRect(root,&client);
        if (client.right>=px(language==Language::english?396:316)) {
            auto tint=id==Order?RGB(103,171,229):id==Skins?orange:id==Events?purple:(on || over || id==Actions)?white:gray(210);
            icon(dc,page->icon,x-px(id==Order && language==Language::chinese?26:15),y,tint);
            r.left+=px(18);
        }
        text(dc,label,r,on || over?white:gray(185),DT_CENTER,on?strong:font);
    } else if (auto tool=std::find_if(std::begin(tools),std::end(tools),[&](auto& t){return t.id==id;});
               tool!=std::end(tools)) {
        bool on=tool->filter!=Scope::bones && scope==tool->filter;
        bool top=!tool->label;
        fill(dc,r,!state.rig?background:top?gray(56):gray(49));
        if (on || pressed || focus || over) {
            auto c=pressed?gray(82):on?(over?RGB(64,142,212):accent):over?(top?gray(74):gray(68)):gray(71);
            auto edge=on?(over?RGB(102,172,232):accent):over?(top?gray(92):gray(86)):c;
            surface(dc,r,c,edge,px(4));
        }
        bool labels=!top && r.right>px(30);
        auto color=disabled?gray(98):on || over?white:top?gray(154):gray(200);
        bool textOnly=labels && r.right<px(45);
        auto tint=disabled || tool->filter==Scope::bones?color:filterTint(id,on || over);
        if (!textOnly) icon(dc,tool->icon,labels?px(11):x,y,tint);
        if (labels) {
            if (!textOnly) r.left=px(21);
            text(dc,tool->label,r,color,textOnly?DT_CENTER:DT_LEFT,detailFont);
        }
    } else if (id==WideTimeline || id==TimelineRange || id==AddLane || id==MainSnap || id==AutoSnap) {
        bool on=(id==MainSnap && mainSnap) || (id==AutoSnap && autoSnap) ||
                (id==TimelineRange && viewport.span<1) || (id==WideTimeline && editor);
        auto glyph=id==WideTimeline?Icon::wide:id==TimelineRange?Icon::fitTime:
                   id==AddLane?Icon::plus:id==MainSnap?Icon::join:Icon::magnet;
        fill(dc,r,timelineBar);
        if (pressed || focus || over)
            surface(dc,r,pressed?gray(66):over?gray(58):gray(55),focus?blue:over?gray(78):gray(55),px(3));
        icon(dc,glyph,x,y,disabled?gray(90):on?(over?RGB(128,205,255):RGB(92,183,255)):over?white:gray(164));
    } else if (id>=Close1 && id<=Close5) {
        fill(dc,r,gray(30));
        if (pressed || focus || over) {
            int half=std::min<int>(px(7),std::max<int>(1,(r.bottom-r.top)/2));
            surface(dc,{x-half,y-half,x+half,y+half},pressed?gray(68):gray(54),focus?blue:over?gray(74):gray(54),px(3));
        }
        icon(dc,Icon::close,x,y,pressed || focus || over?white:gray(148));
    } else if (id>=Enable1 && id<=Enable5) {
        fill(dc,r,gray(30));
        checkbox(dc,x,y,state.lanes[id-Enable1+1].enabled,over || focus);
    } else if (id>=MainLane && id<=Overlay5) {
        bool active=id==laneIds[activeTrack];
        fill(dc,r,active?accent:gray(52));
        text(dc,label,r,active?white:ink,DT_CENTER,detailFont);
    } else if (id==BoneAxes) {
        fill(dc,r,gray(49));
        surface(dc,r,pressed?gray(73):over?gray(58):gray(40),focus?blue:over?gray(102):gray(76),px(4));
        icon(dc,Icon::axes,px(12),y,over?white:ink);
        r.left=px(21);r.right-=px(3);
        text(dc,label,r,white,DT_CENTER,detailFont);
    } else if (id==LockTarget) {
        fill(dc,r,state.rig?gray(45):background);
        auto name=!state.rig?state.binding.file.filename().wstring():
                  state.layerName.empty()?state.binding.file.stem().wstring():state.layerName;
        int nameEnd=r.right-px(31);
        if (state.rig && !state.version.empty()) {
            nameEnd-=px(24);
            text(dc,wide(state.version),{r.right-px(28),0,r.right-px(6),r.bottom},muted,DT_RIGHT,detailFont);
        }
        int nameWidth=fittedText(dc,name,{px(6),0,nameEnd,r.bottom},ink);
        int lockX=px(6)+nameWidth+px(15);
        RECT lockBox{lockX-px(10),y-px(10),lockX+px(10),y+px(10)};
        if (pinned || over || pressed || focus) {
            auto bg=pressed?gray(78):pinned?(over?gray(74):gray(63)):gray(62);
            auto rim=over?(pinned?gray(96):gray(84)):focus?blue:bg;
            surface(dc,lockBox,bg,rim,px(4));
        }
        icon(dc,pinned?Icon::lock:Icon::unlock,lockX,y,pinned?(over?white:gray(245)):over || pressed || focus?white:muted);
    } else if (id==ClearSearch) {
        fill(dc,r,field);
        if (pressed || focus || over)
            surface(dc,r,pressed?gray(74):over?gray(58):gray(54),focus?blue:over?gray(76):gray(66),px(3));
        icon(dc,Icon::clearSearch,x,y,pressed || focus || over?white:gray(165));
    } else if (id==Rotate || id==ScaleInherit || id==ThreeD) {
        bool on=id==Rotate?inherit.rotate:id==ThreeD?inherit.threeD:inherit.scale;
        fill(dc,r,gray(53));
        checkbox(dc,r.left+px(6),y,on,over || focus);
        r.left+=px(17);
        text(dc,label,r,over?white:on?gray(214):gray(173));
    } else {
        bool primary=(id==Relink || id==Create || id==ControlBone || id==Apply || id==WriteMarkers || id==AddCut || id==ReplaceTexture || id==BindControl) && !disabled;
        fill(dc,r,id==Import || id==Relink?background:gray(48));
        auto bg=pressed?gray(84):primary?accent:disabled?gray(57):gray(67);
        auto fg=disabled?gray(133):primary?white:ink;
        auto border=primary?RGB(33,90,142):gray(35);
        surface(dc,r,bg,border,px(4));
        if (id==ControlBone || id==UnbindBone || id==Create || id==Refresh || id==KeySkin || id==Apply || id==ResetSkins ||
            id==AddCut || id==MergeViews || id==ReplaceTexture || id==ClearTexture ||
            id==WriteMarkers || id==ArrangeAudio || id==ClearMarkers) fittedText(dc,label,r,fg,DT_CENTER);
        else text(dc,label,r,fg,DT_CENTER,primary?strong:font);
    }
}
void View::drawRow(const DRAWITEMSTRUCT& info) {
    if (!RectVisible(info.hDC,&info.rcItem) || info.itemID>=visible.size()) return;
    auto& entry=visible[info.itemID];
    auto& row=data[entry.index];
    auto branch=entry.children;
    auto& t=row.target;
    auto dc=info.hDC;
    auto r=info.rcItem;
    bool pin=row.pin(),skin=row.kind==Node::skin,animation=row.kind==Node::action;
    bool playing=animation && currentLane().enabled && currentLane().action==t.name;
    bool checked=pin?std::find(selected.begin(),selected.end(),t)!=selected.end():
                 skin && std::find(skins.begin(),skins.end(),t.name)!=skins.end();
    bool picked=constraintPicked(row);
    bool active=row.kind==Node::slot?std::find(slots.begin(),slots.end(),t.name)!=slots.end():
                row.kind==Node::event?std::find(selectedEvents.begin(),selectedEvents.end(),t.name)!=selectedEvents.end():
                animation?std::find(actions.begin(),actions.end(),t.name)!=actions.end():
                picked || checked;
    int cy=(r.top+r.bottom)/2,rail=railWidth();
    bool hover=listMouse && GET_Y_LPARAM(*listMouse)>=r.top && GET_Y_LPARAM(*listMouse)<r.bottom &&
               hoveredRow()==int(info.itemID);
    bool clipEnd=std::find(clipEndRows.begin(),clipEndRows.end(),int(info.itemID))!=clipEndRows.end();
    fill(dc,r,active?accent:(hover || clipEnd)?gray(62):(info.itemState&ODS_FOCUS)?gray(54):background);
    drawRail(dc,rail,r.top,r.bottom);
    auto drawPill=[&](const RECT& box,bool interactive) {
        if (!interactive || !hover || GetCapture() || !listMouse) return false;
        POINT mp{GET_X_LPARAM(*listMouse),GET_Y_LPARAM(*listMouse)};
        if (!PtInRect(&box,mp)) return false;
        COLORREF fillCol=active?RGB(72,146,212):gray(80);
        COLORREF edgeCol=active?RGB(108,174,232):gray(96);
        surface(dc,box,fillCol,edgeCol,px(4));
        return true;
    };
    if (skin) {
        const auto& current=state.currentSkins();
        bool applied=current.empty()?t.name=="default":std::find(current.begin(),current.end(),t.name)!=current.end();
        bool hotDot=hover && !GetCapture() && listMouse && GET_X_LPARAM(*listMouse)<rail;
        if (hotDot) {
            int half=px(7);
            surface(dc,{rail/2-half,cy-half,rail/2+half,cy+half},gray(62),gray(90),px(4));
        }
        icon(dc,applied?Icon::activeDot:Icon::dot,rail/2,cy,applied?(hotDot?white:gray(180)):hotDot?gray(165):gray(66));
    }
    int a=arrow(entry.depth);
    bool closed=branch && folds().count({row.kind,t.name});
    if (branch) {
        RECT arrowBox{a-px(6),cy-px(7),a+px(6),cy+px(7)};
        bool hotArrow=drawPill(arrowBox,true);
        icon(dc,closed?Icon::right:Icon::down,a,cy,active || hotArrow?white:gray(140));
    }
    int x=row.kind==Node::slot?rail+px(13):a+px(14);
    Icon symbol=Icon::bone;
    COLORREF tint=gray(200);
    switch (row.kind) {
    case Node::bone: {
        auto& b=state.rig->bones[row.rigIndex];
        symbol=b.length==0?Icon::zeroBone:Icon::bone;
        auto c=b.rgba;
        tint=(c&255)?RGB(c>>24,c>>16,c>>8):white;
        break;
    }
    case Node::root: symbol=Icon::root;tint=gray(230);break;
    case Node::point: symbol=pointsFilter.icon;tint=filterTint(Points,active);break;
    case Node::ik: symbol=Icon::ik;tint=RGB(255,86,13);break;
    case Node::path: symbol=Icon::path;tint=RGB(255,161,8);break;
    case Node::physics: symbol=Icon::physics;tint=RGB(62,207,137);break;
    case Node::slider: symbol=Icon::slider;tint=RGB(186,245,0);break;
    case Node::transform: symbol=Icon::transform;tint=RGB(228,233,24);break;
    case Node::slot: symbol=Icon::slot;tint=gray(245);break;
    case Node::skinFolder:case Node::actionFolder: symbol=Icon::directory;tint=RGB(197,182,90);break;
    case Node::skin: symbol=Icon::skin;tint=orange;break;
    case Node::event: symbol=Icon::event;tint=purple;break;
    case Node::action: symbol=Icon::action;tint=playing?(active?RGB(180,228,255):blue):RGB(218,232,237);break;
    default: break;
    }
    icon(dc,symbol,x,cy,active && !pin && !skin && !playing?white:tint);
    r.left=x+px(11);r.right-=px(10);
    bool swept=row.kind==Node::slot && sweepFirst>=0 && (sweepSelection && sweepFirst==sweepLast
        ?active:int(info.itemID)>=sweepFirst && int(info.itemID)<=sweepLast);
    bool hidden=row.kind==Node::slot && (swept && sweep==Sweep::visibility
        ?!sweepOn:state.slotHidden(t.name));
    bool solo=row.kind==Node::slot && !hidden && (swept && sweep==Sweep::solo
        ?sweepOn:state.slotSolo(t.name));
    if (constraintPage() && branch) {
        text(dc,std::to_wstring(branch),r,muted,DT_RIGHT,detailFont);
        r.right-=px(36);
    } else if (guidePage()) {
        if (row.kind==Node::slot) {
            auto slotSwitch=[&](int cx,Icon glyph,bool on) {
                int half=px(7);
                surface(dc,{cx-half,cy-half,cx+half,cy+half},gray(31),gray(31),px(4));
                if (on) icon(dc,glyph,cx,cy,gray(185));
            };
            slotSwitch(rail/4,Icon::eye,!hidden);
            slotSwitch(rail*3/4,Icon::solo,solo);
            const auto& parts=state.binding.parts;
            int i=partIndex(parts,t.name);
            int edge=r.right;
            if (i>=0 && !(swept && removesPart(i)) && !parts[i].fixed) {
                fill(dc,{0,r.bottom-px(1),edge,r.bottom},green);
                fill(dc,{px(3),r.bottom-px(3),rail-px(3),r.bottom},green);
            }
            if (draggingPart>=0 && partDrop==int(info.itemID))
                fill(dc,{0,r.bottom-px(2),edge,r.bottom},blue);
        }
        auto badges=rowBadges(int(info.itemID),info.rcItem,dc);
        if (!badges.partLabel.empty())
            text(dc,badges.partLabel,badges.partLabelRect,filterTint(layeredFilter.id,active),DT_RIGHT,detailFont);
        for (const auto& b:badges.items) {
            bool hotBadge=drawPill(b.rect,b.interactive);
            int bx=(b.rect.left+b.rect.right)/2,by=(b.rect.top+b.rect.bottom)/2;
            switch (b.kind) {
            case BadgeKind::boneBaked:
                icon(dc,bakedFilter.icon,bx,by,filterTint(Linked,active));
                break;
            case BadgeKind::boneControl:
                icon(dc,controlFilter.icon,bx,by,filterTint(Controlled,active));
                break;
            case BadgeKind::constraintControl:
            case BadgeKind::constraintParam:
                icon(dc,Icon::link,bx,by,active?RGB(183,244,208):green);
                break;
            case BadgeKind::slotMissing:
                icon(dc,Icon::missingImage,x+px(5),cy+px(5),RGB(255,82,82));
                break;
            case BadgeKind::slotRemove:
                icon(dc,Icon::close,bx,by,active || hotBadge?white:muted);
                break;
            case BadgeKind::slotLayer:
                icon(dc,layeredFilter.icon,bx,by,filterTint(layeredFilter.id,active));
                break;
            case BadgeKind::slotTexture:
                if (auto* tex=state.slotTexture(t.name))
                    icon(dc,replacedFilter.icon,bx,by,tex->layer || active?filterTint(replacedFilter.id,active):gray(128));
                break;
            case BadgeKind::slotClip:
                icon(dc,Icon::clipping,bx,cy+px(1),RGB(207,59,59));
                break;
            case BadgeKind::slotPath:
                icon(dc,Icon::pathAttachment,bx,cy+px(1),RGB(255,153,12));
                break;
            default: break;
            }
        }
        r.right=badges.textRight;
    } else if (animation) {
        text(dc,formatTime(row.duration),r,active?white:gray(148),DT_RIGHT,detailFont);
        r.right-=px(48);
    }
    auto name=wide(row.label());
    if (row.kind==Node::point && scope!=Scope::bones) name+=L"（"+wide(t.slot)+L"）";
    bool bold=active || playing || row.kind==Node::root || (constraintPage() && branch);
    bool slotDim=row.kind==Node::slot && !active &&
        (hidden || (!solo && state.soloActive()));
    text(dc,name,r,active?white:slotDim?gray(116):bold?gray(235):ink,DT_LEFT,bold?strong:font);
}
void View::drawTrack(HDC dc) {
    RECT r{};GetClientRect(get(List),&r);
    if (visible.empty()) {
        if (tab()!=Order) {
            r.left=railWidth();
            drawRail(dc,r.left,r.top,r.bottom);
        }
        text(dc,tr(L"无匹配项",L"No matches"),r,muted,DT_CENTER);
        return;
    }
    RECT last{};
    SendMessageW(get(List),LB_GETITEMRECT,visible.size()-1,LPARAM(&last));
    if (last.bottom<r.bottom) {
        drawRail(dc,railWidth(),last.bottom,r.bottom);
        if (animating() && r.bottom-last.bottom>rowHeight())
            text(dc,tr(L"拖到轨道或双击追加",L"Drag to a track or double-click to append"),{railWidth(),last.bottom,r.right,last.bottom+rowHeight()},muted,DT_CENTER,detailFont);
    }
    if (dragState.kind==Gesture::drop && !actions.empty()) {
        POINT p=pointer;
        MapWindowPoints(root,get(List),&p,1);
        if (PtInRect(&r,p)) {
            int w=std::min(px(130),int(r.right)),h=rowHeight();
            int x=std::min(int(p.x)+px(8),int(r.right)-w),y=std::max(0,int(p.y)-h-px(4));
            surface(dc,{x,y,x+w,y+h},RGB(102,75,38),amber,px(4));
            text(dc,(dragState.replacing?tr(L"替换  ",L"Replace  "):L"+  ")+wide(actions.front()),{x+px(6),y,x+w-px(4),y+h},white,DT_LEFT,detailFont);
        }
    }
    auto bar=scroll();
    if (bar.maxTop) surface(dc,bar.thumb,gray(78),gray(78),px(4));
}
}
