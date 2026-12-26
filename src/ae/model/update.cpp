#include "model/update.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace sae::ae {
AssetUpdate::AssetUpdate(const Binding& before,const Lanes& lanes,const Rig& rig) {
    std::map<std::string,double> durations;
    for (auto& a:rig.actions) {
        durations[a.name]=a.duration;
        if (!before.durations.count(a.name)) ++added;
    }
    std::set<std::string> used;
    for (auto& lane:lanes) for (auto& clip:lane.clips) {
        if (!used.insert(clip.name).second) continue;
        auto old=before.durations.find(clip.name);
        auto found=durations.find(clip.name);
        if (found==durations.end())
            rows.push_back({Change::action,{clip.name},old==before.durations.end()?0:old->second});
        else if (old!=before.durations.end() && std::abs(old->second-found->second)>1e-5)
            rows.push_back({Change::duration,{clip.name},old->second,found->second});
    }
    pins=int(before.links.size());
    std::set<std::string> missingBones;
    for (auto& l:before.links) if (findTarget(rig,l.target)<0) {
        if (l.target.slot.empty()) missingBones.insert(l.target.name);
        rows.push_back({l.target.slot.empty()?Change::bone:Change::point,l.target});
    }
    for (auto& d:before.boneDrivers)
        if (findTarget(rig,{d.bone})<0 && missingBones.insert(d.bone).second)
            rows.push_back({Change::bone,{d.bone}});
    auto checkDrivers=[&](const auto& drivers,const auto& constraints,Change kind) {
        for (auto& d:drivers)
            if (std::none_of(constraints.begin(),constraints.end(),[&](auto& c){return c.name==d.constraint;}))
                rows.push_back({kind,{d.constraint}});
    };
    checkDrivers(before.ikDrivers,rig.ik,Change::ik);
    checkDrivers(before.pathDrivers,rig.path,Change::path);
    checkDrivers(before.transformDrivers,rig.transform,Change::transform);
    checkDrivers(before.sliderDrivers,rig.slider,Change::slider);
    std::set<std::string> missingSkins;
    auto checkSkins=[&](const std::vector<std::string>& list) {
        for (auto& name:list)
            if (std::find(rig.skins.begin(),rig.skins.end(),name)==rig.skins.end() && missingSkins.insert(name).second)
                rows.push_back({Change::skin,{name}});
    };
    checkSkins(before.skins);
    for (auto& set:before.skinSets) checkSkins(set);
    for (auto& part:before.parts) for (auto& name:part.slots)
        if (std::none_of(rig.slots.begin(),rig.slots.end(),[&](auto& slot){return slot.name==name;}))
            rows.push_back({part.fixed?Change::fixed:Change::split,{name}});
    for (auto& d:before.textureReplaces)
        if (std::none_of(rig.slots.begin(),rig.slots.end(),[&](auto& slot){return slot.name==d.slotName;}))
            rows.push_back({Change::texture,{d.slotName}});
    for (auto& row:rows) {
        if (options.count(row.kind)) continue;
        auto& out=options[row.kind];
        switch (row.kind) {
        case Change::ik: for (auto& c:rig.ik) out.push_back({c.name});break;
        case Change::path: for (auto& c:rig.path) out.push_back({c.name});break;
        case Change::transform: for (auto& c:rig.transform) out.push_back({c.name});break;
        case Change::slider: for (auto& c:rig.slider) out.push_back({c.name});break;
        case Change::action: for (auto& a:rig.actions) out.push_back({a.name});break;
        case Change::bone: for (auto& b:rig.bones) out.push_back({b.name});break;
        case Change::point: for (auto& p:rig.points) out.push_back({p.name,rig.slots.at(p.slot).name});break;
        case Change::skin: for (auto& s:rig.skins) out.push_back({s});break;
        case Change::fixed: case Change::split: for (auto& s:rig.slots) out.push_back({s.name});break;
        case Change::texture: for (auto& s:rig.slots) out.push_back({s.name});break;
        case Change::duration: break;
        }
    }
}

void AssetUpdate::rebaseControls(const Binding& before,Binding& next,const Timeline& controls,double at) {
    for (auto& d:next.ikDrivers) {
        if (std::none_of(before.ikDrivers.begin(),before.ikDrivers.end(),
            [&](auto& old){return old.slot==d.slot && old.constraint!=d.constraint;})) continue;
        auto& iks=controls.settings().iks;
        auto it=std::find_if(iks.begin(),iks.end(),[&](auto& ik){return ik.name==d.constraint;});
        if (it==iks.end()) throw std::runtime_error(tr("无法读取 IK 控制 ","Cannot read IK control  ")+d.constraint);
        auto [x,y]=it->target(controls,at,SA_BONE_TAKEOVER);
        if (!std::isfinite(x) || !std::isfinite(y))
            throw std::runtime_error(tr("请检查控制层 ","Check control layer  ")+d.constraint);
        d.refX=x; d.refY=y;
    }
    for (auto& d:next.boneDrivers) {
        if (std::none_of(before.boneDrivers.begin(),before.boneDrivers.end(),
            [&](auto& old){return old.slot==d.slot && old.bone!=d.bone;})) continue;
        auto& bones=controls.settings().bones;
        auto it=std::find_if(bones.begin(),bones.end(),[&](auto& b){return b.name==d.bone;});
        if (it==bones.end()) throw std::runtime_error(tr("无法读取骨骼控制 ","Cannot read bone control  ")+d.bone);
        auto m=it->pose(controls,at,SA_BONE_TAKEOVER);
        if (!std::isfinite(m.x)) throw std::runtime_error(tr("请检查控制层 ","Check control layer  ")+d.bone);
        d.refX=m.x; d.refY=m.y; d.refA=m.a; d.refB=m.b; d.refC=m.c; d.refD=m.d;
    }
}

void AssetUpdate::apply(const Binding& before,Binding& next,Lanes& lanes) const {
    if (rows.empty()) return;
    std::map<std::string,std::string> names;
    for (auto& row:rows) {
        if (row.kind==Change::duration) continue;
        auto remap=[&](auto& drivers) {
            auto it=std::find_if(drivers.begin(),drivers.end(),[&](auto& d){return d.constraint==row.old.name;});
            if (row.choice<0) drivers.erase(it);
            else {
                auto& name=options.at(row.kind).at(row.choice).name;
                if (std::any_of(drivers.begin(),drivers.end(),[&](auto& d){return d.constraint==name;}))
                    throw std::runtime_error(tr("约束已绑定 ","Constraint already bound  ")+name);
                it->constraint=name;
            }
        };
        if (row.kind==Change::ik) { remap(next.ikDrivers);continue; }
        if (row.kind==Change::path) { remap(next.pathDrivers);continue; }
        if (row.kind==Change::transform) { remap(next.transformDrivers);continue; }
        if (row.kind==Change::slider) { remap(next.sliderDrivers);continue; }
        if (row.kind==Change::texture) {
            auto it=std::find_if(next.textureReplaces.begin(),next.textureReplaces.end(),
                [&](auto& d){return d.slotName==row.old.name;});
            if (it==next.textureReplaces.end()) continue;
            if (row.choice<0) next.textureReplaces.erase(it);
            else {
                auto& name=options.at(row.kind).at(row.choice).name;
                if (std::any_of(next.textureReplaces.begin(),next.textureReplaces.end(),
                    [&](auto& d){return d.slotName==name;}))
                    throw std::runtime_error(tr("插槽贴图已替换 ","Slot texture already replaced  ")+name);
                it->slotName=name;
            }
            continue;
        }
        if (row.choice<0) {
            if (row.kind==Change::bone) {
                auto& list=next.boneDrivers;
                list.erase(std::remove_if(list.begin(),list.end(),[&](auto& d){return d.bone==row.old.name;}),list.end());
            }
            if (row.kind==Change::split || row.kind==Change::fixed) throw std::runtime_error(tr("请选择新的分层插槽","Choose a new split slot"));
            continue;
        }
        auto& target=options.at(row.kind).at(row.choice);
        switch (row.kind) {
        case Change::ik: case Change::slider: case Change::path: case Change::transform: case Change::texture: break;
        case Change::action: names[row.old.name]=target.name;break;
        case Change::skin:
            std::replace(next.skins.begin(),next.skins.end(),row.old.name,target.name);
            for (auto& set:next.skinSets) std::replace(set.begin(),set.end(),row.old.name,target.name);
            break;
        case Change::fixed: case Change::split:
            for (auto& part:next.parts)
                std::replace(part.slots.begin(),part.slots.end(),row.old.name,target.name);
            break;
        case Change::point: case Change::bone:
            for (auto& l:next.links) if (l.target==row.old) l.target=target;
            if (row.kind==Change::bone)
                for (auto& d:next.boneDrivers) if (d.bone==row.old.name) d.bone=target.name;
            break;
        case Change::duration: break;
        }
    }
    std::set<std::string> bound;
    for (auto& d:next.boneDrivers)
        if (!bound.insert(d.bone).second) throw std::runtime_error(tr("骨骼已绑定 ","Bone already bound  ")+d.bone);
    validateParts(next.parts);
    auto dedup=[](std::vector<std::string>& list) {
        std::set<std::string> seen;
        list.erase(std::remove_if(list.begin(),list.end(),[&](auto& s){return !seen.insert(s).second;}),list.end());
    };
    dedup(next.skins);
    for (auto& set:next.skinSets) dedup(set);
    for (size_t n=0;n<lanes.size();++n) {
        auto& lane=lanes[n];
        if (lane.clips.empty()) continue;
        double shift=0;
        bool changed=false;
        for (size_t i=0;i<lane.clips.size();++i) {
            auto& clip=lane.clips[i];
            double start=clip.at, length=clip.range.length;
            auto old=before.durations.find(clip.name);
            if (auto it=names.find(clip.name);it!=names.end()) clip.name=it->second;
            auto now=next.durations.find(clip.name);
            clip.at+=shift;
            if (now==next.durations.end()) { changed=true;clip.natural=false; }
            else if (old!=before.durations.end() && std::abs(old->second-now->second)>1e-5) {
                // A natural clip would otherwise silently change its right edge on reload.
                changed=true;
                clip.natural=false;
                if (cycles) {
                    double effRate=std::abs(lane.rate*clip.range.rate);
                    if (!lane.uniform || !effRate || length<=0 || old->second<=0 || now->second<=0)
                        throw std::runtime_error(tr("无法换算循环次数，请使用保持时间位置","Cannot convert cycles. Keep timing instead."));
                    double period=actionPeriod(old->second)*100/effRate;
                    double count=length/period;
                    if (std::round(count)>0 && std::abs(length-std::round(count)*period)<=lane.frame*.501)
                        count=std::round(count);
                    double end=lane.snap(clip.at+count*actionPeriod(now->second)*100/effRate);
                    clip.range.length=std::max(lane.frame,end-clip.at);
                    shift+=clip.range.length-length;
                }
            }
            if (i && clip.at<=lane.clips[i-1].at+1e-5)
                throw std::runtime_error(tr("调整后动画起点冲突，请使用保持时间位置","Clip starts overlap. Keep timing instead."));
            if (cycles && ((std::abs(start-clip.at)>1e-5 && !lane.contains(clip.at)) ||
                clip.at+clip.range.length>std::max(lane.end,start+length)+1e-5))
                throw std::runtime_error(tr("调整后超出图层范围，请延长图层或保持时间位置","Outside layer. Extend the layer or keep timing."));
        }
        if (!changed) continue;
        next.ranges[n].clear();
        next.transitions[n].clear();
        for (auto& clip:lane.clips) {
            auto range=clip.range;
            if (clip.natural) range.length=0;
            next.range(n,clip.at,range);
            next.transition(n,clip.at,clip.mix);
        }
    }
}
}
