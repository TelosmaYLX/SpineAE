#include "model/console.h"
#include <algorithm>
#include <cmath>

namespace sae::ae {
// The preview and the host use the same ordered list of clips. Gaps belong
// to the boundaries between slots, while duration and mix follow the clip.
ClipEdit planEdit(const Lanes& lanes,const Request& op) {
    ClipEdit plan;
    auto fail=[](const char* why) { return ClipEdit{{},-1,why}; };
    auto src=op.track,dst=op.targetTrack();
    auto& lane=lanes.at(src);
    auto& target=lanes.at(dst);
    auto& old=lane.clips;
    bool move=op.command==Command::moveSwitch;
    if (!op.group.empty()) {
        if (!move && op.command!=Command::removeSwitch) return fail(tr("无效的多选操作","Invalid multi-selection"));
        double delta=op.at-op.from;
        for (auto [n,i]:op.group) {
            if (n>=lanes.size() || i<0 || i>=int(lanes[n].clips.size()) ||
                !lanes[n].contains(lanes[n].clips[i].at)) return fail(tr("动画已变化，请重新选择","Clips changed. Select again."));
        }
        for (size_t n=0;n<lanes.size();++n) {
            auto& clips=lanes[n].clips;
            auto first=op.group.lower_bound({n,0});
            if (first==op.group.end() || first->first!=n) continue;
            plan.changes.push_back({n,clips,{}});
            auto& after=plan.changes.back().after;
            std::set<double> moved;
            for (int i=0;i<int(clips.size());++i) {
                bool picked=op.group.count({n,i})!=0;
                if (!picked || op.copy) after.push_back(clips[i]);
                if (!picked || !move) continue;
                auto c=clips[i];
                c.at+=delta;
                if (!lanes[n].contains(c.at)) return fail(tr("超出图层范围","Outside layer bounds"));
                moved.insert(c.at);
                after.push_back(std::move(c));
            }
            std::sort(after.begin(),after.end(),[](auto& a,auto& b){return a.at<b.at;});
            for (int i=0;i<int(after.size());++i) {
                if (i && after[i].at-after[i-1].at<=1e-5) return fail(tr("起点已占用","Start time taken"));
                if (moved.count(after[i].at)) plan.selection.emplace(n,i);
            }
        }
        return plan;
    }
    double start=(move || op.command==Command::trimIn)?op.from:op.at;
    auto it=std::find_if(old.begin(),old.end(),[&](auto& c){return std::abs(c.at-start)<1e-5;});
    if (it==old.end() || it->name!=op.names.at(0))
        return fail(tr("动画已变化，请重新选择","Clips changed. Select again."));
    int index=int(it-old.begin());
    if (!lane.contains(it->at)) return fail(tr("动画起点不在图层内","Clip starts outside the layer"));
    auto add=[&](size_t n) -> std::vector<Switch>& {
        auto& t=lanes[n];
        plan.changes.push_back({n,t.clips,t.clips,t.clips.empty()});
        return plan.changes.back().after;
    };
    if (op.command==Command::removeSwitch) {
        auto& clips=add(src);
        clips.erase(clips.begin()+index);
        return plan;
    }
    if (op.command==Command::replaceClip) {
        auto& clip=add(src)[index];
        clip.name=op.names.at(1);
        clip.natural=false;
        plan.selected=index;
        return plan;
    }
    if (op.command==Command::trimIn) {
        if (!lane.contains(op.at)) return fail(tr("超出图层范围","Outside layer bounds"));
        if (op.range.length<=1e-5) return fail(tr("动画长度无效","Invalid clip length"));
        if (index>0 && op.at<=old[index-1].at+1e-5) return fail(tr("起点已占用","Start time taken"));
        if (index+1<int(old.size()) && op.at>=old[index+1].at-1e-5) return fail(tr("起点已占用","Start time taken"));
        auto& clip=add(src)[index];
        clip.at=op.at;
        clip.range=op.range;
        clip.natural=false;
        plan.selected=index;
        return plan;
    }
    if (!move) return fail(tr("无效的动画操作","Invalid clip operation"));
    if (op.reorder>=0) {
        int to=op.reorder;
        if (src!=dst || op.copy || to>=int(old.size())) return fail(tr("无效的调序位置","Invalid clip order"));
        auto& clips=add(src);
        auto first=std::min(index,to),last=std::max(index,to);
        clips.erase(clips.begin()+index);
        clips.insert(clips.begin()+to,*it);
        clips[first].at=old[first].at;
        for (int i=first+1;i<=last;++i) {
            auto& prev=clips[i-1];
            double step=old[i].at-old[i-1].at;
            if (prev.range.length>0 && old[i-1].range.length>0)
                step+=prev.range.length-old[i-1].range.length;
            clips[i].at=lane.snap(prev.at+std::max(lane.frame,step));
            if (!lane.contains(clips[i].at) || clips[i].at<=prev.at+1e-5)
                return fail(tr("调序空间不足","No room to reorder"));
        }
        if (last+1<int(clips.size()) && clips[last].at>=clips[last+1].at-1e-5)
            return fail(tr("调序会覆盖下一个动画","Reorder would overwrite the next clip"));
        plan.selected=to;
        return plan;
    }
    if (!target.contains(op.at)) return fail(tr("超出图层范围","Outside layer bounds"));
    if (src!=dst && !target.enabled && !target.clips.empty()) return fail(tr("请先启用目标轨道","Enable the target track first"));
    auto& clips=add(dst);
    if (src==dst && !op.copy) clips.erase(clips.begin()+index);
    auto pos=std::lower_bound(clips.begin(),clips.end(),op.at-1e-5,[](auto& c,double t){return c.at<t;});
    if (pos!=clips.end() && pos->at<=op.at+1e-5) return fail(tr("起点已占用","Start time taken"));
    auto clip=*it;
    clip.at=op.at;
    if (src!=dst) {
        clip.natural=false;
        if (clip.range.loop<0) clip.range.loop=lane.loop;
    }
    plan.selected=int(pos-clips.begin());
    clips.insert(pos,std::move(clip));
    if (src!=dst && !op.copy) {
        auto& source=add(src);
        source.erase(source.begin()+index);
    }
    return plan;
}
}
