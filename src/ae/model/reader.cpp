#include "model/params.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace sae::ae {
namespace {
// Both effect checkouts and AEGP streams sample the same host interpolation, including eases.
// Linear spans cost two probes. Nonlinear spans subdivide until their clock error is small.
template<class Eval>
void refine(std::vector<Key>& keys,const Eval& eval,Key right,int depth) {
    Key left=keys.back();
    double dt=right.at-left.at;
    if (depth>0 && dt>1./600) {
        double a=eval(left.at+dt/3),b=eval(left.at+2*dt/3);
        double delta=right.value-left.value;
        if (std::abs(a-left.value-delta/3)>1e-5 || std::abs(b-left.value-delta*2/3)>1e-5) {
            double mid=left.at+dt*.5;
            refine(keys,eval,Key{mid,eval(mid)},depth-1);
            refine(keys,eval,right,depth-1);
            return;
        }
    }
    keys.push_back(right);
}
}

Curve Reader::curve(Param p,double factor,double bias) {
    auto& def=parameters[int(p)-1];
    auto at=def.animated?times(p):std::vector<double>{};
    auto eval=[&](double t){return value(p,t)*factor+bias;};
    if (at.empty()) return Curve(eval(current()));
    std::vector<Key> keys;
    bool smooth=def.kind==Kind::number || def.kind==Kind::angle;
    for (auto t:at) {
        Key key{t,eval(t),smooth?Interpolation::linear:Interpolation::hold};
        if (!keys.empty() && smooth) refine(keys,eval,key,14);
        else keys.push_back(key);
    }
    return Curve(std::move(keys));
}

std::vector<Switch> Reader::switches(const Binding& binding,size_t track) {
    std::vector<Switch> result;
    if (binding.actions.empty()) return result;
    auto id=trackParams[track].id;
    auto keys=times(id);
    if (keys.empty() && binding.keyedStart[track]) return result;
    if (keys.empty()) keys.push_back(0);
    auto rateId=trackParams[track].rate;
    bool uniform=times(rateId).empty();
    double rate=uniform?std::abs(value(rateId,0)):0;
    for (auto time:keys) {
        // Existing projects play the initial pose from zero even with a later first key.
        auto at=result.empty() && !binding.keyedStart[track]?std::min(0.,time):time;
        auto name=binding.action(int(std::round(value(id,time))));
        auto span=binding.range(track,at);
        bool natural=span.length==0;
        auto duration=binding.durations.find(name);
        double effRate=rate*std::abs(span.rate);
        if (!span.length && effRate>0 && duration!=binding.durations.end() && duration->second>0)
            span.length=actionPeriod(duration->second)*100/effRate;
        result.push_back({at,name,binding.transition(track,at),span,natural});
    }
    return result;
}

Playback Reader::playback(const Binding& binding) {
    Playback result;
    auto skinTimes=times(SkinId);
    if (!skinTimes.empty()) {
        for (double t:skinTimes)
            result.skinKeys.push_back({t,binding.skinSet(int(std::round(value(SkinId,t))))});
        result.skins=result.skinKeys.front().skins;
    } else if (int id=int(std::round(value(SkinId,0))); id>0) {
        result.skins=binding.skinSet(id);
    } else result.skins=binding.skins;
    result.soloSlots=binding.soloSlots;
    auto visTimes=times(VisId);
    if (!visTimes.empty()) {
        for (double t:visTimes)
            result.hiddenKeys.push_back({t,binding.hiddenSet(int(std::round(value(VisId,t))))});
    } else if (int id=int(std::round(value(VisId,0))); id>0) {
        result.hiddenSlots=binding.hiddenSet(id);
    } else result.hiddenSlots=binding.hiddenSlots;
    result.allowMissing=true;
    result.repeatSequence=value(Loop,0)!=0;
    for (size_t i=0;i<result.tracks.size();++i) {
        auto& ids=trackParams[i];
        auto& t=result.tracks[i];
        if (ids.enabled) {
            t.enabled=curve(ids.enabled);
            if (t.enabled.keys().size()==1 && !t.enabled.value(0)) continue;
            t.weight=curve(ids.weight,.01);
            t.additive=curve(ids.blend,1,-1);
        }
        t.actions=switches(binding,i);
        if (!i && t.actions.empty()) t.enabled=0;
        if (i || t.actions.empty() || !t.actions.back().range.length) t.loop=curve(ids.loop);
        t.rate=curve(ids.rate,.01);
    }
    result.frame=frameDuration();
    result.physics=value(Physics,0)!=0;
    result.continuousPhysics=binding.continuousPhysics;
    result.warmup=value(Warmup,0);
    result.warmupCycles=binding.warmupCycles;
    result.wind=curve(Wind);
    result.gravity=curve(Gravity);
    // AE popup indices start at 1. The runtime expects a 0/1 override flag.
    auto absoluteWeight=[&](Param mode){return curve(mode,1,-1);};
    for (auto& d:binding.transformDrivers) if (size_t(d.slot)<constraintSlots) {
        ConstraintDrive drive{d.constraint,false,curve(transformMixParam(d.slot),.01)};
        drive.takeover=absoluteWeight(transformWeightModeParam(d.slot));
        result.constraints.push_back(std::move(drive));
    }
    for (auto& d:binding.pathDrivers) if (size_t(d.slot)<constraintSlots) {
        ConstraintDrive drive{d.constraint,true,curve(pathMixParam(d.slot),.01),
            curve(pathPositionParam(d.slot)),curve(pathSpacingParam(d.slot))};
        drive.takeover=absoluteWeight(pathWeightModeParam(d.slot));
        auto id=pathMaskParam(d.slot);
        if (auto selected=int(value(id,current()))) {
            auto ranges=d.maskRanges;
            if (!binding.owner && selected!=d.bakedMask) ranges.clear();
            drive.mask=[this,id,reference=binding.reference,ranges=std::move(ranges)](const Timeline& tl,double t) {
                // AE holds the first and last mask keys outside the bake. Leave the
                // original path in charge there, including gaps between attachments.
                if (!ranges.empty() && std::none_of(ranges.begin(),ranges.end(),[&](auto range) {
                    auto [start,end]=range;
                    return start<end?t>=start && t<end:t<=start && t>end;
                })) return CubicPath{};
                auto path=mask(id,t);
                int h=layerHeight();
                auto p=placement(t,0,h,tl);
                p.y-=h*.5f;
                auto m=p.matrix(reference);
                float det=m.a*m.d-m.b*m.c;
                if (!det) return CubicPath{};
                for (size_t i=0;i<path.vertices.size();i+=2) {
                    float x=path.vertices[i]-m.x,y=path.vertices[i+1]-m.y;
                    path.vertices[i]=(x*m.d-y*m.b)/det;
                    path.vertices[i+1]=(y*m.a-x*m.c)/det;
                }
                return path;
            };
        }
        result.constraints.push_back(std::move(drive));
    }
    for (auto& sd:binding.sliderDrivers) {
        if (sd.slot<0 || size_t(sd.slot)>=driverSlots) continue;
        result.sliders.push_back({sd.constraint,curve(sliderParam(sd.slot),.01),
            curve(sliderMixParam(sd.slot),.01),curve(sliderModeParam(sd.slot))});
    }
    return result;
}
Placement Reader::placement(double time,int width,int height,const Timeline& timeline) {
    int mask=timeline.flips(time);
    auto anchor=Anchor(int(value(Align,time))-1);
    float y=float((anchor==Anchor::bottomCenter?height:height*.5)+value(Y,time));
    return {float(width*.5+value(X,time)),y,
        float(value(Scale,time)*.01),float(value(Rotation,time)),
        bool(mask&1),bool(mask&2),anchor};
}
Options Reader::options(double time,const Binding& b,const Rig& rig) {
    Options o{value(Filtering,time)==2?Filter::nearest:Filter::linear,Alpha(int(value(Premultiply,time))-1),
              1<<(std::clamp(int(value(AA,time)),1,3)-1)};
    if (b.parts.empty()) return o;
    std::unordered_map<std::string_view,int> indices;
    indices.reserve(rig.slots.size());
    for (size_t i=0;i<rig.slots.size();++i) indices.emplace(rig.slots[i].name,int(i));
    auto index=[&](const std::string& slot) {
        auto it=indices.find(slot);
        if (it==indices.end()) throw std::runtime_error(tr("找不到分层插槽 ","Split slot not found  ")+slot);
        return it->second;
    };
    if (b.output && b.parts.at(b.output-1).fixed) {
        o.extract=true;
        for (auto& slot:b.parts[b.output-1].slots) o.fixed.push_back(index(slot));
    } else {
        o.band=b.output;
        for (auto& part:b.parts)
            for (auto& slot:part.slots) (part.fixed?o.fixed:o.cuts).push_back(index(slot));
    }
    return o;
}

uint64_t Reader::signature(const Binding& binding,const Timeline& timeline) {
    auto hash=timeline.revision()^binding.generation;
    auto add=[&](double x){
        uint64_t bits;
        std::memcpy(&bits,&x,sizeof(x));
        hash=(hash^bits)*1099511628211ull;
    };
    for (auto p:motionParams) {
        auto c=curve(p);
        for (auto& key:c.keys()) { add(key.at); add(key.value); }
    }
    return hash;
}
}
