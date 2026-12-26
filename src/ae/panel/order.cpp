#include "panel/view.h"
#include "panel/dialog.h"
#include "shared/text.h"
#include <windowsx.h>
#include <algorithm>
#include <iterator>

namespace sae::ae::panel {
namespace {
bool available(const Parts& parts,const std::vector<std::string>& names,bool fixed=false) {
    auto freeSlot=[&](const auto& name){return partIndex(parts,name)<0;};
    if (fixed) return !names.empty() && std::all_of(names.begin(),names.end(),freeSlot);
    return std::any_of(names.begin(),names.end(),freeSlot);
}
}

int View::partLabelWidth(int width) const {
    return std::max(px(60),std::min(px(138),width*2/5));
}

View::RowBadges View::rowBadges(int visibleRow,RECT r,HDC dc) const {
    RowBadges out{};
    out.textRight=r.right-px(10);
    if (!state.rig || visibleRow<0 || visibleRow>=int(visible.size())) return out;
    const auto& row=data[visible[visibleRow].index];
    int cy=(r.top+r.bottom)/2;
    auto pill=[&](int cx,int halfW,int halfH) { return RECT{cx-halfW,cy-halfH,cx+halfW,cy+halfH}; };
    if (constraintPage() && row.parent>=0) {
        if (state.constraintSlot(row.kind,row.target.name)>=0) {
            auto box=pill(r.right-px(16),px(9),px(8));
            out.items.push_back({row.kind==Node::ik?BadgeKind::constraintControl:BadgeKind::constraintParam,box,true});
            out.textRight=box.left-px(4);
        }
        return out;
    }
    if (row.pin()) {
        int cx=r.right-px(16);
        if (state.bound(row.target)) {
            auto box=pill(cx,px(9),px(8));
            out.items.push_back({BadgeKind::boneBaked,box,true});
            cx-=px(20);
            out.textRight=box.left-px(4);
        }
        if (row.kind==Node::bone && state.boneDriverSlot(row.target.name)>=0) {
            auto box=pill(cx,px(9),px(8));
            out.items.push_back({BadgeKind::boneControl,box,true});
            out.textRight=box.left-px(4);
        }
        return out;
    }
    if (row.kind!=Node::slot) return out;
    auto& rig=*state.rig;
    auto& slot=rig.slots[row.rigIndex];
    bool clip=std::any_of(rig.clipping.begin(),rig.clipping.end(),[&](auto& c){return c.start==row.rigIndex;});
    if (slot.missingImage) {
        int mx=railWidth()+px(13);
        out.items.push_back({BadgeKind::slotMissing,{mx-px(7),cy-px(7),mx+px(10),cy+px(10)},false});
    }
    bool selected=std::find(slots.begin(),slots.end(),slot.name)!=slots.end();
    bool swept=sweepFirst>=0 && (sweepSelection && sweepFirst==sweepLast
        ?selected:visibleRow>=sweepFirst && visibleRow<=sweepLast);
    const auto& parts=state.binding.parts;
    int partIdx=partIndex(parts,slot.name);
    bool showPart=partIdx>=0 && !(swept && removesPart(partIdx));
    int nextRight=r.right-px(7);
    HDC canvas=nullptr;
    auto acquireDC=[&]()->HDC {
        if (!canvas) canvas=dc?dc:GetDC(get(List));
        return canvas;
    };
    if (showPart) {
        const auto& p=parts[partIdx];
        auto removeBox=pill(r.right-px(16),px(9),px(8));
        out.items.push_back({BadgeKind::slotRemove,removeBox,true});
        out.partLabel=p.name.empty()?std::wstring(tr(L"分层",L"Split")):wide(p.name);
        if (p.fixed && p.name.empty()) {
            auto group=std::count_if(parts.begin(),parts.begin()+partIdx,[](auto& part){return part.fixed;});
            out.partLabel=tr(L"固定 ",L"Fixed ")+std::to_wstring(group+1);
        }
        auto old=SelectObject(acquireDC(),detailFont);
        SIZE size{};
        GetTextExtentPoint32W(canvas,out.partLabel.c_str(),int(out.partLabel.size()),&size);
        SelectObject(canvas,old);
        int end=r.right-px(27);
        int minStart=r.right-partLabelWidth(r.right)+px(21);
        int start=std::max<LONG>(minStart,end-size.cx);
        out.partLabelRect={start,r.top,end,r.bottom};
        auto layerBox=pill(start-px(11),px(9),px(8));
        out.items.push_back({BadgeKind::slotLayer,layerBox,true});
        nextRight=layerBox.left-px(3);
    }
    int left=railWidth()+px(13)+px(11),step=px(14);
    int inlineCount=int(clip)+int(slot.hasPath);
    if (state.slotTexture(slot.name)) {
        int room=nextRight-left-inlineCount*step-px(4);
        if (room>=px(18)) {
            auto texBox=pill(nextRight-px(9),px(9),px(8));
            out.items.push_back({BadgeKind::slotTexture,texBox,true});
            nextRight=texBox.left-px(4);
        }
    }
    out.textRight=nextRight;
    if (clip || slot.hasPath) {
        out.textRight-=inlineCount*step;
        auto label=wide(slot.name);
        auto old=SelectObject(acquireDC(),selected?strong:font);
        SIZE size{};
        GetTextExtentPoint32W(canvas,label.c_str(),int(label.size()),&size);
        SelectObject(canvas,old);
        int ix=std::min<int>(left+size.cx,out.textRight)+px(1);
        if (clip) {
            bool hasEnd=std::any_of(rig.clipping.begin(),rig.clipping.end(),[&](auto& c){return c.start==row.rigIndex && c.end>=0;});
            out.items.push_back({BadgeKind::slotClip,{ix,cy-px(8),ix+step,cy+px(8)},hasEnd});
            ix+=step;
        }
        if (slot.hasPath) out.items.push_back({BadgeKind::slotPath,{ix,cy-px(8),ix+step,cy+px(8)},false});
    }
    if (canvas && !dc) ReleaseDC(get(List),canvas);
    return out;
}

View::BadgeKind View::hoveredBadge() const {
    if (!listMouse || GetCapture()) return BadgeKind::none;
    POINT p{GET_X_LPARAM(*listMouse),GET_Y_LPARAM(*listMouse)};
    RECT r{};
    int i=rowAt(p,&r);
    if (i<0) return BadgeKind::none;
    auto& entry=visible[i];
    auto& row=data[entry.index];
    int rail=railWidth();
    if (row.kind==Node::skin && p.x<rail) return BadgeKind::skinDot;
    if (entry.children) {
        int a=arrow(entry.depth),cy=(r.top+r.bottom)/2;
        RECT box{a-px(6),cy-px(7),a+px(6),cy+px(7)};
        if (PtInRect(&box,p)) return BadgeKind::foldArrow;
    }
    if (!guidePage()) return BadgeKind::none;
    auto badges=rowBadges(i,r);
    for (const auto& b:badges.items)
        if (b.interactive && PtInRect(&b.rect,p)) return b.kind;
    return BadgeKind::none;
}

bool View::rowBadgeInput(UINT msg,WPARAM w,LPARAM l) {
    if (!guidePage()) return false;
    auto list=get(List);
    POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
    auto bar=scroll();
    if (bar.maxTop && p.x>=bar.thumb.left-px(2)) {
        if (msg==WM_MOUSEMOVE) hideClipTip();
        return false;
    }
    bool hover=msg==WM_MOUSEMOVE;
    if (hover) {
        if (tipTrack>=0 && clipTip.hwnd==list && PtInRect(&clipTip.rect,p)) {
            relayTip(w,l);
            return false;
        }
        hideClipTip();
    } else if (w&(MK_SHIFT|MK_CONTROL)) return false;
    RECT r{};
    int i=rowAt(p,&r);
    if (i<0) return false;
    auto badges=rowBadges(i,r);
    const RowBadge* hit=nullptr;
    for (const auto& b:badges.items) if (PtInRect(&b.rect,p)) { hit=&b; break; }
    if (!hit) return false;
    auto& row=data[visible[i].index];
    std::vector<std::string> ends;
    if (hit->kind==BadgeKind::slotClip) {
        auto& rig=*state.rig;
        for (auto& c:rig.clipping) if (c.start==row.rigIndex && c.end>=0) {
            auto& name=rig.slots.at(c.end).name;
            if (std::find(ends.begin(),ends.end(),name)==ends.end()) ends.push_back(name);
        }
    }
    if (hover) {
        std::wstring text;
        switch (hit->kind) {
        case BadgeKind::boneControl:
            text=tr(L"控制层（点击选中）",L"Control layer (click to select)");
            break;
        case BadgeKind::boneBaked:
            text=tr(L"已烘焙（点击选中空对象）",L"Baked null (click to select)");
            break;
        case BadgeKind::constraintControl:
            text=tr(L"IK 控制层（点击选中）",L"IK control layer (click to select)");
            break;
        case BadgeKind::constraintParam:
            text=tr(L"已绑定（点击定位效果参数）",L"Bound (click to reveal effect)");
            break;
        case BadgeKind::slotMissing:
            text=tr(L"该插槽有图像缺失",L"This slot has missing images");
            break;
        case BadgeKind::slotTexture:
            if (auto* tex=state.slotTexture(row.target.name)) {
                if (tex->precomp)
                    text=tr(L"替换合成：",L"Texture comp: ")+textureLayerLabel(tex->layerNumber,tex->layerName)+tr(L"（点击打开）",L" (click to open)");
                else if (tex->layer)
                    text=tr(L"替换图层：",L"Texture layer: ")+textureLayerLabel(tex->layerNumber,tex->layerName)+tr(L"（点击选中）",L" (click to select)");
                else text=tr(L"未指定替换图层（点击设置）",L"No texture layer (click to set)");
            }
            break;
        case BadgeKind::slotLayer: {
            int pi=partIndex(state.binding.parts,row.target.name);
            if (pi>=0)
                text=tr(L"分层图层：",L"Split layer: ")+wide(state.binding.parts[pi].layerName(state.binding.file))+tr(L"（点击选中）",L" (click to select)");
            break;
        }
        case BadgeKind::slotRemove: {
            int pi=partIndex(state.binding.parts,row.target.name);
            if (pi>=0)
                text=state.binding.parts[pi].fixed?tr(L"取消提取此插槽",L"Release slot"):tr(L"移除分层",L"Remove split");
            break;
        }
        case BadgeKind::slotClip:
        case BadgeKind::slotPath: {
            bool clip=hit->kind==BadgeKind::slotClip;
            text=clip?tr(L"该插槽包含裁剪",L"This slot contains clipping"):tr(L"该插槽包含路径",L"This slot contains a path");
            if (!ends.empty()) {
                text+=tr(L"\n结束插槽  ",L"\nEnd slot  ");
                for (size_t j=0;j<ends.size();++j) {
                    if (j) text+=tr(L"、",L", ");
                    text+=wide(ends[j]);
                }
                for (int j=0;j<int(visible.size());++j) {
                    auto& name=data[visible[j].index].target.name;
                    if (std::find(ends.begin(),ends.end(),name)==ends.end()) continue;
                    clipEndRows.push_back(j);
                    invalidateRow(j);
                }
            }
            break;
        }
        default: break;
        }
        if (!text.empty()) {
            showTip(list,hit->rect,text,int(Binding::trackCount));
            relayTip(w,l);
        }
        return false;
    }
    if (!hit->interactive || hit->kind==BadgeKind::slotRemove) return false;
    if (msg==WM_LBUTTONDBLCLK) return true;
    if (hit->kind==BadgeKind::slotClip) {
        if (ends.empty()) return false;
        int choice=1;
        if (ends.size()>1) {
            Menu menu;
            for (size_t j=0;j<ends.size();++j) menu.add(MF_STRING,int(j+1),wide(ends[j]).c_str());
            ClientToScreen(list,&p);
            choice=menu.show(root,p);
        }
        if (choice) {
            SetFocus(list);
            pickSlot(ends[choice-1],false);
        }
        return true;
    }
    SetFocus(list);
    SendMessageW(list,LB_SETCURSEL,i,0);
    select(i,0,true);
    switch (hit->kind) {
    case BadgeKind::boneControl:
        focusRequested=false;
        send(Command::selectBoneControl,{row.target.name});
        return true;
    case BadgeKind::boneBaked:
        focusRequested=false;
        send(Command::selectBaked);
        return true;
    case BadgeKind::constraintControl:
        focusRequested=false;
        send(Command::selectControl,{row.target.name});
        return true;
    case BadgeKind::constraintParam:
        revealDriver(row);
        return true;
    case BadgeKind::slotLayer:
        focusRequested=false;
        send(Command::selectSplitLayer,{row.target.name});
        return true;
    case BadgeKind::slotTexture:
        if (auto* tex=state.slotTexture(row.target.name)) {
            if (tex->precomp) { focusRequested=false; send(Command::openTextureComp,{row.target.name}); }
            else if (tex->layer) { focusRequested=false; send(Command::selectTextureLayer,{row.target.name}); }
            else send(Command::replaceSlotTexture,{row.target.name});
        }
        return true;
    default: return false;
    }
}

void View::layerButtons() {
    EnableWindow(get(AddCut),available(state.binding.parts,slots));
    EnableWindow(get(MergeViews),!state.binding.parts.empty());
    EnableWindow(get(ReplaceTexture),slots.size()==1);
    EnableWindow(get(ClearTexture),std::any_of(slots.begin(),slots.end(),[&](auto& s){
        return state.slotTexture(s)!=nullptr;
    }));
}

void View::editParts(Parts next) {
    if (state.binding.parts==next) return;
    Request request{Command::split,state.layer};
    request.layers=std::make_shared<LayerEdit>(LayerEdit{state.binding.parts,std::move(next)});
    deselect();
    SetFocus(get(List));
    submit(std::move(request));
}

void View::addParts(bool fixed) {
    const auto& parts=state.binding.parts;
    if (!available(parts,slots,fixed)) return;
    auto next=parts;
    if (fixed) next.push_back({slots,true});
    else {
        auto at=std::find_if(next.begin(),next.end(),[](auto& p){return p.fixed;});
        Parts additions;
        for (auto& slot:slots)
            if (partIndex(parts,slot)<0) additions.push_back({{slot}});
        next.insert(at,std::make_move_iterator(additions.begin()),std::make_move_iterator(additions.end()));
    }
    editParts(std::move(next));
}
void View::renamePart(int i) {
    if (i<0 || i>=int(state.binding.parts.size())) return;
    auto next=state.binding.parts;
    auto& part=next[i];
    auto name=wide(part.layerName(state.binding.file));
    if (editLayerName(root,name)) {
        part.name=utf8(name);
        editParts(std::move(next));
    }
}
void View::removeParts(const std::vector<std::string>& names) {
    auto next=state.binding.parts;
    for (auto& part:next) {
        auto& members=part.slots;
        members.erase(std::remove_if(members.begin(),members.end(),[&](auto& member){
            return std::find(names.begin(),names.end(),member)!=names.end();
        }),members.end());
    }
    next.erase(std::remove_if(next.begin(),next.end(),[](auto& p){return p.slots.empty();}),next.end());
    editParts(std::move(next));
}

void View::toggleSlots(const std::vector<std::string>& names) {
    if (names.empty()) return;
    auto next=state.currentHidden();
    bool anyVisible=std::any_of(names.begin(),names.end(),[&](auto& s){
        return std::find(next.begin(),next.end(),s)==next.end();
    });
    for (auto& name:names) {
        auto it=std::find(next.begin(),next.end(),name);
        if (anyVisible && it==next.end()) next.push_back(name);
        else if (!anyVisible && it!=next.end()) next.erase(it);
    }
    send(Command::slotVisibility,std::move(next));
}

// Keep the list's normal keyboard navigation, selection and scrollbar. Only
// intercept commands and the visible divider, label and removal hotspots.
bool View::orderInput(UINT msg,WPARAM w,LPARAM l) {
    const auto& parts=state.binding.parts;
    auto list=get(List);
    auto name=[&](int i)->const std::string& {return data[visible[i].index].target.name;};
    if (sweepFirst>=0) {
        bool cancel=msg==WM_CAPTURECHANGED || msg==WM_CANCELMODE || (msg==WM_KEYDOWN && w==VK_ESCAPE);
        if (msg==WM_MOUSEMOVE || msg==WM_LBUTTONUP) {
            RECT r{};GetClientRect(list,&r);
            int y=GET_Y_LPARAM(l);
            if (msg==WM_MOUSEMOVE && (y<0 || y>=r.bottom))
                scrollTo(int(SendMessageW(list,LB_GETTOPINDEX,0,0))+(y<0?-1:1));
            int row=rowAt({px(9),std::clamp<LONG>(y,0,std::max(0L,r.bottom-1))});
            if (row<0 && y>=0) row=int(visible.size())-1;
            if (row>=0 && (row<sweepFirst || row>sweepLast)) {
                sweepFirst=std::min(sweepFirst,row);
                sweepLast=std::max(sweepLast,row);
                InvalidateRect(list,nullptr,FALSE);
            }
            if (msg==WM_MOUSEMOVE) return true;
        } else if (!cancel) return msg==WM_KEYDOWN || msg==WM_CONTEXTMENU;
        std::vector<std::string> changed;
        if (!cancel) {
            auto include=[&](const std::string& slot) {
                if (sweep==Sweep::remove) {
                    if (removesPart(partIndex(parts,slot))) changed.push_back(slot);
                } else if (sweep==Sweep::solo) {
                    if (!state.slotHidden(slot) && state.slotSolo(slot)!=sweepOn) changed.push_back(slot);
                } else if (state.slotHidden(slot)==sweepOn) changed.push_back(slot);
            };
            if (sweepSelection && sweepFirst==sweepLast) {
                for (auto& slot:slots) include(slot);
            } else for (int i=sweepFirst;i<=sweepLast;++i) include(name(i));
        }
        sweepFirst=sweepLast=-1;
        if (GetCapture()==list) ReleaseCapture();
        InvalidateRect(list,nullptr,FALSE);
        if (!changed.empty()) {
            if (sweep==Sweep::remove) removeParts(changed);
            else if (sweep==Sweep::solo) send(Command::soloSlot,std::move(changed));
            else toggleSlots(changed);
        }
        return true;
    }
    if (draggingPart>=0) {
        if (msg==WM_CAPTURECHANGED || msg==WM_CANCELMODE || (msg==WM_KEYDOWN && w==VK_ESCAPE)) {
            draggingPart=partDrop=-1;
            if (GetCapture()==list) ReleaseCapture();
            InvalidateRect(list,nullptr,FALSE);
            return true;
        }
        if (msg==WM_KEYDOWN || msg==WM_CONTEXTMENU) return true;
        if (msg==WM_MOUSEMOVE || msg==WM_LBUTTONUP) {
            RECT r{};GetClientRect(list,&r);
            int y=GET_Y_LPARAM(l);
            if (msg==WM_MOUSEMOVE && (y<0 || y>=r.bottom))
                scrollTo(int(SendMessageW(list,LB_GETTOPINDEX,0,0))+(y<0?-1:1));
            auto row=rowAt({px(30),std::clamp<LONG>(y,0,std::max(0L,r.bottom-1))});
            if (std::abs(y-partPressY)<px(3) || (row>=0 && partIndex(parts,name(row))>=0)) row=-1;
            partDrop=row;
            if (msg==WM_LBUTTONUP) {
                int index=draggingPart;
                ReleaseCapture();
                if (row>=0 && index<int(parts.size())) {
                    auto next=parts;
                    next[index].slots[0]=name(row);
                    editParts(std::move(next));
                }
            } else {
                SetCursor(LoadCursorW(nullptr,IDC_SIZENS));
                InvalidateRect(list,nullptr,FALSE);
            }
            return true;
        }
    }
    if (msg==WM_KEYDOWN && GetKeyState(VK_CONTROL)>=0 && GetKeyState(VK_SHIFT)>=0 && GetKeyState(VK_MENU)>=0) {
        int i=slots.size()==1?partIndex(parts,slots.front()):-1;
        if (w==VK_RETURN && i>=0) {renamePart(i);return true;}
        if (w==VK_DELETE && !slots.empty()) {removeParts(slots);return true;}
        if (w==VK_INSERT) {addParts(false);return true;}
        if (w=='H' && !slots.empty()) {toggleSlots(slots);return true;}
    }
    if (msg==WM_CHAR && (w=='h' || w=='H')) return true;
    if (msg==WM_CONTEXTMENU) {
        POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        int row=contextRow(p);
        if (row>=0 && std::find(slots.begin(),slots.end(),name(row))==slots.end()) {
            SendMessageW(list,LB_SETCURSEL,row,0);
            select(row,0,true);
        }
        int i=slots.size()==1?partIndex(parts,slots.front()):-1;
        Menu menu;
        if (i>=0) {
            menu.add(MF_STRING,3,tr(L"重命名图层\tEnter",L"Rename layer\tEnter"));
            menu.add(MF_STRING,4,parts[i].fixed?tr(L"取消提取此插槽\tDel",L"Release slot\tDel"):tr(L"移除分层\tDel",L"Remove split\tDel"));
            if (parts[i].slots.size()>1) menu.add(MF_STRING,7,tr(L"取消整组提取",L"Release group"));
        } else {
            UINT flags=available(parts,slots)?MF_STRING:MF_GRAYED;
            menu.add(flags,1,(std::wstring(labels::addSplit())+L"\tIns").c_str());
            menu.add(available(parts,slots,true)?MF_STRING:MF_GRAYED,2,tr(L"提取为独立图层",L"Extract as layer"));
            if (std::any_of(slots.begin(),slots.end(),[&](auto& slot){return partIndex(parts,slot)>=0;}))
                menu.add(MF_STRING,4,tr(L"移除所选分层\tDel",L"Remove selected splits\tDel"));
        }
        if (!slots.empty()) {
            bool anyVisible=std::any_of(slots.begin(),slots.end(),[&](auto& s){return !state.slotHidden(s);});
            menu.add(MF_SEPARATOR,0,nullptr);
            if (slots.size()==1) {
                auto* tex=state.slotTexture(slots.front());
                menu.add(MF_STRING,13,labels::textureReplacement(tex!=nullptr));
                if (tex) {
                    if (tex->precomp) menu.add(MF_STRING,15,tr(L"打开替换合成",L"Open texture comp"));
                    else if (tex->layer) menu.add(MF_STRING,16,tr(L"选中替换图层",L"Select texture layer"));
                    menu.add(MF_STRING,17,tr(L"定位效果参数",L"Reveal effect parameter"));
                    menu.add(MF_STRING,19,tr(L"重置贴图变换",L"Reset texture transform"));
                }
            }
            if (IsWindowEnabled(get(ClearTexture))) menu.add(MF_STRING,18,labels::restoreTexture());
            menu.add(MF_SEPARATOR,0,nullptr);
            menu.add(MF_STRING,12,tr(L"烘焙为形状图层",L"Bake to shape layers"));
            menu.add(MF_STRING,20,tr(L"烘焙为蒙版路径",L"Bake to mask paths"));
            menu.add(MF_STRING,8,slots.size()>1?(anyVisible?tr(L"隐藏所选插槽\tH",L"Hide selected slots\tH"):tr(L"显示所选插槽\tH",L"Show selected slots\tH")):
                                                (anyVisible?tr(L"隐藏此插槽\tH",L"Hide slot\tH"):tr(L"显示此插槽\tH",L"Show slot\tH")));
            menu.add(MF_STRING,9,tr(L"插入显隐关键帧",L"Keyframe visibility"));
        }
        if (!state.currentHidden().empty()) menu.add(MF_STRING,10,tr(L"显示全部插槽",L"Show all slots"));
        if (state.visKeyed) menu.add(MF_STRING,11,tr(L"清除显隐关键帧",L"Clear visibility keys"));
        switch (menu.show(root,p)) {
        case 1: addParts(false);break;
        case 2: addParts(true);break;
        case 3: renamePart(i);break;
        case 4: removeParts(slots);break;
        case 7: removeParts(parts[i].slots);break;
        case 8: toggleSlots(slots);break;
        case 9: send(Command::slotVisKey,state.currentHidden());break;
        case 10: send(Command::slotVisibility,{});break;
        case 11: send(Command::clearSlotVisKeys);break;
        case 12: send(Command::bakeShapes,slots);break;
        case 20: send(Command::bakeMasks,slots);break;
        case 13: send(Command::replaceSlotTexture,{slots.front()});break;
        case 15: send(Command::openTextureComp,{slots.front()});break;
        case 16: send(Command::selectTextureLayer,{slots.front()});break;
        case 17: {
            Request req{Command::revealDriver,state.layer};
            req.constraints={{Node::slot,slots.front()}};
            submit(std::move(req));
            break;
        }
        case 18: send(Command::restoreSlotTexture,slots);break;
        case 19: send(Command::resetSlotTextureTransform,{slots.front()});break;
        }
        return true;
    }
    if (msg!=WM_LBUTTONDOWN && msg!=WM_LBUTTONDBLCLK) return false;
    POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
    auto bar=scroll();
    if (bar.maxTop && p.x>=bar.thumb.left-px(2)) return false;
    RECT r{};
    int row=rowAt(p,&r);
    if (row<0) return false;
    bool twice=msg==WM_LBUTTONDBLCLK;
    int closePart=p.x>=r.right-px(26)?partIndex(parts,name(row)):-1;
    bool edge=p.y>=r.bottom-px(3) || (row>0 && p.y<r.top+px(3));
    if (closePart>=0 || (!edge && p.x<railWidth())) {
        if (twice) return true;
        sweep=closePart>=0?Sweep::remove:p.x<railWidth()/2?Sweep::visibility:Sweep::solo;
        sweepFixed=closePart>=0 && parts[closePart].fixed;
        if (sweep==Sweep::solo && state.slotHidden(name(row))) return true;
        SetFocus(list);
        sweepFirst=sweepLast=row;
        sweepSelection=std::find(slots.begin(),slots.end(),name(row))!=slots.end();
        sweepOn=sweep==Sweep::solo?!state.slotSolo(name(row)):state.slotHidden(name(row));
        SetCapture(list);
        InvalidateRect(list,nullptr,FALSE);
        return true;
    }
    if (w&(MK_SHIFT|MK_CONTROL)) return false;
    if (row>0 && p.y<r.top+px(3)) --row;
    int i=partIndex(parts,name(row));
    if (twice && edge) {
        if (i<0) {select(row,0,true);addParts(false);}
        else if (!parts[i].fixed) removeParts(parts[i].slots);
        return true;
    }
    bool label=p.x>=r.right-partLabelWidth(r.right);
    if (i>=0 && label && twice) {renamePart(i);return true;}
    if (i>=0 && !parts[i].fixed && (edge || p.x<railWidth() || label)) {
        SetFocus(list);
        SendMessageW(list,LB_SETCURSEL,row,0);
        select(row,0,true);
        draggingPart=i;partDrop=-1;partPressY=p.y;
        SetCapture(list);
        return true;
    }
    return false;
}
}
