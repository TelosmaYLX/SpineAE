#include "panel/view.h"
#include <algorithm>
#include <cmath>

namespace sae::ae::panel {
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

// The list and the timeline share a focus window. Text fields and dialogs
// keep their native shortcuts, and unhandled host shortcuts pass through.
bool View::shortcut(WPARAM key,WPARAM mods,bool alt,bool repeat) {
    bool ctrl=mods&MK_CONTROL,shift=mods&MK_SHIFT;
    if (dragState.kind!=Gesture::none) return true;
    if (!alt && ((key==VK_F2 && !ctrl) || (ctrl && shift && key=='A'))) {
        deselect();return true;
    }
    if (!alt && ctrl && key=='Z') {
        click(shift?RedoAction:UndoAction);
        return true;
    }
    if (!animating()) return false;
    if (!alt && key==VK_SPACE && timelineKeys) {
        if (!ctrl && !shift && !repeat) submit({Command::preview,state.layer});
        return true;
    }
    if (!alt && ctrl && !shift && key=='D' && clipFocus && !selection().empty()) {
        if (!repeat) shiftClips(0);
        return true;
    }
    if (!alt && ctrl && !shift && key=='A' && timelineKeys) {
        ClipSet all;
        for (size_t n=0;n<openTracks.size();++n) if (openTracks[n])
            for (int i=0;i<int(state.lanes[n].clips.size());++i) all.emplace(n,i);
        selectClips(std::move(all));return true;
    }
    bool arrow=key==VK_LEFT || key==VK_RIGHT;
    bool page=key==VK_PRIOR || key==VK_NEXT;
    int direction=key==VK_LEFT || key==VK_PRIOR?-1:1;
    int frames=direction*(shift?10:1);
    if (!alt && ((ctrl && arrow) || (!ctrl && page && timelineKeys))) {
        Request op{Command::seek,state.layer};
        op.frameStep=frames;
        submit(std::move(op));return true;
    }
    if (alt && !ctrl && (arrow || page) && clipFocus) {
        shiftClips(frames);return true;
    }
    if (ctrl && !alt && clipFocus && (key==VK_DOWN || key==VK_UP)) {
        auto clips=selection();
        if (clips.empty()) return true;
        auto [track,index]=key==VK_UP?*clips.begin():*clips.rbegin();
        auto at=state.lanes[track].clips[index].at;
        int step=key==VK_UP?-1:1;
        for (int n=int(track)+step;n>=0 && n<int(openTracks.size());n+=step) {
            auto& other=state.lanes[n].clips;
            if (!openTracks[n] || other.empty()) continue;
            auto it=std::upper_bound(other.begin(),other.end(),at+1e-6,
                [](double t,const Switch& c){return t<c.at;});
            int i=std::max(0,int(it-other.begin())-1);
            if (!shift) clips.clear();
            clips.emplace(n,i);
            selectClips(std::move(clips));
            if (!shift) revealClip(i);
            break;
        }
        return true;
    }
    return false;
}
}
