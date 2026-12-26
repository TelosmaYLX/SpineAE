#include "panel/view.h"
#include "panel/popup.h"
#include "model/params.h"
#include "shared/text.h"
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace sae::ae::panel {
void View::snapEdges(int x,bool force,int reorder) {
    auto& lane=state.lanes[dropTrack];
    auto held=dragState.seam;
    dragState.seam.reset();
    int best=px(8)+1;
    auto catchEdge=[&](double at,double guide) {
        if (!inView(guide) || !inView(at)) return;
        int distance=std::abs(timeX(at)-x);
        // A wider release zone keeps the join stable while crossing it.
        if (held && *held==guide && distance<=px(15)) distance=-1;
        if (distance>=best) return;
        best=distance;
        preview=at;
        dragState.seam=guide;
    };
    bool trim=dragState.kind==Gesture::trim,move=dragState.kind==Gesture::move;
    bool left=dragState.kind==Gesture::trimIn;
    bool alignEdges=autoSnap || force;
    bool lift=move && activeTrack==dropTrack;
    double length=(trim || left)?0:move?currentLane().clips[moving].range.length:dropLength();
    int count=int(lane.clips.size());
    if (force) {
        // Shift targets the displayed AE time as well as the layer's in/out points.
        auto marker=[&](double t) {
            if (left) { catchEdge(t,t);return; }
            if (trim) {
                if (t>lane.clips[moving].at && t<=lane.end) catchEdge(t,t);
                return;
            }
            auto align=[&](double at) {
                if (!lane.contains(at)) return;
                for (int i=0;i<count;++i)
                    if (!(lift && i==moving) && std::abs(lane.clips[i].at-at)<1e-5) return;
                catchEdge(at,t);
            };
            align(t);
            if (length>0) align(lane.snap(t-length));
        };
        marker(lane.start);marker(lane.end);marker(lane.snap(lane.now));
    }
    if (left) {
        if (alignEdges) {
            if (!moving) catchEdge(lane.start,lane.start);
            else {
                auto& previous=lane.clips[moving-1];
                double edge=lane.snap(previous.at+previous.range.length);
                if (previous.range.length>0) catchEdge(edge,edge);
            }
        }
    } else if (trim) {
        if (alignEdges && moving+1<count) {
            double next=lane.clips[moving+1].at;
            catchEdge(next,next);
        }
    } else {
        // Scan the gaps left after lifting the clip.
        double raw=preview,end=lane.start;
        for (int i=0;i<=count;++i) {
            if (lift && i==moving) continue;
            double next=i==count?lane.end:lane.clips[i].at;
            if (end<next-1e-5) {
                if (mainSnap && !force && !dropTrack && reorder<0 && raw>=end && raw<next && inView(end)) {
                    preview=end;dragState.seam=end;return;
                }
                if (alignEdges) {
                    if (end>lane.start && lane.contains(end)) catchEdge(end,end);
                    if (i<count && length>0) {
                        double start=lane.snap(next-length);
                        if (start>=end-1e-5 && start<next-1e-5) catchEdge(start,next);
                    }
                }
            }
            if (i==count) break;
            auto& c=lane.clips[i];
            end=c.range.length?lane.snap(c.at+c.range.length):lane.end;
        }
    }
    if (!alignEdges || dragState.seam || reorder>=0) return;
    best=px(5)+1;
    auto align=[&](double at,double guide) {
        if (!inView(at) || std::abs(timeX(at)-x)>px(15)) return;
        if (left) { catchEdge(at,guide);return; }
        if (trim) {
            if (at<=lane.clips[moving].at || at>lane.end) return;
        } else {
            if (!lane.contains(at)) return;
            int i=clipAt(timeX(at),dropTrack);
            if (i>=0 && !(lift && i==moving)) return;
        }
        catchEdge(at,guide);
    };
    for (size_t n=0;n<state.lanes.size();++n) {
        auto& other=state.lanes[n];
        if (n==dropTrack || !openTracks[n] || !other.enabled) continue;
        for (int i=0;i<int(other.clips.size());++i) {
            if (move && n==activeTrack && i==moving) continue;
            auto& c=other.clips[i];
            auto edge=[&](double t) {
                if (!inView(t)) return;
                align(t,t);
                if (length>0) align(lane.snap(t-length),t);
            };
            edge(c.at);
            double end=other.snap(c.at+c.range.length);
            if (c.range.length>0 && (i+1==int(other.clips.size()) || end<other.clips[i+1].at))
                edge(end);
        }
    }
}
void View::snapCycle(int x,size_t track) {
    auto& lane=state.lanes[track];
    int i=dragState.kind==Gesture::trim?moving:int(lane.clips.size())-1;
    if (dragState.kind!=Gesture::trim) {
        while (i>=0 && (lane.clips[i].at>=preview ||
            (dragState.kind==Gesture::move && track==activeTrack && i==moving))) --i;
    }
    double period=cycle(track,i);
    if (period<=0 || period<lane.frame) return;
    double start=lane.clips[i].at;
    int count=int(std::round((preview-start)/period));
    if (dragState.stepping) {
        preview=dragState.wholeCycles(lane,i,period,count,preview);
        return;
    }
    if (count<1 || (count>1 && !lane.clips[i].range.repeats(lane.loop))) return;
    auto at=lane.snap(start+period*count);
    if (!inView(at) || !lane.contains(at) || std::abs(timeX(at)-x)>px(6)) return;
    if (dragState.kind==Gesture::drop && i+1<int(lane.clips.size()) && at>=lane.clips[i+1].at) return;
    preview=at;dragState.snapped=count;
}
double View::dropLength() const {
    auto& lane=state.lanes[dropTrack];
    for (auto& action:state.rig->actions) if (action.name==actions.front() && lane.rate && action.duration>0) {
        auto end=lane.snap(preview+actionPeriod(action.duration)*100/std::abs(lane.rate));
        return std::max(lane.frame,end-preview);
    }
    return 0;
}
ClipSet View::selection() const {
    if (!group.empty()) return group;
    if (clipFocus && clipIndex()>=0) return {{activeTrack,clipIndex()}};
    return {};
}
void View::selectClips(ClipSet clips,bool refresh) {
    pendingGroup.reset();
    selectedClip=-1;
    clipFocus=!clips.empty();
    if (!clipFocus) clipAnchor.reset();
    if (clipFocus) {
        auto [track,index]=*clips.begin();
        activeTrack=track;
        if (clips.size()==1) {selectedClip=index;clipAnchor=*clips.begin();clips.clear();}
    }
    group=std::move(clips);
    if (refresh) buttons();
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
void View::deleteGroup() {
    Request op{Command::removeSwitch,state.layer};
    op.track=group.begin()->first;
    op.group=group;
    op.edit=std::make_shared<ClipEdit>(planEdit(state.lanes,op));
    if (!op.edit->error.empty()) {message(op.edit->error);return;}
    selectClips({});
    submit(std::move(op));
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
const std::vector<Switch>& View::shownClips(size_t track) const {
    if ((dragState.kind==Gesture::move || dragState.kind==Gesture::batch || dragState.kind==Gesture::trimIn) && dragState.valid && moveOp.edit)
        if (auto change=moveOp.edit->lane(track)) return change->after;
    return state.lanes[track].clips;
}
void View::previewMove(int target,int reorder) {
    auto& lane=currentLane();
    auto& clip=lane.clips[moving];
    moveOp={Command::moveSwitch,state.layer,{},{},{clip.name},preview,clip.at,activeTrack};
    moveOp.destination=target;
    if (!dragState.seam) moveOp.reorder=reorder;
    moveOp.edit=std::make_shared<ClipEdit>(planEdit(state.lanes,moveOp));
    auto& plan=*moveOp.edit;
    dragState.valid=plan.error.empty();
    if (dragState.valid) {
        preview=plan.lane(dropTrack)->after[plan.selected].at;
        moveOp.at=preview;
    }
}
void View::commitEdit(Request op) {
    if (!op.edit) op.edit=std::make_shared<ClipEdit>(planEdit(state.lanes,op));
    if (!op.edit->error.empty()) { message(op.edit->error);return; }
    if (op.edit->changes.size()==1 && op.edit->changes.front().before==op.edit->changes.front().after) return;
    chooseTrack(op.targetTrack());
    selectedClip=op.edit->selected;
    clipFocus=selectedClip>=0;
    submit(std::move(op));
}
void View::editClip(Command command,int to) {
    int index=clipIndex();
    if (index<0) return;
    auto& c=currentLane().clips[index];
    Request op{command,state.layer,{},{},{c.name},c.at,c.at,activeTrack};
    op.reorder=to;
    if (command==Command::replaceClip) {
        if (!canReplace(activeTrack,index)) return;
        op.names.push_back(actions.front());
    }
    commitEdit(std::move(op));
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
