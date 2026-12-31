#include "panel/view.h"
#include "panel/popup.h"
#include "model/params.h"
#include "shared/text.h"
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace sae::ae::panel {
// A handled Win32 message may return zero. Only nullopt continues into
// list, edit or parent processing in the window procedure.
std::optional<LRESULT> View::timelineInput(HWND hwnd,UINT msg,WPARAM w,LPARAM l,bool track) {
    if (tipTrack>=0 && (msg==WM_MOUSELEAVE || msg==WM_LBUTTONDOWN || msg==WM_MBUTTONDOWN ||
        msg==WM_RBUTTONDOWN || msg==WM_MOUSEWHEEL || msg==WM_MOUSEHWHEEL || msg==WM_KEYDOWN ||
        msg==WM_CANCELMODE || msg==WM_SHOWWINDOW)) hideClipTip();
    if (hwnd==root && msg==WM_MOUSEMOVE && tips && animating() && dragState.kind==Gesture::none &&
        !(w&(MK_LBUTTON|MK_MBUTTON|MK_RBUTTON))) hoverClip(w,l);
    if (animating() && dragState.kind==Gesture::none && (msg==WM_MOUSEWHEEL || msg==WM_MOUSEHWHEEL || msg==WM_MBUTTONDOWN)) {
        POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        if (msg!=WM_MBUTTONDOWN) ScreenToClient(root,&p);
        else if (hwnd!=root) MapWindowPoints(hwnd,root,&p,1);
        auto r=strip();
        auto& lane=currentLane();
        if (lane.end>lane.start && r.right>r.left && p.x>=r.left && p.x<r.right &&
            p.y>=r.top-ruler && p.y<timelineBottom()) {
            double delta=double(GET_WHEEL_DELTA_WPARAM(w))/WHEEL_DELTA;
            if (msg==WM_MBUTTONDOWN) {
                SetFocus(get(List));timelineKeys=true;
                pan=Pan::hand;press=p;panned=false;
                initialView=viewport;
                dragState.kind=Gesture::navigate;
                SetCapture(root);
                SetCursor(LoadCursorW(nullptr,IDC_HAND));
                return 0;
            }
            auto previous=viewport;
            if (msg==WM_MOUSEHWHEEL || (w&MK_SHIFT)) {
                double direction=msg==WM_MOUSEHWHEEL?1.:-1.;
                viewport.moveTo(viewport.left+direction*delta*.2*viewport.span);
            } else {
                double ratio=GetKeyState(VK_MENU)<0?double(p.x-r.left)/(r.right-r.left):.5;
                viewport.zoom(lane,std::pow(1.5,-delta),ratio);
            }
            finishNavigation(previous);
            return 0;
        }
    }
    if (dragState.kind!=Gesture::none && (hwnd==root || hwnd==get(List)))
        if (auto result=capturedInput(hwnd,msg,w,l)) return result;
    if (hwnd==root && animating() && state.rig && dragState.kind==Gesture::none) {
        if (msg==WM_RBUTTONUP && track) {
            POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            int n=trackAt(p);
            if (n>=0 && !state.lanes[n].clips.empty()) {
                int i=clipAt(p.x,n);
                if (i<0) return 0;
                SetFocus(get(List));
                timelineKeys=true;
                if (group.count({size_t(n),i})) {
                    Menu menu;
                    menu.add(MF_STRING,2,tr(L"复制所选动画\tCtrl+D",L"Duplicate selected clips\tCtrl+D"));
                    menu.add(MF_STRING,1,tr(L"移除所选动画\tDel",L"Remove selected clips\tDel"));
                    ClientToScreen(root,&p);
                    auto choice=menu.show(root,p);
                    if (choice==1 && !group.empty()) deleteGroup();
                    if (choice==2 && !group.empty()) shiftClips(0);
                    return 0;
                }
                chooseTrack(n);
                auto& lane=currentLane();
                auto clip=lane.clips[i];
                group.clear();selectedClip=i;clipFocus=true;clipAnchor=std::make_pair(activeTrack,i);buttons();
                int layer=state.layer;
                double first=std::max(clip.at,lane.start);
                auto title=wide(clip.name);
                Menu menu;
                menu.add(MF_DISABLED,0,title.c_str());
                menu.add(MF_STRING,1,tr(L"定位到动画开头",L"Go to clip start"));
                menu.add(clip.range.loop<0?MF_CHECKED:MF_STRING,9,n?tr(L"跟随轨道循环",L"Use track loop"):tr(L"默认循环方式",L"Default loop"));
                menu.add(clip.range.loop==0?MF_CHECKED:MF_STRING,10,tr(L"保持末帧",L"Hold last frame"));
                menu.add(clip.range.loop==1?MF_CHECKED:MF_STRING,11,tr(L"循环此动画",L"Loop clip"));
                if (clip.range.length) menu.add(MF_STRING,12,tr(L"恢复一轮时长",L"Reset to one cycle"));
                menu.add(MF_SEPARATOR,0,nullptr);
                menu.add(clip.range.flip&1?MF_CHECKED:MF_STRING,13,tr(L"水平翻转骨架",L"Flip horizontally"));
                menu.add(clip.range.flip&2?MF_CHECKED:MF_STRING,14,tr(L"垂直翻转骨架",L"Flip vertically"));
                menu.add(clip.range.rate<0?MF_CHECKED:MF_STRING,19,tr(L"倒放动画",L"Reverse clip"));
                if (clip.range.in>1e-6 || std::abs(clip.range.rate-1.)>1e-5 || clip.range.fadeOut>1e-6)
                    menu.add(MF_STRING,8,tr(L"重置裁入/速度/淡出",L"Reset trim, speed and fade"));
                if (canMix(n,i) && lane.contains(clip.at)) {
                    menu.add(MF_SEPARATOR,0,nullptr);
                    menu.add(clip.mix<0?MF_CHECKED:MF_STRING,3,!n && !i?tr(L"默认循环衔接",L"Default loop transition"):tr(L"自动过渡（按重叠）",L"Auto mix by overlap"));
                    menu.add(clip.mix==0?MF_CHECKED:MF_STRING,4,tr(L"直接切换",L"Cut"));
                    menu.add(MF_STRING,5,tr(L"过渡 0.1 秒",L"Mix 0.1 s"));
                    menu.add(MF_STRING,6,tr(L"过渡 0.3 秒",L"Mix 0.3 s"));
                    menu.add(MF_STRING,7,tr(L"过渡 0.5 秒",L"Mix 0.5 s"));
                    menu.add(MF_SEPARATOR,0,nullptr);
                }
                menu.add(MF_STRING,18,tr(L"复制动画\tCtrl+D",L"Duplicate clip\tCtrl+D"));
                menu.add(i>0?MF_STRING:MF_GRAYED,15,tr(L"前移一位",L"Move earlier"));
                menu.add(i+1<int(lane.clips.size())?MF_STRING:MF_GRAYED,16,tr(L"后移一位",L"Move later"));
                menu.add(canReplace(n,i)?MF_STRING:MF_GRAYED,17,tr(L"用列表中选中的动画替换\tAlt+拖动",L"Replace with selection\tAlt+drag"));
                menu.add(lane.contains(clip.at)?MF_STRING:MF_GRAYED,2,tr(L"移除动画\tDel",L"Remove clip\tDel"));
                ClientToScreen(root,&p);
                int choice=menu.show(root,p);
                if (layer!=state.layer || n!=int(activeTrack) || i!=clipIndex() || !(currentLane().clips[i]==clip)) return 0;
                if (choice>=9 && choice<=14) {
                    if (choice>=13) clip.range.flip^=choice==13?1:2;
                    else if (choice==12) clip.range.length=0;
                    else clip.range.loop=choice-10;
                    submit({Command::trim,layer,{},{},{clip.name},clip.at,0,size_t(n),-1,0,clip.range});
                }
                if (choice==1) submit({Command::seek,layer,{},{},{},first,0,size_t(n)});
                if (choice==2) editClip(Command::removeSwitch);
                if (choice==15 || choice==16) editClip(Command::moveSwitch,i+(choice==15?-1:1));
                if (choice==17) editClip(Command::replaceClip);
                if (choice==18) shiftClips(0);
                if (choice==19) {
                    clip.range.rate=clip.range.rate?-clip.range.rate:-1.;
                    submit({Command::trim,layer,{},{},{clip.name},clip.at,0,size_t(n),-1,0,clip.range});
                }
                if (choice==8) {
                    clip.range.in=0;clip.range.rate=1;clip.range.fadeOut=0;
                    submit({Command::trim,layer,{},{},{clip.name},clip.at,0,size_t(n),-1,0,clip.range});
                }
                constexpr double mixes[]={-1,0,.1,.3,.5};
                if (choice>=3 && choice<=7) submit({Command::transition,layer,{},{},{clip.name},clip.at,0,size_t(n),mixes[choice-3]});
                return 0;
            }
        }
        if (msg==WM_NCHITTEST || msg==WM_SETCURSOR || msg==WM_LBUTTONDOWN) {
            POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            if (msg==WM_SETCURSOR) GetCursorPos(&p);
            if (msg!=WM_LBUTTONDOWN) ScreenToClient(root,&p);
            if (p.y>=timelineTop-splitterHeight() && p.y<timelineTop) {
                if (msg==WM_NCHITTEST) return HTCLIENT;
                if (msg==WM_LBUTTONDOWN) {
                    SetFocus(get(List));
                    initialLaneHeight=laneHeight;
                    press=pointer=p;
                    SetCapture(root);
                    if (GetCapture()==root) dragState.kind=Gesture::resizeTracks;
                }
                SetCursor(LoadCursorW(nullptr,IDC_SIZENS));
                return TRUE;
            }
            if (!track) return {};
            auto r=strip();
            auto bar=rangeBar();
            if (PtInRect(&bar.track,p)) {
                if (msg==WM_NCHITTEST) return HTCLIENT;
                bool inside=PtInRect(&bar.thumb,p);
                bool left=inside && p.x<bar.thumb.left+px(5);
                bool right=inside && p.x>=bar.thumb.right-px(5);
                if (msg==WM_SETCURSOR) {
                    SetCursor(LoadCursorW(nullptr,left || right?IDC_SIZEWE:IDC_HAND));
                    return TRUE;
                }
                SetFocus(get(List));timelineKeys=true;
                initialView=viewport;
                pan=left?Pan::left:right?Pan::right:Pan::bar;
                press=p;
                if (!inside) press.x=(bar.thumb.left+bar.thumb.right)/2;
                dragState.kind=Gesture::navigate;
                SetCapture(root);
                panTo(p.x);
                return 0;
            }
            auto unitBox=unitRect();
            if (PtInRect(&unitBox,p) && currentLane().frame>0) {
                if (msg==WM_NCHITTEST) return HTCLIENT;
                if (msg==WM_SETCURSOR) { SetCursor(LoadCursorW(nullptr,IDC_HAND));return TRUE; }
                SetFocus(get(List));timelineKeys=true;
                setShowFrames(!showFrames);
                DWORD v=showFrames?1:0;
                RegSetKeyValueW(HKEY_CURRENT_USER,LR"(Software\SpineAE\Console)",L"TimeUnit",REG_DWORD,&v,sizeof(v));
                return 0;
            }
            if (p.y>=bar.track.bottom && p.y<r.top && p.x>=r.left-px(4) && p.x<r.right+px(4)) {
                if (msg==WM_NCHITTEST) return HTCLIENT;
                if (msg==WM_SETCURSOR) { SetCursor(LoadCursorW(nullptr,IDC_ARROW));return TRUE; }
                SetFocus(get(List));
                timelineKeys=true;
                dragState.kind=Gesture::scrub;
                pointer=p;
                SetCapture(root);
                scrubTo(p.x,w&MK_SHIFT,true);
                return 0;
            }
            int n=trackAt(p);
            if (p.x>=r.left && p.x<r.right && p.y>=r.top && p.y<timelineBottom()) {
                if (msg==WM_NCHITTEST) return HTCLIENT;
                bool altHeld=GetKeyState(VK_MENU)<0;
                int leftEdge=(n>=0 && altHeld)?head(p.x,n):-1;
                bool forceBox=altHeld && leftEdge<0;
                int edge=(n<0 || altHeld)?-1:tail(p.x,n);
                if (msg==WM_SETCURSOR) {
                    SetCursor(LoadCursorW(nullptr,(edge>=0 || leftEdge>=0)?IDC_SIZEWE:IDC_ARROW));return TRUE;
                }
                SetFocus(get(List));
                timelineKeys=true;
                pointer=press=p;pressMods=w&(MK_CONTROL|MK_SHIFT);
                priorSelection=selection();
                moving=n<0 || forceBox?-1:leftEdge>=0?leftEdge:edge>=0?edge:clipAt(p.x,n);
                if (moving<0) {
                    dragState.kind=Gesture::box;
                    updateBox(p);
                    SetCapture(root);
                    return 0;
                }
                dropTrack=n;
                if (edge<0 && leftEdge<0 && group.count({dropTrack,moving})) {
                    dragState.kind=Gesture::batch;moveOp.edit.reset();
                    SetCapture(root);
                    return 0;
                }
                chooseTrack(n);
                group.clear();
                body=std::abs(p.x-timeX(currentLane().clips[moving].at))>px(2);
                dragState.kind=leftEdge>=0?Gesture::trimIn:edge>=0?Gesture::trim:Gesture::pending;
                clipFocus=true;selectedClip=moving;buttons();
                SetCapture(root);
                SendMessageW(root,WM_MOUSEMOVE,w,l);
                return 0;
            }
        }
    }
    return {};
}

std::optional<LRESULT> View::capturedInput(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    if (resizingTracks()) {
        if (hwnd==root && msg==WM_CAPTURECHANGED) {
            if (resizeTimer) KillTimer(root,resizeTimer);
            resizeTimer=0;
            dragState={};
            if (laneHeight!=initialLaneHeight) resizeTracks(initialLaneHeight);
        } else if (msg==WM_CANCELMODE || (msg==WM_KEYDOWN && w==VK_ESCAPE)) {
            ReleaseCapture();
        } else if (msg==WM_SETCURSOR) {
            SetCursor(LoadCursorW(nullptr,IDC_SIZENS));
            return TRUE;
        } else if (hwnd==root && (msg==WM_MOUSEMOVE || msg==WM_LBUTTONUP || (msg==WM_TIMER && w==trackResizeTimer))) {
            if (msg==WM_MOUSEMOVE && !(w&MK_LBUTTON)) return 0;
            if (msg!=WM_TIMER) pointer.y=GET_Y_LPARAM(l);
            // Show the first change immediately, then sample only the latest position per tick.
            if (msg==WM_MOUSEMOVE && resizeTimer) return 0;
            resizeTracks(initialLaneHeight+MulDiv(press.y-pointer.y,1,rowCount()));
            if (msg==WM_MOUSEMOVE) resizeTimer=SetTimer(root,trackResizeTimer,16,nullptr);
            if (msg==WM_LBUTTONUP) {
                if (laneHeight!=initialLaneHeight) (editor?editorLaneSize:laneSize)=MulDiv(laneHeight,96,dpi);
                initialLaneHeight=laneHeight;
                ReleaseCapture();
            }
        } else return {};
        return 0;
    }
    if (msg==WM_CAPTURECHANGED) {
        if (dragState.kind==Gesture::drop) InvalidateRect(get(List),nullptr,false);
        bool trim=dragState.kind==Gesture::trim || dragState.kind==Gesture::trimIn;
        bool move=dragState.kind==Gesture::move;
        dragState={};
        if (trim) { showCycles(); showClipProps(); }
        if (trim || move) showMix();
        invalidateTimeline();
    } else if (dragState.kind!=Gesture::navigate && (w==VK_CONTROL || w==VK_SHIFT || w==VK_MENU) &&
               (msg==WM_KEYDOWN || msg==WM_KEYUP || msg==WM_SYSKEYDOWN || msg==WM_SYSKEYUP)) {
        // Resolve all held keys together and refresh a stationary drag immediately.
        bool down=msg==WM_KEYDOWN || msg==WM_SYSKEYDOWN;
        if (w==VK_MENU && (dragState.kind==Gesture::pick || dragState.kind==Gesture::drop)) dragState.replacing=down;
        WPARAM mods=MK_LBUTTON;
        if (w==VK_CONTROL?down:GetKeyState(VK_CONTROL)<0) mods|=MK_CONTROL;
        if (w==VK_SHIFT?down:GetKeyState(VK_SHIFT)<0) mods|=MK_SHIFT;
        if (dragState.kind!=Gesture::pick)
            SendMessageW(root,WM_MOUSEMOVE,mods,MAKELPARAM(pointer.x,pointer.y));
        return 0;
    } else if (dragState.kind==Gesture::box || dragState.kind==Gesture::batch) {
        if (msg==WM_CANCELMODE || ((msg==WM_KEYDOWN || msg==WM_SYSKEYDOWN) && w==VK_ESCAPE)) {
            ReleaseCapture();return 0;
        }
        if (msg==WM_MOUSEMOVE || msg==WM_LBUTTONUP) {
            if (msg==WM_MOUSEMOVE && !(w&MK_LBUTTON)) return 0;
            POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            pointer=p;
            if (dragState.kind==Gesture::box) {
                pressMods=w&(MK_CONTROL|MK_SHIFT);
                updateBox(p);
                if (msg==WM_LBUTTONUP) {
                    ReleaseCapture();
                    if (boxSelection.empty() && trackAt(press)>=0) activeTrack=trackAt(press);
                    clipAnchor.reset();
                    selectClips(std::move(boxSelection));
                }
            } else {
                bool drag=std::abs(p.x-press.x)>px(3);
                if (drag) moveGroup(p,w);
                else {dragState.valid=false;moveOp.edit.reset();}
                if (msg==WM_LBUTTONUP) {
                    bool apply=dragState.valid && std::abs(moveOp.at)>1e-5;
                    ReleaseCapture();
                    if (apply) {
                        pendingGroup=moveOp.edit;
                        submit(std::move(moveOp));
                    } else if (!drag) clickClip(dropTrack,moving);
                }
            }
            invalidateTimeline();
            return 0;
        }
        if (msg==WM_KEYDOWN || msg==WM_LBUTTONDOWN) return 0;
    } else if (dragState.kind==Gesture::navigate) {
        bool hand=pan==Pan::hand;
        if (msg==WM_CANCELMODE || (msg==WM_KEYDOWN && w==VK_ESCAPE)) {
            viewport=initialView;
            ReleaseCapture();return 0;
        }
        if (msg==WM_MOUSEMOVE || msg==(hand?WM_MBUTTONUP:WM_LBUTTONUP)) {
            if (msg==WM_MOUSEMOVE && !(w&(hand?MK_MBUTTON:MK_LBUTTON))) return 0;
            panTo(GET_X_LPARAM(l));
            if (msg!=WM_MOUSEMOVE) {
                if (hand && !panned) toggleRange();
                else finishNavigation(initialView);
                ReleaseCapture();
            }
            return 0;
        }
        if (msg==WM_SETCURSOR) {
            SetCursor(LoadCursorW(nullptr,pan==Pan::left || pan==Pan::right?IDC_SIZEWE:IDC_HAND));
            return TRUE;
        }
        if (msg==WM_LBUTTONDOWN || msg==WM_MBUTTONDOWN || msg==WM_KEYDOWN) return 0;
    } else if (msg==WM_CANCELMODE || ((msg==WM_KEYDOWN || msg==WM_SYSKEYDOWN) && w==VK_ESCAPE)) {
        ReleaseCapture();return 0;
    } else if (msg==WM_MOUSEMOVE || msg==WM_LBUTTONUP) {
        POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        if (hwnd!=root) MapWindowPoints(hwnd,root,&p,1);
        if (dragState.kind==Gesture::scrub) {
            if (msg==WM_MOUSEMOVE && !(w&MK_LBUTTON)) return 0;
            pointer=p;
            scrubTo(p.x,w&MK_SHIFT,false);
            if (msg==WM_LBUTTONUP) ReleaseCapture();
            return 0;
        }
        if (dragState.kind==Gesture::pick && (std::abs(p.x-press.x)>px(4) || std::abs(p.y-press.y)>px(4))) {
            // A modified click selects a range. Once dragged, only the grabbed
            // action follows the pointer and the modifier affects alignment.
            int row=int(SendMessageW(get(List),LB_GETCURSEL,0,0));
            if (row<0 || row>=int(visible.size())) {ReleaseCapture();return 0;}
            select(row,0,true);
            dragState.kind=Gesture::drop;
        }
        bool trim=dragState.kind==Gesture::trim;
        bool trimIn=dragState.kind==Gesture::trimIn;
        int target=dragState.replacing?trackAt(p):dragTrack(p);
        if (target>=0) {
            auto r=strip(target);
            p.x=std::clamp(p.x,r.left,std::max(r.left,r.right-(trim?0:1)));
        }
        pointer=p;
        bool precise=w&MK_CONTROL,force=w&MK_SHIFT;
        dragState.target(target,dropTrack,precise,force);
        moveOp.edit.reset();
        if (dragState.replacing) {
            moving=target<0?-1:clipAt(p.x,target);
            dragState.valid=target>=0 && canReplace(target,moving);
            if (dragState.valid) dropTrack=target;
        } else if (trimIn && dragState.valid) {
            auto& lane=currentLane();
            auto& clip=lane.clips[moving];
            double origEnd=clip.range.length>0?clip.at+clip.range.length:
                (moving+1<int(lane.clips.size())?lane.clips[moving+1].at:lane.end);
            double effRate=lane.rate*clip.range.rate*.01;
            double minAt=moving>0?lane.clips[moving-1].at+lane.frame:lane.start;
            if (!clip.range.repeats(lane.loop) && effRate>0)
                minAt=std::max(minAt,lane.snap(clip.at-clip.range.in/effRate));
            double maxAt=origEnd-lane.frame;
            dropTrack=activeTrack;
            preview=timeAt(p.x);
            if (!precise) snapEdges(p.x,force,-1);
            preview=std::clamp(preview,std::min(minAt,maxAt),maxAt);
            if (dragState.seam && preview!=*dragState.seam) dragState.seam.reset();
            if (std::abs(p.x-press.x)<px(2)) {
                dragState.valid=false;
                showClipProps();
                invalidateTimeline();
                if (msg==WM_LBUTTONUP) { ReleaseCapture(); clickClip(activeTrack,moving); }
                return 0;
            }
            double dt=preview-clip.at;
            ActionSpan nextSpan=clip.range;
            nextSpan.length=std::max(lane.frame,origEnd-preview);
            nextSpan.in=std::max(0.,clip.range.in+dt*effRate);
            moveOp={Command::trimIn,state.layer,{},{},{clip.name},preview,clip.at,activeTrack,-1,0,nextSpan};
            moveOp.edit=std::make_shared<ClipEdit>(planEdit(state.lanes,moveOp));
            dragState.valid=moveOp.edit->error.empty();
            showClipProps();
            showMix();
        } else if (dragState.valid) {
            dropTrack=target;
            if (dragState.kind==Gesture::pending && moving>=0 && (target!=int(activeTrack) || std::abs(p.x-press.x)>px(3)))
                dragState.kind=Gesture::move;
            if (dragState.kind==Gesture::pending || (dragState.kind==Gesture::trim && std::abs(p.x-press.x)<px(2))) {
                dragState.valid=false;dragState.stepping=false;dragState.seam.reset();
                if (trim) { showCycles();showMix(); }
                invalidateTimeline();
                if (msg==WM_LBUTTONUP) {
                    bool clicked=dragState.kind==Gesture::pending || dragState.kind==Gesture::trim;
                    ReleaseCapture();
                    if (clicked) clickClip(activeTrack,moving);
                }
                return 0;
            }
            int x=p.x;
            if (dragState.kind==Gesture::move && body) x+=timeX(currentLane().clips[moving].at)-press.x;
            preview=trim && x==strip().right?visibleEnd():timeAt(x);
            if (dragState.kind==Gesture::move && body && currentLane().clips[moving].at<visibleStart()) {
                double delta=(p.x-press.x)*(visibleEnd()-visibleStart())/std::max(1L,strip().right-strip().left);
                preview=currentLane().snap(currentLane().clips[moving].at+delta);
            }
            int reorder=-1;
            if (dragState.kind==Gesture::move && dropTrack==activeTrack && !(w&(MK_CONTROL|MK_SHIFT)))
                reorder=reorderTarget();
            bool vertical=dragState.kind==Gesture::move && std::abs(p.x-press.x)<px(2);
            if (vertical) { preview=currentLane().clips[moving].at;dragState.seam.reset(); }
            else if (dragState.stepping) snapCycle(x,target);
            else if (!precise) {
                snapEdges(x,force,reorder);
                if ((autoSnap || force) && !dragState.seam) snapCycle(x,target);
            }
            if (trim) {
                auto& lane=currentLane();
                double first=lane.clips[moving].at+lane.frame;
                if (!dragState.seam && !dragState.snapped && x>=strip().right-1 && viewport.span==1) preview=lane.end;
                preview=std::clamp(preview,std::min(first,lane.end),lane.end);
                dragState.valid=(!dragState.stepping || dragState.snapped>0) && preview>lane.clips[moving].at+1e-5;
                showCycles();
            }
            if (dragState.kind==Gesture::drop) {
                auto& lane=state.lanes[target];
                for (auto& c:lane.clips) if (std::abs(c.at-preview)<1e-5 ||
                    (!dragState.seam && inView(c.at) && lane.contains(c.at) && std::abs(timeX(c.at)-x)<=1)) {
                    preview=c.at;dragState.occupied=true;dragState.valid=false;break;
                }
            }
            if (dragState.kind==Gesture::move) {
                preview=std::clamp(preview,currentLane().start,std::max(currentLane().start,currentLane().end-currentLane().frame));
                previewMove(target,reorder);
            }
            if (trim || dragState.kind==Gesture::move) showMix();
        }
        if (msg==WM_LBUTTONUP) finishGesture();
        else if (dragState.kind!=Gesture::pick) {
            SetCursor(LoadCursorW(nullptr,(trim || trimIn)?IDC_SIZEWE:IDC_ARROW));
            if (dragState.kind==Gesture::drop) InvalidateRect(get(List),nullptr,false);
            // Keep every hit test and snap transition, but let WM_PAINT combine previews.
            invalidateTimeline();
        }
        return 0;
    }
    return {};
}
void View::clickClip(size_t track,int index) {
    auto key=std::make_pair(track,index);
    if ((pressMods&MK_SHIFT) && clipAnchor && clipAnchor->first==track &&
        clipAnchor->second<int(state.lanes[track].clips.size())) {
        if (!(pressMods&MK_CONTROL)) priorSelection.clear();
        for (int i=std::min(index,clipAnchor->second);i<=std::max(index,clipAnchor->second);++i)
            priorSelection.emplace(track,i);
    } else {
        clipAnchor=key;
        if (!pressMods) priorSelection.clear();
        if (!(pressMods&MK_CONTROL) || !priorSelection.erase(key)) priorSelection.insert(key);
    }
    selectClips(std::move(priorSelection));
}
void View::updateBox(POINT p) {
    auto r=strip();
    p.x=std::clamp(p.x,r.left,r.right);
    p.y=std::clamp(p.y,r.top,LONG(timelineBottom()-1));
    marquee={std::min(press.x,p.x),std::min(press.y,p.y),std::max(press.x,p.x),std::max(press.y,p.y)+1};
    if (marquee.left==marquee.right) ++marquee.right;
    boxSelection=pressMods?priorSelection:ClipSet{};
    if (marquee.right-marquee.left<=px(3) && marquee.bottom-marquee.top<=px(3)) {
        marquee={};
        return;
    }
    for (size_t n=0;n<openTracks.size();++n) {
        if (!openTracks[n]) continue;
        auto lane=strip(n);
        if (marquee.bottom<=lane.top || marquee.top>=lane.bottom) continue;
        auto& clips=state.lanes[n].clips;
        for (int i=0;i<int(clips.size());++i) {
            int x=timeX(clips[i].at),right=timeX(shownEnd(n,i));
            if (x>=right || x>=marquee.right || right<=marquee.left) continue;
            if (!pressMods || !boxSelection.erase({n,i})) boxSelection.emplace(n,i);
        }
    }
}
void View::moveGroup(POINT p,WPARAM mods) {
    auto& lane=currentLane();
    auto r=strip();
    double dx=(p.x-press.x)*(visibleEnd()-visibleStart())/std::max(1L,r.right-r.left);
    double delta=lane.frame>0?std::round(dx/lane.frame)*lane.frame:dx;
    double lo=lane.start-lane.end,hi=lane.end-lane.start;
    for (auto [n,i]:group) {
        auto at=state.lanes[n].clips[i].at;
        lo=std::max(lo,lane.start-at);
        hi=std::min(hi,lane.end-lane.frame-at);
    }
    // Snap the entire selection by one common offset, preserving inter-track spacing.
    dragState.seam.reset();
    if ((autoSnap || (mods&MK_SHIFT)) && !(mods&MK_CONTROL)) {
        std::set<double> edges{lane.start,lane.end};
        if (mods&MK_SHIFT) edges.insert(lane.snap(lane.now));
        for (size_t n=0;n<openTracks.size();++n) {
            auto& other=state.lanes[n];
            if (!openTracks[n] || !other.enabled) continue;
            for (int i=0;i<int(other.clips.size());++i) {
                if (group.count({n,i})) continue;
                auto& c=other.clips[i];
                edges.insert(c.at);
                if (c.range.length) edges.insert(c.at+c.range.length);
            }
        }
        double best=px(5)*(visibleEnd()-visibleStart())/std::max(1L,r.right-r.left);
        for (auto [n,i]:group) {
            auto& c=state.lanes[n].clips[i];
            for (double t:{c.at,c.at+c.range.length}) {
                auto edge=edges.lower_bound(t+dx-best);
                for (;edge!=edges.end() && *edge<=t+dx+best;++edge) {
                    double candidate=*edge-t;
                    if (candidate<lo || candidate>hi || std::abs(candidate-dx)>=best) continue;
                    delta=candidate;best=std::abs(candidate-dx);dragState.seam=*edge;
                }
            }
        }
    }
    delta=std::clamp(delta,lo,std::max(lo,hi));
    moveOp={Command::moveSwitch,state.layer};
    moveOp.track=activeTrack;
    moveOp.group=group;
    moveOp.at=delta;
    moveOp.edit=std::make_shared<ClipEdit>(planEdit(state.lanes,moveOp));
    dragState.valid=moveOp.edit->error.empty();
}
void View::finishGesture() {
    auto kind=dragState.kind;
    bool apply=dragState.valid,whole=dragState.stepping,replace=dragState.replacing;
    ReleaseCapture();
    if (!apply || kind==Gesture::pick || kind==Gesture::pending) return;
    if (kind==Gesture::trim) {
        auto& clip=currentLane().clips.at(moving);
        ActionSpan range=clip.range;
        range.length=preview-clip.at;
        range.loop=whole?1:clip.range.loop;
        if (std::abs(range.length-clip.range.length)<1e-8 && range.loop==clip.range.loop) return;
        submit({Command::trim,state.layer,{},{},{clip.name},clip.at,0,activeTrack,-1,0,range});
    } else if (kind==Gesture::move || kind==Gesture::trimIn) {
        commitEdit(std::move(moveOp));
    } else if (kind==Gesture::drop) {
        chooseTrack(dropTrack);
        timelineKeys=true;
        if (replace) {
            selectedClip=moving;
            editClip(Command::replaceClip);
            return;
        }
        auto& lane=currentLane();
        selectedClip=0;clipFocus=true;
        for (auto& c:lane.clips) if (c.at<preview-1e-5) ++selectedClip;
        Request op{Command::drop,state.layer,{},{},actions,preview,0,activeTrack};
        op.range={dropLength(),1};
        submit(std::move(op));
    }
}
}
