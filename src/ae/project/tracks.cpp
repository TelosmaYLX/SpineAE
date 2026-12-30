#include "project/actions.h"
#include <algorithm>
#include <cmath>

namespace sae::ae::project {
bool unusedOverlay(Instance& fx,size_t track) {
    auto& ids=trackParams[track];
    return ids.enabled && !fx.stream(ids.id).count() && !fx.stream(ids.enabled).count() && !fx.value(ids.enabled,0);
}
static void writeAction(Instance& fx,Binding& b,size_t track,double time,int next) {
    auto& ids=trackParams[track];
    auto& s=fx.stream(ids.id);
    // Start an unused overlay at the drop point, without playing a default action before it.
    bool fresh=unusedOverlay(fx,track);
    bool emptyMain=!track && b.keyedStart[0] && !s.count();
    if (!fresh && !emptyMain && !s.count() && time>0)
        s.setKey(ticks(0),scalar(fx.value(ids.id,0)),true);
    s.setKey(ticks(time),scalar(next),true);
    if (fresh) {
        b.keyedStart[track]=true;
        fx.write(b);syncViews(fx,b);
        fx.number(ids.enabled,1);
    }
}
void insertAction(Instance& fx,const std::string& name,size_t track) {
    auto b=fx.read();
    int next=b.id(name);
    Undo undo(fx.host,tr("切换 Spine 动画","Change Spine Animation"));
    writeAction(fx,b,track,fx.current(),next);
}
Arrangement arrangement(Instance& fx,const Comp& comp,std::vector<Switch> clips) {
    auto& layers=fx.host.layers;
    A_Time start{},duration{},offset{};
    SAE_CHECK(layers->AEGP_GetLayerInPoint(fx.layer,AEGP_LTimeMode_CompTime,&start));
    SAE_CHECK(layers->AEGP_GetLayerDuration(fx.layer,AEGP_LTimeMode_CompTime,&duration));
    SAE_CHECK(layers->AEGP_GetLayerOffset(fx.layer,&offset));
    double scale=fx.timeScale();
    if (!scale) return {};
    auto local=[&](double time){return (time-seconds(offset))*scale;};
    return {std::move(clips),local(std::max(0.,seconds(start))),
            local(std::min(seconds(comp.duration),seconds(start)+seconds(duration))),
            fx.current(),local(0),seconds(comp.frame)*scale};
}
static void applyEdit(Instance& fx,const Comp& comp,Binding& b,const Request& op) {
    auto& h=fx.host;
    Lanes lanes;
    for (size_t n=0;n<lanes.size();++n) {
        auto first=op.group.lower_bound({n,0});
        if (n!=op.track && n!=op.targetTrack() && (first==op.group.end() || first->first!=n)) continue;
        auto& lane=lanes.at(n);
        lane=arrangement(fx,comp,{});
        lane.enabled=!unusedOverlay(fx,n);
        if (lane.enabled) lane.clips=fx.switches(b,n);
        lane.keyedStart=b.keyedStart[n];
        lane.loop=!n || fx.value(trackParams[n].loop,fx.current())!=0;
    }
    auto edit=planEdit(lanes,op);
    if (!edit.error.empty()) throw std::runtime_error(edit.error);
    for (auto& change:edit.changes) {
        if (op.edit) {
            auto expected=op.edit->lane(change.track);
            if (!expected || expected->before!=change.before || expected->after!=change.after ||
                expected->fresh!=change.fresh) throw std::runtime_error(tr("编排已变化，请重新拖动","Clips changed. Drag again."));
        }
        for (auto& clip:change.after) b.id(clip.name);
    }
    Undo undo(h,op.command==Command::removeSwitch?tr("移除 Spine 动画","Remove Spine Clip"):
                op.command==Command::replaceClip?tr("替换 Spine 动画","Replace Spine Clip"):
                op.command==Command::trimIn?tr("裁入 Spine 动画","Trim Spine Clip"):op.copy?tr("复制 Spine 动画","Duplicate Spine Clip"):
                op.reorder>=0?tr("调整 Spine 动画顺序","Reorder Spine Clips"):tr("移动 Spine 动画","Move Spine Clip"));
    // Destination first. Keep unaffected AE keys intact, including their flags.
    for (auto& change:edit.changes) {
        auto n=change.track;
        auto& ids=trackParams[n];
        auto& stream=fx.stream(ids.id);
        auto& clips=change.after;
        auto times=stream.times();
        auto keyAt=[](const auto& list,double at) {
            auto it=std::lower_bound(list.begin(),list.end(),at-1e-5,[](auto& c,double t){return c.at<t;});
            return it!=list.end() && it->at<=at+1e-5?&*it:nullptr;
        };
        for (auto& clip:clips) {
            auto prior=keyAt(change.before,clip.at);
            if (!times.empty() && prior && prior->name==clip.name) continue;
            stream.setKey(ticks(clip.at),scalar(b.id(clip.name)),true);
        }
        auto written=stream.times();
        for (int i=int(written.size())-1;i>=0;--i)
            if (!keyAt(clips,written[i])) SAE_CHECK(h.keys->AEGP_DeleteKeyframe(stream.ref,i));
        b.keyedStart[n]=!n || !clips.empty();
        b.transitions[n].clear();
        b.ranges[n].clear();
        for (auto& clip:clips) {
            auto span=clip.range;
            if (clip.natural) span.length=0;
            b.range(n,clip.at,span);
            b.transition(n,clip.at,clip.mix);
        }
        if (n && clips.empty()) fx.number(ids.enabled,0);
        else if (n && change.fresh) fx.number(ids.enabled,1);
    }
    fx.write(b);
    syncViews(fx,b);
}
static void seekLayer(Instance& fx,const Comp& comp,A_Time local) {
    auto& h=fx.host;
    A_Time time{};
    SAE_CHECK(h.layers->AEGP_ConvertLayerToCompTime(fx.layer,&local,&time));
    AEGP_ItemH item=nullptr;
    SAE_CHECK(h.comps->AEGP_GetItemFromComp(comp.comp,&item));
    SAE_CHECK(h.items->AEGP_SetItemCurrentTime(item,&time));
}
void arrange(Instance& fx,const Request& request) {
    auto& h=fx.host;
    Comp comp(h,fx.layer);
    auto cmd=request.command;
    if (cmd==Command::seek) {
        auto lane=arrangement(fx,comp,{});
        double at=request.at;
        if (request.frameStep && lane.end>lane.start && lane.frame>0) {
            // Work in layer time so the current loop and AE layer stretch are preserved.
            double last=lane.snap(lane.end);
            if (last>=lane.end-1e-8) last-=lane.frame;
            at=std::clamp(lane.snap(lane.now+request.frameStep*lane.frame),lane.start,std::max(lane.start,last));
        }
        if (lane.contains(at)) seekLayer(fx,comp,ticks(at));
        return;
    }
    auto b=fx.read();
    auto n=request.track;
    auto& ids=trackParams[n];
    Playback playback;
    bool timed=cmd==Command::append || request.passes;
    if (timed) playback=fx.playback(b);
    bool fresh=cmd==Command::append && (unusedOverlay(fx,n) || (!n && b.keyedStart[0] && playback.tracks[0].actions.empty()));
    if (fresh) {
        // Disabled tracks are skipped by playback. Read their clock for batch append.
        auto& track=playback.tracks[n];
        track.rate=fx.curve(ids.rate,.01);
        track.actions=fx.switches(b,n);
    }
    auto lane=arrangement(fx,comp,timed?playback.tracks[n].actions:fx.switches(b,n));
    lane.keyedStart=b.keyedStart[n];
    if (lane.end<=lane.start || (lane.clips.empty() && !fresh && cmd!=Command::drop)) throw std::runtime_error(tr("请检查图层范围和拉伸","Check layer range and stretch"));
    double at=request.at;
    ActionSpan range=request.range;
    if (request.passes) {
        auto& keys=playback.tracks[n].actions;
        auto clip=std::find_if(keys.begin(),keys.end(),[&](auto& k){return k.at==request.at;});
        if (clip==keys.end() || (cmd!=Command::trim && (cmd==Command::moveSwitch?
            (clip+1==keys.end() || (clip+1)->at!=request.from):clip+1!=keys.end())))
            throw std::runtime_error(tr("编排已变化，请重新选择动画","Clips changed. Select again."));
        if (cmd!=Command::append) {
            auto clipIndex=clip-keys.begin();
            if (cmd==Command::trim) clip->range.loop=request.passes>1;
            keys.erase(clip+1,keys.end());
            auto source=sourceFor(h,b);
            at=lane.snap(Timeline(source->rig(),std::move(playback)).nextActionTime(lane.end,n,request.passes));
            if (cmd==Command::trim) {
                range=lane.clips[clipIndex].range;
                range.length=std::max(lane.frame,at-request.at);
                range.loop=1;
                at=request.at;
            }
            if (cmd==Command::moveSwitch && std::abs(at-request.from)<1e-5) return;
        }
    }
    if (cmd==Command::moveSwitch || cmd==Command::removeSwitch || cmd==Command::replaceClip || cmd==Command::trimIn) {
        auto op=request;
        op.at=at;
        applyEdit(fx,comp,b,op);
        return;
    }
    std::vector<std::pair<double,int>> pending;
    if (cmd==Command::append) {
        auto source=sourceFor(h,b);
        // Validate the whole selection before opening the undo group.
        auto times=fx.times(ids.id);
        auto& sequence=playback.tracks[n].actions;
        sequence={fresh?Switch{lane.start,request.names.at(0)}:lane.clips.back()};
        for (auto& name:request.names) {
            auto last=sequence.back().at;
            if (last>=lane.end) throw std::runtime_error(tr("请延长图层或合成","Extend the layer or composition"));
            int passes=pending.empty() && request.passes?request.passes:1;
            at=fresh && pending.empty()?lane.start:
                !request.passes && sequence.back().range.length>0?lane.snap(last+sequence.back().range.length):
                lane.snap(Timeline(source->rig(),playback).nextActionTime(lane.end,n,passes));
            if (!(fresh && pending.empty()) && at<=last+1e-5) at+=lane.frame;
            if (!times.empty() && at<=times.back()+1e-5)
                throw std::runtime_error(tr("末段已有关键帧，请手动插帧","Last clip has keys. Insert a key manually."));
            if (!lane.contains(at)) throw std::runtime_error(tr("超出图层或合成范围","Outside layer or composition"));
            pending.emplace_back(at,b.id(name));
            sequence.front()={at,name};
        }
    }
    if (!lane.contains(at)) throw std::runtime_error(tr("超出图层或合成范围","Outside layer or composition"));
    A_Time local=ticks(at);
    Undo undo(h,cmd==Command::trim?tr("调整 Spine 动画","Edit Spine Clip"):cmd==Command::transition?tr("设置 Spine 过渡","Set Spine Mix"):
                cmd==Command::append?tr("追加 Spine 动画","Append Spine Animation"):tr("插入 Spine 动画","Insert Spine Animation"));
    if (cmd==Command::trim || cmd==Command::transition) {
        auto it=std::find_if(lane.clips.begin(),lane.clips.end(),[&](auto& clip){
            return clip.at==at && clip.name==request.names.at(0);
        });
        if (it==lane.clips.end()) throw std::runtime_error(tr("动画已变化","Clip changed"));
        if (cmd==Command::trim) b.range(n,at,request.passes?range:lane.editedSpan(*it,range));
        else {
            if (request.mix>maxMix) throw std::runtime_error(tr("过渡超出范围","Mix out of range"));
            b.transition(n,at,request.mix);
        }
        fx.write(b);syncViews(fx,b);
        return;
    } else if (cmd==Command::append) {
        for (auto [time,id]:pending) writeAction(fx,b,n,time,id);
    } else {
        writeAction(fx,b,n,at,b.id(request.names.at(0)));
        if (range.length>0) {
            b.range(n,seconds(local),range);
            fx.write(b);syncViews(fx,b);
        }
    }
    if (cmd!=Command::drop) seekLayer(fx,comp,local);
}
void toggleContinuousPhysics(Instance& fx) {
    auto b=fx.read();
    b.continuousPhysics=!b.continuousPhysics;
    Undo undo(fx.host,tr("切换 Spine 连续物理","Toggle Spine Continuous Physics"));
    syncViews(fx,b);
    fx.write(b);
}
void setWarmupCycles(Instance& fx,int count) {
    if (count<0 || count>maxWarmupCycles) throw std::runtime_error(tr("预热次数无效","Invalid warm-up count"));
    auto b=fx.read();
    if (count==b.warmupCycles) return;
    if (count) {
        double period=fx.playback(b).sequenceDuration();
        if (!period) throw std::runtime_error(tr("请先开启循环并设置片段时长","Enable looping and set clip durations first"));
        if (period*count>SA_MAX_WARMUP_SECONDS)
            throw std::runtime_error(tr("预热时间过长，请减少循环次数","Warm-up too long. Choose fewer cycles."));
    }
    b.warmupCycles=count;
    Undo undo(fx.host,tr("设置 Spine 物理预热","Set Spine physics warm-up"));
    syncViews(fx,b);
    fx.write(b);
}
void setEmptyTrack(Instance& fx,size_t track,bool open) {
    if (!unusedOverlay(fx,track)) return;
    auto b=fx.read();
    if (b.keyedStart[track]==open) return;
    Undo undo(fx.host,open?tr("添加叠加轨","Add Overlay Track"):tr("收起叠加轨","Close Overlay Track"));
    // An empty keyed track has no implicit setup clip, even before its first key.
    b.keyedStart[track]=open;
    fx.write(b);
}
void toggleTrack(Instance& fx,size_t track) {
    auto p=trackParams[track].enabled;
    if (!p) return;
    Undo undo(fx.host,tr("切换 Spine 叠加轨","Toggle Spine Overlay"));
    fx.number(p,!fx.value(p,fx.current()));
}
}
