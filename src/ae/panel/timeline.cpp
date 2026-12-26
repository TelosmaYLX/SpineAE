#include "panel/view.h"
#include "panel/popup.h"
#include "model/params.h"
#include "shared/text.h"
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace sae::ae::panel {
int View::rowCount(size_t before) const {
    return int(std::count(openTracks.begin(),openTracks.begin()+before,true));
}
RECT View::strip(size_t track) const {
    RECT r{};GetClientRect(root,&r);
    int top=timelineTop+px(23)+ruler+rowCount(track)*laneHeight;
    return {px(58),top,r.right-px(6),top+laneHeight-px(2)};
}
RECT View::playhead(double at) const {
    if (!currentLane().contains(at) || !inView(at)) return {};
    auto r=strip();
    int width=std::min<int>(px(2),r.right-r.left);
    if (width<=0) return {};
    int x=std::clamp(timeX(at)-width/2,int(r.left),int(r.right)-width);
    return {x,r.top-std::min(ruler-px(12),px(8)),x+width,timelineBottom()};
}
void View::invalidateTimeline() const {
    RECT r{};
    GetClientRect(root,&r);
    r.top=timelineTop;
    r.bottom=timelineBottom()+px(4);
    InvalidateRect(root,&r,false);
}
int View::trackAt(POINT p) const {
    for (int n=0;n<int(state.lanes.size());++n) {
        if (!openTracks[n]) continue;
        auto r=strip(n);
        if (PtInRect(&r,p)) return n;
    }
    return -1;
}
int View::dragTrack(POINT p) const {
    if (dragState.kind==Gesture::trim || dragState.kind==Gesture::trimIn) return int(activeTrack);
    if (dragState.kind==Gesture::pick) return -1;
    int hit=trackAt(p);
    int margin=laneHeight/4;
    if (dragState.kind==Gesture::drop) {
        // Until the list item reaches a lane there is no drop destination.
        if (dragState.valid || dragState.occupied) {
            auto r=strip(dropTrack);
            InflateRect(&r,margin,margin);
            if (PtInRect(&r,p)) return int(dropTrack);
        }
        return hit;
    }
    // Keep the last lane across gaps and outside the timeline. A grab near
    // an edge needs the same freedom to drift as one in the middle.
    auto dy=std::abs(p.y-press.y);
    if (hit<0 || hit==int(dropTrack)) return int(dropTrack);
    if (hit==int(activeTrack) && dy<=margin) return hit;
    if (hit!=int(activeTrack) && dy<=laneHeight/2) return int(dropTrack);
    auto r=strip(hit);
    return p.y>=r.top+margin && p.y<r.bottom-margin?hit:int(dropTrack);
}
View::RangeBar View::rangeBar() const {
    auto r=strip();
    r.top-=ruler;
    r.bottom=r.top+px(12);
    // Reserve a grabbable centre even when four frames span less than a pixel.
    int travel=std::max(1,int(r.right-r.left)-px(18));
    auto thumb=r;
    thumb.left+=std::lround(viewport.left*travel);
    thumb.right-=std::lround((1-viewport.left-viewport.span)*travel);
    return {r,thumb,travel};
}
void View::finishNavigation(Viewport previous) {
    if (viewport.span==1 && previous.span<1) lastDetail=previous;
    if ((previous.span<1)!=(viewport.span<1)) {
        EnableWindow(get(TimelineRange),TRUE);
        InvalidateRect(get(TimelineRange),nullptr,false);
    }
    invalidateTimeline();
}
void View::toggleRange() {
    auto previous=viewport;
    viewport=previous.span<1?Viewport{}:lastDetail;
    finishNavigation(previous);
}
void View::panTo(int x) {
    int dx=x-press.x;
    auto bar=rangeBar();
    double delta=double(dx)/bar.travel;
    if (pan==Pan::hand) {
        if (!panned && std::abs(dx)<px(3)) return;
        panned=true;
        delta=-dx*initialView.span/std::max(1L,bar.track.right-bar.track.left);
    }
    viewport=initialView;
    if (pan==Pan::left) viewport.trimLeft(currentLane(),delta);
    else if (pan==Pan::right) viewport.trimRight(currentLane(),delta);
    else viewport.moveTo(initialView.left+delta);
    invalidateTimeline();
}
double View::visibleStart() const { return viewport.start(currentLane()); }
double View::visibleEnd() const { return viewport.end(currentLane()); }
int View::timeX(double at) const {
    auto r=strip();
    return r.left+viewport.offset(currentLane(),at,r.right-r.left);
}
double View::timeAt(int x) const {
    auto r=strip();
    return viewport.timeAt(currentLane(),x-r.left,r.right-r.left);
}
void View::revealClip(int index) {
    auto& lane=currentLane();
    if (viewport.span>=1 || index<0 || index>=int(lane.clips.size())) return;
    double at=lane.clips[index].at;
    if (at>=visibleStart() && at<visibleEnd()) return;
    hideClipTip();
    viewport.moveTo((at-lane.start)/(lane.end-lane.start)-viewport.span*.15);
}
int View::clipAt(int x,size_t track,int tolerance) const {
    auto& lane=state.lanes[track];
    for (int i=int(lane.clips.size())-1;i>=0;--i) {
        auto& c=lane.clips[i];
        if (c.at>=visibleEnd() || x<timeX(c.at)-tolerance) continue;
        return !c.range.length || x<timeX(c.at+c.range.length)?i:-1;
    }
    return -1;
}
double View::shownEnd(size_t track,int index) const {
    auto& clips=shownClips(track);
    auto& clip=clips[index];
    if (dragState.kind==Gesture::trim && dragState.valid && track==activeTrack && moving==index) return preview;
    if (clip.range.length>0) return clip.at+clip.range.length;
    if (index+1==int(clips.size())) return state.lanes[track].end;
    // Without a fixed length the outgoing pose continues through the incoming mix.
    auto& next=clips[index+1];
    double end=next.at+shownMix(track,index+1);
    if (next.range.length>0) end=std::min(end,next.at+next.range.length);
    if (index+2<int(clips.size())) end=std::min(end,clips[index+2].at);
    return std::min(end,state.lanes[track].end);
}
int View::endX(size_t track,int index) const {
    double end=shownEnd(track,index);
    return inView(end)?timeX(end):-1;
}
int View::tail(int x,size_t track) const {
    auto& clips=shownClips(track);
    int nearest=-1,distance=px(6)+1;
    for (int i=0;i<int(clips.size());++i) {
        auto at=clips[i].at;
        // The shared boundary moves the next clip. Just inside it trims the previous one.
        if (inView(at) && std::abs(timeX(at)-x)<=px(1)) return -1;
        int edge=endX(track,i);
        if (edge<0 || !state.lanes[track].contains(at) || x>edge+px(3)) continue;
        if (i+1<int(clips.size()) && x>=timeX(clips[i+1].at) && edge<=timeX(clips[i+1].at)) continue;
        int d=std::abs(edge-x);
        if (d<distance && x>=(timeX(at)+edge+1)/2) {nearest=i;distance=d;}
    }
    return nearest;
}
int View::head(int x,size_t track) const {
    auto& clips=shownClips(track);
    int nearest=-1,distance=px(5)+1;
    for (int i=0;i<int(clips.size());++i) {
        auto at=clips[i].at;
        if (!inView(at) || !state.lanes[track].contains(at)) continue;
        int left=timeX(at),right=timeX(shownEnd(track,i));
        if (x<left-px(2) || x>left+px(5) || x>=(left+right)/2) continue;
        int d=std::abs(left-x);
        if (d<distance) { nearest=i; distance=d; }
    }
    return nearest;
}
double View::cycle(size_t track,int index) const {
    auto& lane=state.lanes[track];
    if (!state.rig || !lane.uniform || index<0 || !lane.rate) return 0;
    auto& clips=shownClips(track);
    if (index>=int(clips.size())) return 0;
    double effRate=std::abs(lane.rate*clips[index].range.rate);
    if (!effRate) return 0;
    for (auto& a:state.rig->actions) if (a.name==clips[index].name)
        return actionPeriod(a.duration)*100/effRate;
    return 0;
}
int View::reorderTarget() const {
    int over=clipAt(pointer.x,activeTrack);
    if (over<0 || over==moving) return -1;
    auto& clips=currentLane().clips;
    auto& c=clips[over];
    double end=over+1<int(clips.size())?clips[over+1].at:currentLane().end;
    if (c.range.length) end=std::min(end,c.at+c.range.length);
    int left=timeX(c.at),right=timeX(end);
    int depth=over<moving?right-pointer.x:pointer.x-left;
    return depth>=std::min(px(8),(right-left)/4)?over:-1;
}
double View::scrubTime(int x,bool snap) const {
    auto t=timeAt(x);
    if (!snap) return t;
    int nearest=px(8)+1;
    auto align=[&](double at) {
        if (!inView(at) || !currentLane().contains(at)) return;
        int d=std::abs(timeX(at)-x);
        if (d<nearest) {nearest=d;t=at;}
    };
    align(currentLane().start);
    for (size_t n=0;n<openTracks.size();++n) if (openTracks[n] && state.lanes[n].enabled)
        for (auto& clip:state.lanes[n].clips) {
            align(clip.at);
            if (clip.range.length>0) align(state.lanes[n].snap(clip.at+clip.range.length));
        }
    return t;
}
void View::scrubTo(int x,bool snap,bool force) {
    auto r=strip();
    double at=scrubTime(std::clamp<int>(x,r.left,r.right),snap);
    if (!force && at==preview) return;
    preview=at;
    syncTime(Playback::sequenceTime(at,state.period));
    RECT label{0,timelineTop,toolLeft,r.top-ruler};
    InvalidateRect(root,&label,false);
    submit({Command::seek,state.layer,{},{},{},at});
}
void View::chooseTrack(size_t n) {
    if (n==activeTrack) return;
    pendingGroup.reset();group.clear();activeTrack=n;selectedClip=-2;clipFocus=false;
    status.clear();buttons();
}
int View::clipIndex() const {
    auto& lane=currentLane();
    if (selectedClip==-2) {
        int index=lane.current();
        return index<0 && lane.clips.size()==1 && lane.enabled?0:index;
    }
    return selectedClip<int(lane.clips.size())?selectedClip:-1;
}
void View::showCycles() {
    auto field=get(Cycles);
    if (GetFocus()==field) return;
    auto& lane=currentLane();
    int i=clipIndex();
    bool enabled=state.rig && i>=0 && lane.enabled;
    EnableWindow(field,enabled);
    std::wstring value;
    if (enabled) {
        auto& c=lane.clips[i];
        editCycles={Command::trim,state.layer,{},{},{c.name},c.at,0,activeTrack};
        double period=cycle(activeTrack,i);
        bool trimming=dragState.kind==Gesture::trim && dragState.valid && moving==i;
        double length=trimming?preview-c.at:c.range.length;
        if (trimming && dragState.stepping) value=std::to_wstring(dragState.snapped);
        else if (!c.range.repeats(lane.loop)) value=L"1";
        else if (period>0 && length>0) {
            double count=length/period;
            auto whole=std::round(count);
            if (whole>=1 && std::abs(count-whole)*period<=lane.frame*.5+1e-6)
                value=std::to_wstring(int(whole));
            else {
                wchar_t buf[32]{};
                std::swprintf(buf,32,L"%.3g",count);
                value=buf;
            }
        }
    }
    if (enabled && value.empty()) value=L"—";
    if (windowText(field)!=value) SetWindowTextW(field,value.c_str());
}
bool View::canMix(size_t track,int index) const {
    if (index!=0) return index>0;
    return track?state.lanes[track].keyedStart:loopTransition(shownClips(track),state.period)>=0;
}
double View::shownMix(size_t track,int index) const {
    auto& clips=shownClips(track);
    auto& clip=clips[index];
    if (!track && !index) return std::max(0.,loopTransition(clips,state.period));
    auto prior=index?&clips[index-1]:nullptr;
    auto duration=[&](const Switch& current,const Switch* previous) {
        return current.transition(0,previous,track!=0,state.lanes[track].frame).duration;
    };
    if (dragState.kind==Gesture::trim && dragState.valid && track==activeTrack && (moving==index || moving==index-1)) {
        auto trimmed=clips[moving];
        trimmed.natural=false;
        trimmed.range.length=preview-trimmed.at;
        return moving==index?duration(trimmed,prior):duration(clip,&trimmed);
    }
    return duration(clip,prior);
}
void View::showMix() {
    if (GetFocus()==get(MixEdit)) return;
    bool movingClip=dragState.kind==Gesture::move && dragState.valid && moveOp.edit;
    size_t track=movingClip?dropTrack:activeTrack;
    auto& lane=state.lanes[track];
    int index=movingClip?moveOp.edit->selected:clipIndex();
    auto clip=canMix(track,index)?&shownClips(track)[index]:nullptr;
    bool editable=clip && lane.contains(clip->at);
    EnableWindow(get(MixEdit),editable);
    if (editable && !movingClip) editMix={Command::transition,state.layer,{},{},{clip->name},clip->at,0,track,clip->mix};
    auto label=formatTime(editable?shownMix(track,index):0.,false);
    if (windowText(get(MixEdit))!=label) SetWindowTextW(get(MixEdit),label.c_str());
}
void View::showClipProps() {
    auto& lane=currentLane();
    int i=clipIndex();
    bool enabled=state.rig && i>=0 && lane.enabled;
    for (auto id:{InEdit,RateEdit,FadeEdit}) EnableWindow(get(id),enabled);
    std::wstring inText,rateText,fadeText;
    if (enabled) {
        auto& c=lane.clips[i];
        editSpan={Command::trim,state.layer,{},{},{c.name},c.at,0,activeTrack,-1,0,c.range};
        bool trimming=dragState.kind==Gesture::trimIn && dragState.valid && moveOp.edit && moving==i;
        inText=formatTime(trimming?moveOp.range.in:c.range.in,false);
        wchar_t buf[32]{};
        std::swprintf(buf,std::size(buf),L"%.4g",c.range.rate*100);
        rateText=buf;
        fadeText=formatTime(c.range.fadeOut,false);
    }
    auto sync=[&](Id id,const std::wstring& value) {
        auto w=get(id);
        if (GetFocus()==w) return;
        if (windowText(w)!=value) SetWindowTextW(w,value.c_str());
    };
    sync(InEdit,inText);
    sync(RateEdit,rateText);
    sync(FadeEdit,fadeText);
}
}
