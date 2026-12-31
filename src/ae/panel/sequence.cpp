#include "panel/view.h"
#include <algorithm>
#include <cmath>
#include <cwchar>

namespace sae::ae::panel {
std::wstring View::formatTime(double value,bool unit) const {
    auto frame=currentLane().frame;
    if (showFrames && frame>0) {
        long long n=std::llround(value/frame);
        return std::to_wstring(n)+(unit?L" f":L"");
    }
    wchar_t buf[32]{};
    std::swprintf(buf,std::size(buf),unit?L"%.2f s":L"%.4g",value);
    return buf;
}
double View::parseTime(const wchar_t* text,bool& ok) const {
    wchar_t* end=nullptr;
    double value=std::wcstod(text,&end);
    ok=end!=text && !*end && std::isfinite(value);
    if (ok && showFrames && currentLane().frame>0) value*=currentLane().frame;
    return value;
}
int View::rowCount(size_t before) const {
    return int(std::count(openTracks.begin(),openTracks.begin()+before,true));
}
double View::visibleStart() const { return viewport.start(currentLane()); }
double View::visibleEnd() const { return viewport.end(currentLane()); }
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
// Zero frames duplicates the selection. A Spine track cannot hold two switches
// at one time, so place the copy in the first gap that fits the whole group.
void View::shiftClips(int frames) {
    auto clips=selection();
    auto& lane=currentLane();
    if (clips.empty() || lane.frame<=0) return;
    Request op{Command::moveSwitch,state.layer};
    op.track=clips.begin()->first;
    op.group=std::move(clips);
    op.copy=frames==0;
    op.at=frames*lane.frame;
    if (op.copy) {
        double start=lane.end,end=lane.start;
        for (auto [n,i]:op.group) {
            start=std::min(start,state.lanes[n].clips[i].at);
            end=std::max(end,shownEnd(n,i));
        }
        std::vector<std::pair<double,double>> occupied;
        for (size_t n=0;n<state.lanes.size();++n) {
            auto first=op.group.lower_bound({n,0});
            if (first==op.group.end() || first->first!=n) continue;
            auto& track=state.lanes[n];
            for (int i=0;i<int(track.clips.size());++i)
                occupied.emplace_back(track.clips[i].at,shownEnd(n,i));
        }
        std::sort(occupied.begin(),occupied.end());
        auto after=[&](double at) {
            return std::ceil((at-start)/lane.frame-1e-6)*lane.frame;
        };
        op.at=after(end);
        for (auto [at,until]:occupied) {
            if (at>=end+op.at-1e-6) break;
            if (until>start+op.at+1e-6) op.at=after(until);
        }
        if (end+op.at>lane.end+1e-6) {
            message(tr("后方空间不足","Not enough room after selection"));return;
        }
    }
    op.edit=std::make_shared<ClipEdit>(planEdit(state.lanes,op));
    if (!op.edit->error.empty()) {message(op.edit->error);return;}
    pendingGroup=op.edit;
    status.clear();
    submit(std::move(op));
}

}
