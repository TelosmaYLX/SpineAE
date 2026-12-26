#include "panel/drawing.h"
#include <windowsx.h>
#include "panel/view.h"
#include "shared/text.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <objidl.h>
#include <gdiplus.h>

namespace sae::ae::panel {
void View::drawRuler(HDC dc) {
    auto r=strip();
    int w=r.right-r.left;
    if (w<=0) return;
    double first=visibleStart(),span=visibleEnd()-first;
    double ideal=span*px(48)/w;
    double base=std::pow(10.,std::floor(std::log10(ideal)));
    double step=base*(ideal<=base?1:ideal<=base*2?2:ideal<=base*5?5:10);
    auto bar=rangeBar();
    auto rail=bar.track,thumb=bar.thumb;
    InflateRect(&rail,0,-px(3));
    InflateRect(&thumb,0,-px(3));
    fill(dc,rail,gray(49));
    fill(dc,thumb,gray(dragState.kind==Gesture::navigate?125:94));
    fill(dc,{thumb.left,thumb.top,thumb.left+px(3),thumb.bottom},blue);
    fill(dc,{thumb.right-px(3),thumb.top,thumb.right,thumb.bottom},blue);
    int top=bar.track.bottom;
    bool labels=r.top-top>=px(21);
    auto& lane=currentLane();
    bool frames=showFrames && lane.frame>0;
    if (labels) text(dc,frames?tr(L"帧",L"Fr"):tr(L"秒",L"Sec"),{px(6),top,r.left-px(12),r.top-px(7)},frames?blue:muted,DT_CENTER,detailFont);
    auto old=SelectObject(dc,detailFont);
    int last=px(34);
    if (frames) {
        double f0=first/lane.frame,f1=visibleEnd()/lane.frame;
        double minStep=(f1-f0)*px(44)/w;
        constexpr double nice[]={1,2,5,10,15,20,30,50,60,100,120,150,240,300,600,1200,3000,6000};
        double fstep=nice[std::size(nice)-1];
        for (double s:nice) if (s>=minStep) { fstep=s; break; }
        for (double i=std::ceil(f0/fstep-1e-8);i*fstep<=f1+fstep*1e-8;++i) {
            double t=i*fstep*lane.frame;
            int x=timeX(t);
            fill(dc,{x,r.top-px(4),x+1,r.top},gray(110));
            if (!labels) continue;
            auto value=std::to_wstring(std::llround(i*fstep));
            SIZE size{};
            if (!GetTextExtentPoint32W(dc,value.c_str(),int(value.size()),&size)) continue;
            int half=(size.cx+1)/2+1;
            if (x-half<last || x+half>r.right+px(6)) continue;
            text(dc,value,{x-half,top,x+half+1,r.top-px(7)},muted,DT_CENTER,detailFont);
            last=x+half+px(5);
        }
    } else {
        int digits=std::clamp(int(-std::floor(std::log10(step))),0,4);
        for (double i=std::ceil(first/step-1e-8);i*step<=visibleEnd()+step*1e-8;++i) {
            int x=timeX(i*step);
            fill(dc,{x,r.top-px(4),x+1,r.top},gray(110));
            if (!labels) continue;
            wchar_t value[32]{};
            int n=std::swprintf(value,32,L"%.*f",digits,i==0?0.:i*step);
            SIZE size{};
            if (n<=0 || !GetTextExtentPoint32W(dc,value,n,&size)) continue;
            int half=(size.cx+1)/2+1;
            if (x-half<last || x+half>r.right+px(6)) continue;
            text(dc,value,{x-half,top,x+half+1,r.top-px(7)},muted,DT_CENTER,detailFont);
            last=x+half+px(5);
        }
    }
    SelectObject(dc,old);
}
void View::drawSequence(HDC dc) {
    auto r=strip();
    fill(dc,{0,timelineTop,r.right+px(6),timelineBottom()+px(4)},gray(30));
    fill(dc,{0,timelineTop+1,r.right+px(6),r.top-ruler-1},timelineBar);
    int divider=toolLeft-px(5);
    fill(dc,{divider,timelineTop+px(5),divider+1,timelineTop+px(18)},gray(68));
    auto& focus=currentLane();
    if (focus.end<=focus.start) {
        text(dc,tr(L"暂无可用时间段",L"No available range"),r,muted,DT_CENTER);return;
    }
    drawRuler(dc);
    bool editing=dragState.valid && dragState.kind!=Gesture::pick && dragState.kind!=Gesture::pending && dragState.kind!=Gesture::batch;
    bool blocked=dragState.occupied || ((dragState.kind==Gesture::move || dragState.kind==Gesture::batch) && !dragState.valid && moveOp.edit);
    auto color=blocked?RGB(240,122,98):amber;
    auto target=editing?dropTrack:activeTrack;
    auto label=!focus.enabled && !focus.clips.empty()?std::wstring(tr(L"轨道已关闭",L"Track disabled")):
               clipIndex()<0?std::wstring{}:wide(focus.clips[clipIndex()].name);
    int left=px(7),right=divider-px(5);
    if (dragState.kind==Gesture::scrub) {
        label=formatTime(preview);
    } else if (dragState.kind==Gesture::drop && dragState.replacing) {
        label=dragState.valid?tr(L"替换 ",L"Replace ")+wide(state.lanes[dropTrack].clips[moving].name):tr(L"拖到轨道上要替换的动画",L"Drop on a clip to replace it");
    } else if (editing) {
        if (dragState.kind==Gesture::trimIn) {
            label=tr(L"裁入 ",L"Trim ")+formatTime(moveOp.range.in);
        } else {
            label=formatTime(dragState.kind==Gesture::trim?preview-focus.clips[moving].at:preview);
        }
        if (dragState.kind==Gesture::move) {
            const wchar_t* action=moveOp.reorder>=0?tr(L"调序 ",L"Reorder "):activeTrack!=target?tr(L"移轨 ",L"Move "):nullptr;
            if (action) {
                auto full=action+label;
                auto old=SelectObject(dc,detailFont);
                SIZE size{};
                GetTextExtentPoint32W(dc,full.c_str(),int(full.size()),&size);
                SelectObject(dc,old);
                if (size.cx<=right-left) label=full;
            }
        }
    } else if (dragState.stepping) {
        label=cycle(activeTrack,moving)>=focus.frame?tr(L"空间不足一轮",L"No room for one cycle"):tr(L"无法按整轮调整",L"Cannot snap to cycles");
    } else if (dragState.kind==Gesture::drop) label=dragState.occupied?tr(L"起点已占用",L"Start time taken"):tr(L"拖到轨道",L"Drop on a track");
    else if (blocked) label=wide(moveOp.edit->error);
    bool dragging=dragState.kind==Gesture::move || dragState.kind==Gesture::drop || dragState.kind==Gesture::trim || dragState.kind==Gesture::trimIn;
    bool notice=!dragging && dragState.kind!=Gesture::scrub && !status.empty();
    if (notice) label=wide(status);
    if (editing && dragState.stepping && dragState.stepLimited) label=tr(L"已到整轮上限",L"Cycle limit reached");
    if (dragState.kind==Gesture::scrub || dragging || notice || right-left>=px(32))
        text(dc,label,{left,timelineTop,right,r.top-ruler},dragState.kind==Gesture::scrub?RGB(124,196,240):dragging || notice?color:ink,DT_LEFT,detailFont);
    for (size_t n=0;n<state.lanes.size();++n) {
        if (openTracks[n]) drawLane(dc,n,n==target);
    }
    int x=std::min(timeX(preview),int(r.right)-1);
    if (dragState.kind==Gesture::drop && editing && !dragState.replacing) {
        auto lane=strip(dropTrack);
        double length=dropLength();
        double end=length>0?preview+length:focus.end;
        for (auto& c:state.lanes[dropTrack].clips) if (c.at>preview) end=std::min(end,c.at);
        int edge=std::max(x+1,timeX(end));
        surface(dc,{x,lane.top,edge,lane.bottom},RGB(102,75,38),amber,px(3));
        text(dc,wide(actions.front()),{x+px(3),lane.top,edge-px(3),lane.bottom},white,DT_CENTER,detailFont);
    }
    auto head=playhead(focus.now);
    if (!IsRectEmpty(&head)) fill(dc,head,RGB(124,196,240));
    if (dragState.kind==Gesture::box && !IsRectEmpty(&marquee)) {
        Gdiplus::Graphics g(dc);
        Gdiplus::SolidBrush tint(Gdiplus::Color(45,79,163,245));
        Gdiplus::Pen border(Gdiplus::Color(79,163,245));
        Gdiplus::Rect box(marquee.left,marquee.top,marquee.right-marquee.left-1,marquee.bottom-marquee.top-1);
        g.FillRectangle(&tint,box);
        g.DrawRectangle(&border,box);
    }
    if (dragState.kind==Gesture::batch && dragState.valid && dragState.seam) {
        int guide=timeX(*dragState.seam);
        fill(dc,{guide,r.top,guide+px(1),timelineBottom()},green);
    }
    if (dragState.kind==Gesture::batch || dragState.replacing || (!editing && !blocked)) return;
    auto lane=strip(dropTrack);
    fill(dc,{x,lane.top,x+px(2),lane.bottom},color);
    fill(dc,{x-px(2),lane.top,x+px(4),lane.top+px(3)},color);
    if (editing && dragState.seam) {
        int guide=timeX(*dragState.seam);
        fill(dc,{guide,r.top,guide+px(1),timelineBottom()},green);
        fill(dc,{guide-px(3),lane.top,guide+px(4),lane.top+px(3)},green);
    }
    if (editing && dragState.kind!=Gesture::drop) {
        int left=dragState.kind==Gesture::trim?timeX(focus.clips[moving].at):x;
        int end=x;
        if (dragState.kind==Gesture::move || dragState.kind==Gesture::trimIn) {
            auto i=moveOp.edit->selected;
            end=timeX(shownEnd(dropTrack,i));
        }
        fill(dc,{left,lane.top,end,lane.top+px(2)},amber);
        fill(dc,{left,lane.bottom-px(2),end,lane.bottom},amber);
    }
}
void View::drawLane(HDC dc,size_t n,bool selected) {
    auto r=strip(n);
    if (r.right-r.left<px(1) || !RectVisible(dc,&r)) return;
    RECT dirty{};
    GetClipBox(dc,&dirty);
    auto& lane=state.lanes[n];
    fill(dc,r,field);
    auto& clips=shownClips(n);
    constexpr int edgeTone=19;
    auto boundary=[&](int x) {
        int width=px(1);
        int left=std::clamp(x-width/2,int(r.left),int(r.right)-width);
        fill(dc,{left,r.top,left+width,r.bottom},gray(edgeTone));
    };
    bool batch=dragState.kind==Gesture::batch && dragState.valid && moveOp.edit;
    bool movingClip=(batch || (dragState.valid && (dragState.kind==Gesture::move || dragState.kind==Gesture::trimIn) && moveOp.edit)) && moveOp.edit->lane(n);
    auto& picked=dragState.kind==Gesture::box?boxSelection:batch?moveOp.edit->selection:group;
    if (clips.empty()) {
        if (!movingClip && !(dragState.kind==Gesture::drop && dragState.valid && n==dropTrack))
            text(dc,tr(L"拖入动画",L"Drop animation"),r,muted,DT_CENTER,detailFont);
        return;
    }
    for (int i=0;i<int(clips.size());++i) {
        auto& clip=clips[i];
        double at=clip.at,end=i+1<int(clips.size())?clips[i+1].at:lane.end;
        bool trimming=dragState.valid && dragState.kind==Gesture::trim && n==activeTrack && moving==i;
        double duration=shownEnd(n,i)-at;
        end=std::min(end,at+duration);
        int x=timeX(at),right=timeX(end);
        if (right<=x || right+px(1)<dirty.left || x-px(1)>dirty.right) continue;
        bool current=dragState.kind==Gesture::box || !picked.empty()?picked.count({n,i})!=0:
                     selected && i==(movingClip?moveOp.edit->selected:clipIndex());
        auto color=movingClip && current?RGB(102,75,38):!lane.enabled?gray(48):current?RGB(40,96,134):n==1?RGB(47,82,73):n==2?RGB(83,65,99):RGB(57,73,82);
        if (dragState.kind==Gesture::drop && dragState.replacing && dragState.valid && n==dropTrack && i==moving) {
            surface(dc,{x,r.top,right-1,r.bottom},RGB(102,75,38),amber,px(3));
            text(dc,wide(actions.front()),{x+px(3),r.top,right-px(3),r.bottom},white,DT_CENTER,detailFont);
            continue;
        }
        bool missing=state.missingAction(clip.name);
        if (missing) color=current?RGB(153,62,65):RGB(105,48,50);
        fill(dc,{x,r.top,right,r.bottom},color);
        if (i || (clip.mix>0 && canMix(n,i))) {
            double blend=shownMix(n,i);
            int mix=std::min(right,timeX(at+blend));
            if (blend>0 && mix>x) {
                // Preserve the slope when only part of the transition is visible.
                auto heightAt=[&](double t) {
                    return float(r.top+(r.bottom-r.top-1)*std::clamp((t-at)/blend,0.,1.));
                };
                Gdiplus::Graphics g(dc);
                g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                float y0=heightAt(visibleStart()),y1=heightAt(std::min(end,visibleEnd()));
                Gdiplus::PointF wedge[]={{float(x),y0},{float(mix),y1},{float(mix),float(r.bottom)},{float(x),float(r.bottom)}};
                Gdiplus::SolidBrush tint(Gdiplus::Color(!lane.enabled?36:current?75:98,128,164,199));
                g.FillPolygon(&tint,wedge,4);
                Gdiplus::Pen pen(Gdiplus::Color(edgeTone,edgeTone,edgeTone),dpi/96.f);
                g.DrawLine(&pen,float(x),y0,float(mix-1),y1);
            }
        }
        if (clip.range.fadeOut>0 && clip.range.length>0) {
            double fadeStart=std::max(at,end-clip.range.fadeOut);
            int fx=std::max(x,timeX(fadeStart));
            if (right>fx) {
                auto heightAt=[&](double t) {
                    return float(r.top+(r.bottom-r.top-1)*std::clamp((t-fadeStart)/clip.range.fadeOut,0.,1.));
                };
                Gdiplus::Graphics g(dc);
                g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                float y0=heightAt(std::max(fadeStart,visibleStart())),y1=heightAt(std::min(end,visibleEnd()));
                Gdiplus::PointF wedge[]={{float(fx),y0},{float(right),y1},{float(right),float(r.bottom)},{float(fx),float(r.bottom)}};
                Gdiplus::SolidBrush tint(Gdiplus::Color(!lane.enabled?36:current?75:98,215,158,108));
                g.FillPolygon(&tint,wedge,4);
                Gdiplus::Pen pen(Gdiplus::Color(edgeTone,edgeTone,edgeTone),dpi/96.f);
                g.DrawLine(&pen,float(fx),y0,float(right-1),y1);
            }
        }
        if (inView(at)) boundary(x);
        if (clip.range.flip && right-x>px(10))
            fill(dc,{x+px(2),r.top,x+px(9),r.top+px(2)},green);
        if (clip.range.in>1e-6 && right-x>px(10))
            fill(dc,{x+px(2),r.top+px(clip.range.flip?3:0),x+px(9),r.top+px(clip.range.flip?5:2)},amber);
        // Keep the incoming label clear of the outgoing end line.
        int labelX=x,labelRight=right;
        int edge=i?endX(n,i-1):-1;
        if (edge>x && edge<right) {
            if (right-edge>=edge-x) labelX=edge+px(1);
            else labelRight=edge-px(1);
        }
        bool showTime=labelRight-labelX>=px(54) && laneHeight>=px(29);
        int inset=showTime?std::max(0,int(r.bottom-r.top-px(28))/2):0;
        int labelEnd=showTime?r.top+inset+px(15):r.bottom;
        if (labelRight-labelX>=px(22))
            text(dc,(missing?tr(L"缺失  ",L"Missing  "):L"")+wide(clip.name),{labelX+px(4),r.top+inset,labelRight-px(4),labelEnd},
                 current?white:!lane.enabled?muted:ink,DT_CENTER,current?strong:font);
        if (showTime) {
            auto sub=formatTime(duration);
            if (std::abs(clip.range.rate-1.)>1e-5 && labelRight-labelX>=px(96)) {
                wchar_t spd[24]{};
                std::swprintf(spd,std::size(spd),L" · %.3g%%",clip.range.rate*100);
                sub+=spd;
            }
            text(dc,sub,{labelX+px(2),labelEnd-px(2),labelRight-px(2),r.bottom-inset-px(1)},
                 !lane.enabled?gray(127):current?RGB(196,227,253):RGB(177,199,207),DT_CENTER,detailFont);
        }
        if (current) fill(dc,{x,r.bottom-px(2),right-1,r.bottom},movingClip?amber:blue);
        double step=cycle(n,i);
        bool repeats=(trimming && dragState.stepping) || clip.range.repeats(lane.loop);
        if (step>0 && !repeats && end-at>step+lane.frame*.5) {
            int hold=std::max(x,timeX(at+step));
            fill(dc,{hold,r.bottom-px(3),right-1,r.bottom},amber);
            if (right-hold>px(38) && right-x>px(125) && showTime)
                text(dc,tr(L"保持",L"Hold"),{hold,labelEnd-px(2),right-px(5),r.bottom-px(2)},amber,DT_RIGHT,detailFont);
        }
        if (step>0 && step>=lane.frame && step*(r.right-r.left)>px(8)*(visibleEnd()-visibleStart())) {
            double first=std::max(1.,std::ceil((visibleStart()-at)/step));
            for (double pass=first;at+pass*step<std::min(end,visibleEnd()) && (repeats || pass==1);++pass) {
                int mark=timeX(lane.snap(at+pass*step));
                if (mark>x && mark<right-1) fill(dc,{mark,r.bottom-px(5),mark+px(1),r.bottom},amber);
            }
        }
    }
    // Draw after all clip bodies so a later clip cannot cover an overlapping tail.
    for (int i=0;i<int(clips.size());++i) {
        int x=endX(n,i);
        if (x<0 || (dragState.kind==Gesture::drop && dragState.replacing && dragState.valid && n==dropTrack && i==moving)) continue;
        boundary(x);
    }
}
}
