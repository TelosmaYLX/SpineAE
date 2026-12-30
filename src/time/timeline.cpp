#include "sae/language.h"
#include "sae/time.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace sae {
namespace {
class Fingerprint {
    uint64_t& hash;
public:
    explicit Fingerprint(uint64_t& out) : hash(out) {}
    void add(double n) {
        auto* bytes=reinterpret_cast<const uint8_t*>(&n);
        for (size_t i=0;i<sizeof(n);++i) hash=(hash^bytes[i])*1099511628211ull;
    }
    void add(const std::string& text) {
        add(double(text.size()));
        for (unsigned char c:text) hash=(hash^c)*1099511628211ull;
    }
    void add(const Curve& c) {
        add(double(c.keys().size()));
        for (auto& k : c.keys()) {
            add(k.at); add(k.value); add(int(k.interpolation));
            add(k.inTime); add(k.inValue); add(k.outTime); add(k.outValue);
        }
    }
};
}
// Spine exports float durations (and 4-decimal or 6-digit JSON timestamps).
// Recover exact common frame-aligned periods so looping clocks, event markers
// and frame caches stay phase-locked across laps instead of drifting.
double actionPeriod(double duration) {
    if (!(duration>0) || !std::isfinite(duration)) return duration;
    double eps=std::max(1e-6,8.*double(std::numeric_limits<float>::epsilon())*duration);
    for (double base:{1.,10.,24.,25.,30.,60.,100.,120.,240.,1000.}) {
        double grid=std::round(duration*base)/base;
        if (grid>0 && std::abs(grid-duration)<=eps) return grid;
    }
    // Spine 3.5-4.2 JSON rounds or truncates 30/60/24fps frame times to 4 decimals.
    double rounded4=std::round(duration*1e4)/1e4;
    if (std::abs(duration-rounded4)<=eps) {
        for (double base:{30.,60.,24.}) {
            double grid=std::round(duration*base)/base;
            if (grid>0 && std::abs(grid-duration)<=7.5e-5) return grid;
        }
    }
    double grid=std::round(duration*60000.)/60000.;
    return grid>0 && double(float(grid))==duration ? grid : duration;
}
namespace {
double wrap(double local,double duration,bool loop) {
    if (duration<=0) return 0;
    if (!loop) return std::clamp(local,0.,duration);
    double n=std::fmod(local,duration);
    if (std::abs(n)<1e-10 || duration-std::abs(n)<1e-10) return 0;
    return n<0?n+duration:n;
}
// A natural end is placed on the nearest host frame when appending a key.
double seamTolerance(const Switch* prior,double frame) {
    return 1e-5+(prior && prior->natural?frame*.5:0);
}
}

Switch::Transition Switch::transition(double global,const Switch* prior,bool overlay,double frame) const {
    double overlap=prior && prior->range.length>0?prior->at+prior->range.length-at:0;
    double tolerance=seamTolerance(prior,frame);
    if (!prior || overlap < -tolerance)
        return overlay && mix>0?Transition{mix,true}:Transition{0};
    if (mix>=0) return {mix};
    if (global>0) return {global};
    if (overlap<=tolerance) return {0};
    return {range.length>0?std::min(range.length,overlap):overlap};
}

double loopTransition(const std::vector<Switch>& clips,double period) {
    if (period<=0 || clips.size()<2 || clips.front().at!=0 ||
        std::abs(clips.back().at+clips.back().range.length-period)>1e-8) return -1;
    double length=clips[1].at;
    auto& first=clips.front();
    if (first.range.length>0) length=std::min(length,first.range.length);
    return std::clamp(first.mix,0.,length);
}

double Playback::sequenceDuration() const {
    if (!repeatSequence) return 0;
    double end=0;
    for (auto& track:tracks) {
        if (track.actions.empty() || (track.enabled.keys().size()==1 && track.enabled.value(0)<.5)) continue;
        auto& last=track.actions.back();
        // An open-ended track has no authored boundary to rewind at.
        if (last.range.length<=0) return 0;
        end=std::max(end,last.at+last.range.length);
    }
    return end;
}

double Playback::sequenceTime(double time,double duration) {
    return time<0 || duration<=0?time:wrap(time,duration,true);
}

Timeline::Timeline(const Rig& rig,Playback settings) : settings_(std::move(settings)) {
    Fingerprint hash(revision_),base(baseRevision_);
    auto both=[&](const auto& v) { hash.add(v); base.add(v); };
    both(settings_.repeatSequence);
    both(settings_.physics); both(settings_.continuousPhysics);
    if (settings_.warmupCycles>0) settings_.warmup=0;
    both(settings_.warmup);
    both(settings_.wind); both(settings_.gravity);
    auto resolveSkins=[&](const std::vector<std::string>& names) {
        std::vector<int32_t> out;
        for (auto& name : names) {
            auto it=std::find(rig.skins.begin(),rig.skins.end(),name);
            if (it==rig.skins.end() && settings_.allowMissing) continue;
            if (it==rig.skins.end()) throw std::runtime_error(sae::tr("找不到皮肤 ","Missing skin ")+name);
            out.push_back(int32_t(it-rig.skins.begin()));
        }
        return out;
    };
    skins_=resolveSkins(settings_.skins);
    for (auto idx:skins_) both(idx);
    both(double(settings_.skinKeys.size()));
    for (auto& k:settings_.skinKeys) {
        if (!skinKeys_.empty() && k.at<=skinKeys_.back().at) throw std::runtime_error(sae::tr("皮肤关键帧时间必须递增","Skin key times must increase"));
        auto items=resolveSkins(k.skins);
        both(k.at); both(double(items.size()));
        for (auto idx:items) both(idx);
        skinKeys_.push_back({k.at,std::move(items)});
    }
    auto resolveSlots=[&](const std::vector<std::string>& names) {
        std::vector<int32_t> out;
        for (auto& name : names) {
            auto it=std::find_if(rig.slots.begin(),rig.slots.end(),[&](auto& s){return s.name==name;});
            if (it==rig.slots.end() && settings_.allowMissing) continue;
            if (it==rig.slots.end()) throw std::runtime_error(sae::tr("找不到插槽 ","Missing slot ")+name);
            out.push_back(int32_t(it-rig.slots.begin()));
        }
        return out;
    };
    auto solo=resolveSlots(settings_.soloSlots);
    auto hiddenAtKey=[&](const std::vector<std::string>& names) {
        auto hidden=resolveSlots(names);
        if (solo.empty()) return hidden;
        std::vector<bool> visible(rig.slots.size());
        for (auto i:solo) visible[i]=true;
        for (auto i:hidden) visible[i]=false;
        if (std::none_of(visible.begin(),visible.end(),[](bool v){return v;})) return hidden;
        hidden.clear();
        for (size_t i=0;i<visible.size();++i)
            if (!visible[i]) hidden.push_back(int32_t(i));
        return hidden;
    };
    hidden_=hiddenAtKey(settings_.hiddenSlots);
    both(double(hidden_.size()));
    for (auto idx:hidden_) both(idx);
    both(double(settings_.hiddenKeys.size()));
    for (auto& k:settings_.hiddenKeys) {
        if (!hiddenKeys_.empty() && k.at<=hiddenKeys_.back().at) throw std::runtime_error(sae::tr("显隐关键帧时间必须递增","Visibility key times must increase"));
        auto items=hiddenAtKey(k.slots);
        both(k.at); both(double(items.size()));
        for (auto idx:items) both(idx);
        hiddenKeys_.push_back({k.at,std::move(items)});
    }
    hash.add(double(settings_.constraints.size()));
    for (size_t i=0;i<settings_.constraints.size();++i) {
        auto& d=settings_.constraints[i];
        auto& list=d.path?rig.path:rig.transform;
        auto it=std::find_if(list.begin(),list.end(),[&](auto& c){return c.name==d.name;});
        if (it==list.end() && settings_.allowMissing) continue;
        if (it==list.end()) throw std::runtime_error(sae::tr("找不到约束 ","Missing constraint ")+d.name);
        auto index=int32_t(it-list.begin());
        constraints_.push_back({index,i});
        hash.add(index); hash.add(d.path); hash.add(d.mix); hash.add(d.position); hash.add(d.spacing); hash.add(d.takeover);
        hash.add(bool(d.mask));
    }
    hash.add(double(settings_.sliders.size()));
    for (size_t i=0;i<settings_.sliders.size();++i) {
        auto& s=settings_.sliders[i];
        auto it=std::find_if(rig.slider.begin(),rig.slider.end(),[&](auto& c){return c.name==s.name;});
        if (it==rig.slider.end() && settings_.allowMissing) continue;
        if (it==rig.slider.end()) throw std::runtime_error(sae::tr("找不到滑块 ","Missing slider ")+s.name);
        int32_t idx=int32_t(it-rig.slider.begin());
        sliders_.push_back({idx,it->step,i});
        hash.add(idx); hash.add(s.value); hash.add(s.mix); hash.add(s.mode);
    }
    hash.add(double(settings_.iks.size()));
    for (size_t i=0;i<settings_.iks.size();++i) {
        auto& ik=settings_.iks[i];
        auto it=std::find_if(rig.ik.begin(),rig.ik.end(),[&](auto& c){return c.name==ik.name;});
        if (it==rig.ik.end() && settings_.allowMissing) continue;
        if (it==rig.ik.end()) throw std::runtime_error(sae::tr("找不到 IK 约束 ","Missing IK constraint ")+ik.name);
        int32_t idx=int32_t(it-rig.ik.begin());
        iks_.push_back({idx,it->target,i});
        hash.add(idx); hash.add(ik.mix); hash.add(ik.mode);
    }
    // Apply nested IK targets parent-before-child so child targets see updated parent transforms.
    std::stable_sort(iks_.begin(),iks_.end(),[](auto& a,auto& b){return a.target<b.target;});
    hash.add(double(settings_.bones.size()));
    for (size_t i=0;i<settings_.bones.size();++i) {
        auto& bd=settings_.bones[i];
        auto it=std::find_if(rig.bones.begin(),rig.bones.end(),[&](auto& b){return b.name==bd.name;});
        if (it==rig.bones.end() && settings_.allowMissing) continue;
        if (it==rig.bones.end()) throw std::runtime_error(sae::tr("找不到骨骼 ","Missing bone ")+bd.name);
        int32_t idx=int32_t(it-rig.bones.begin());
        bones_.push_back({idx,i});
        hash.add(idx); hash.add(bd.mix); hash.add(bd.mode);
    }
    // Spine bones are ordered parent-before-child; apply controlled bones in topological order.
    std::stable_sort(bones_.begin(),bones_.end(),[](auto& a,auto& b){return a.index<b.index;});
    if (settings_.tracks[0].actions.empty() && !rig.actions.empty() && settings_.tracks[0].enabled.value(0)>=.5)
        settings_.tracks[0].actions.push_back({0,rig.actions.front().name});
    for (size_t n=0;n<clips_.size();++n) {
        auto& t=settings_.tracks[n];
        both(t.rate); both(t.offset); both(t.weight); both(t.enabled);
        both(t.loop); both(t.additive); both(t.mix); both(double(t.actions.size()));
        for (auto& key : t.actions) {
            auto& clips=clips_[n];
            if (!clips.empty() && key.at<=clips.back().at) throw std::runtime_error(sae::tr("动画关键帧时间必须递增","Animation key times must increase"));
            auto it=std::find_if(rig.actions.begin(),rig.actions.end(),[&](auto& a){return a.name==key.name;});
            if (it==rig.actions.end() && settings_.allowMissing) {
                // Keep a boundary so the previous clip cannot play into the gap.
                key.range.flip=0;
                clips.push_back({key.at,0,0,-1,{},key.range,false});
                both(key.at);both(-1);both(key.range.length);
                continue;
            }
            if (it==rig.actions.end()) throw std::runtime_error(sae::tr("找不到动画 ","Missing animation ")+key.name);
            auto prior=clips.empty()?nullptr:&t.actions[clips.size()-1];
            auto [mix,fade]=key.transition(t.mix,prior,n!=0,settings_.frame);
            if (prior && clips.back().action<0) { mix=0;fade=false; }
            if (prior && prior->range.length>0) {
                double tail=prior->at+prior->range.length;
                if (tail<key.at && key.at-tail<=seamTolerance(prior,settings_.frame)) {
                    // A rounded-up seam must not insert a subframe of setup pose
                    // or restart the outgoing loop during a physics step.
                    auto& outgoing=clips.back();
                    outgoing.holdFrom=std::max(prior->at,tail-1e-6);
                    outgoing.range.length=prior->range.length=key.at-prior->at;
                    both(outgoing.range.length);
                }
            }
            clips.push_back({key.at,actionPeriod(it->duration),mix,
                             int(it-rig.actions.begin()),it->events,key.range,fade});
            both(key.range.length);both(key.range.loop);both(key.range.flip);
            both(key.range.in);both(key.range.rate);both(key.range.fadeOut);
            both(mix);both(fade);
            both(key.at); both(clips.back().action);
        }
    }
    double period=settings_.sequenceDuration();
    if (settings_.physics && !rig.physics.empty() && settings_.warmupCycles>0 && period>0) {
        cycleWarmup_=period*settings_.warmupCycles;
        both(cycleWarmup_);
    }
    loopMix_=loopTransition(settings_.tracks[0].actions,period);
    if (!clips_[0].empty() && clips_[0].back().action<0) loopMix_=0;
    both(loopMix_);
}

uint64_t Timeline::markerRevision(double from,double to) const {
    // Hash the inputs once per clip, independent of the number of loops on the layer.
    uint64_t result=14695981039346656037ull;
    Fingerprint hash(result);
    hash.add(from); hash.add(to);
    hash.add(settings_.sequenceDuration());
    for (size_t n=0;n<clips_.size();++n) {
        auto& t=settings_.tracks[n];
        hash.add(t.rate); hash.add(t.offset); hash.add(t.enabled); hash.add(t.loop);
        hash.add(double(clips_[n].size()));
        for (auto& clip:clips_[n]) {
            hash.add(clip.at); hash.add(clip.duration); hash.add(clip.action);
            hash.add(clip.range.length); hash.add(clip.range.loop);
            hash.add(clip.range.in); hash.add(clip.range.rate);
            hash.add(double(clip.events.size()));
            for (auto& e:clip.events) {
                hash.add(e.time); hash.add(e.name);
                hash.add(e.values.integer); hash.add(e.values.number); hash.add(e.values.text);
                hash.add(e.values.audio); hash.add(e.values.volume); hash.add(e.values.balance);
            }
        }
    }
    return result;
}

int Timeline::flips(double time) const {
    time=settings_.sequenceTime(time);
    int mask=0;
    for (auto& track:settings_.tracks) {
        auto& actions=track.actions;
        if (actions.empty() || track.enabled.value(time)<.5) continue;
        auto end=std::upper_bound(actions.begin(),actions.end(),time+1e-9,[](double t,const Switch& c){return t<c.at;});
        if (end!=actions.begin() && !(end-1)->ended(time)) mask|=(end-1)->range.flip;
    }
    return mask;
}

const std::vector<int32_t>& Timeline::skinsAt(double time) const {
    if (skinKeys_.empty()) return skins_;
    auto it=std::upper_bound(skinKeys_.begin(),skinKeys_.end(),time+1e-9,[](double t,const ResolvedSet& s){return t<s.at;});
    return (it==skinKeys_.begin()?skinKeys_.begin():it-1)->items;
}
const std::vector<int32_t>& Timeline::hiddenAt(double time) const {
    if (hiddenKeys_.empty()) return hidden_;
    auto it=std::upper_bound(hiddenKeys_.begin(),hiddenKeys_.end(),time+1e-9,[](double t,const ResolvedSet& s){return t<s.at;});
    return (it==hiddenKeys_.begin()?hiddenKeys_.begin():it-1)->items;
}
bool Timeline::hasHiddenSlots() const {
    if (!hidden_.empty()) return true;
    return std::any_of(hiddenKeys_.begin(),hiddenKeys_.end(),[](auto& s){return !s.items.empty();});
}
void Timeline::constraintsAt(double time,std::vector<SaConstraintControl>& out,std::vector<CubicPath>& paths) const {
    out.clear();
    paths.resize(constraints_.size());
    for (auto [index,i]:constraints_) {
        auto& d=settings_.constraints[i];
        auto& path=paths[out.size()];
        path=d.mask?d.mask(*this,time):CubicPath{};
        auto count=path.vertices.size();
        if (count && (count<8 || (count-2)%6)) throw std::runtime_error(sae::tr("蒙版路径数据无效","Invalid mask path"));
        out.push_back({d.path?SA_PATH_CONSTRAINT:SA_TRANSFORM_CONSTRAINT,index,
            float(std::clamp(d.mix.value(time),0.,1.)),float(d.position.value(time)),float(d.spacing.value(time)),
            path.vertices.data(),int32_t(count),path.closed,d.takeover.value(time)>.5});
    }
}

bool Timeline::hasControls() const {
    if (!iks_.empty() || !sliders_.empty() || !bones_.empty()) return true;
    if (settings_.wind.keys().size()>1 || settings_.wind.value(0)!=0) return true;
    return settings_.gravity.keys().size()>1 || settings_.gravity.value(0)!=0;
}
void Timeline::controlsAt(double time,std::vector<SaIkTarget>& iks,std::vector<SaSlider>& sliders,
                          SaForces& forces,std::vector<SaBoneControl>& bones) const {
    iks.clear(); sliders.clear(); bones.clear();
    forces={float(settings_.wind.value(time)),float(settings_.gravity.value(time))};
    for (auto& rs:sliders_) {
        auto& src=settings_.sliders[rs.source];
        double duration=rs.duration>0?rs.duration:1.;
        float mix=float(std::clamp(src.mix.value(time),0.,1.));
        float value=float(src.value.value(time)*duration);
        bool additive=src.mode.value(time)<1.5;
        if (mix && (!additive || value)) sliders.push_back({rs.index,value,mix,additive});
    }
    for (auto& ri:iks_) {
        auto& src=settings_.iks[ri.source];
        double mix=std::clamp(src.mix.value(time),0.,1.);
        if (mix<=0 || !src.target) continue;
        int mode=std::clamp(int(std::llround(src.mode.value(time))),int(SA_BONE_ADDITIVE),int(SA_BONE_TAKEOVER));
        auto [x,y]=src.target(*this,time,mode);
        if (!std::isfinite(x) || !std::isfinite(y)) continue;
        iks.push_back({ri.index,mode,x,y,float(mix)});
    }
    for (auto& rb:bones_) {
        auto& src=settings_.bones[rb.source];
        double mix=std::clamp(src.mix.value(time),0.,1.);
        if (mix<=0 || !src.pose) continue;
        int mode=std::clamp(int(std::llround(src.mode.value(time))),int(SA_BONE_ADDITIVE),int(SA_BONE_TAKEOVER));
        auto ov=src.pose(*this,time,mode);
        if (!std::isfinite(ov.x) || !std::isfinite(ov.y)) continue;
        ov.index=rb.index;
        ov.mode=mode;
        ov.mix=float(mix);
        bones.push_back(ov);
    }
}

// Count whole passes before snapping the final boundary to a composition frame.
double Timeline::nextActionTime(double limit,size_t n,int passes) const {
    if (clips_.at(n).empty()) throw std::runtime_error(sae::tr("没有可接续的动画","No animation to append"));
    auto& clip=clips_[n].back();
    auto& track=settings_.tracks[n];
    if (track.offset.keys().size()!=1)
        throw std::runtime_error(sae::tr("偏移有关键帧，请手动插帧","Offset is keyframed. Insert a key manually"));
    if (passes<1 || (passes>1 && clip.duration<=0)) throw std::runtime_error(sae::tr("动画没有可重复的时长","Animation has no loop duration"));
    if (clip.duration<=0) return clip.at;
    double clipRate=clip.range.rate;
    if (clipRate==0) throw std::runtime_error(sae::tr("播放速度为零，请手动插帧","Speed is zero. Insert a key manually"));
    // Reader supplies linear rate samples. An integral is monotone until a reversal.
    double left=clip.at,right=limit;
    auto& rate=track.rate;
    double direction=clipRate*rate.integral(left,right)<0?-1:1;
    auto check=[&](double speed) {
        if (speed*clipRate*direction<0) throw std::runtime_error(sae::tr("播放速度发生反向变化，请手动插帧","Speed reverses direction. Insert a key manually"));
    };
    check(rate.value(left));check(rate.value(right));
    for (auto& key:rate.keys()) if (key.at>left && key.at<right) check(key.value);
    double distance=passes*clip.duration;
    if (clip.range.in!=0) {
        double offset=wrap(clip.range.in,clip.duration,true);
        double firstPass=direction>0?(clip.duration-offset):(offset>1e-6?offset:clip.duration);
        if (firstPass<=1e-6) firstPass=clip.duration;
        distance=firstPass+(passes-1)*clip.duration;
    }
    auto elapsed=[&](double at){return direction*clipRate*rate.integral(clip.at,at);};
    if (elapsed(right)==0) throw std::runtime_error(sae::tr("播放速度为零，请手动插帧","Speed is zero. Insert a key manually"));
    if (elapsed(right)<distance) throw std::runtime_error(sae::tr("末段超出范围，请延长图层或合成","The last clip exceeds the layer or composition. Extend its duration"));
    for (int i=0;i<48;++i) {
        double mid=(left+right)*.5;
        if (elapsed(mid)<distance) left=mid; else right=mid;
    }
    if (passes>1) {
        if (!clip.range.repeats(track.loop.value(clip.at)>=.5)) throw std::runtime_error(sae::tr("请先开启该轨道的循环","Enable looping on this track first"));
        for (auto& key:track.loop.keys()) if (clip.range.loop<0 && key.at>clip.at && key.at<right && key.value<.5)
            throw std::runtime_error(sae::tr("动画播放期间关闭了循环","Looping was disabled inside the clip"));
    }
    return right;
}

double Timeline::clock(size_t track,const Clip& clip,double time,bool loop) const {
    const auto& t=settings_.tracks[track];
    if (time<clip.at && time>=clip.at-1e-9) time=clip.at;
    if (clip.holdFrom>clip.at) time=std::min(time,clip.holdFrom);
    double base=clip.range.in;
    double clipRate=clip.range.rate;
    if (!loop && clipRate<0 && base==0 && clip.duration>0) base=clip.duration;
    double local=t.offset.value(time)+base;
    return local+clipRate*t.rate.integral(clip.at,time);
}

void Timeline::resolve(double time,double previous,std::vector<SaKey>& keys) const {
    keys.clear();
    // Sample the arrangement locally, but report absolute start times to Spine
    // so transitions and physics still advance on the continuous host clock.
    double localTime=settings_.sequenceTime(time);
    double origin=time-localTime;
    time=localTime;
    previous-=origin;
    for (size_t n=0;n<clips_.size();++n) {
        auto& clips=clips_[n];
        auto& t=settings_.tracks[n];
        if (clips.empty() || t.enabled.value(time)<.5) continue;
        auto end=std::upper_bound(clips.begin(),clips.end(),time+1e-9,[](double a,const Clip& b){return a<b.at;});
        if (end==clips.begin()) {
            if (n>0 || clips.front().at>0) continue;
            ++end; // negative pre-roll on the primary track
        }
        auto first=end-1;
        if (first->action<0) continue;
        if (first->range.length>0 && time>=first->at+first->range.length-1e-8) continue;
        double switchTime=std::max(time,first->at);
        // Keep recursive interrupted mixes even if the first transition would
        // already have finished by the final sample.
        while (first!=clips.begin() && !first->fade && switchTime-first->at<first->mix) {
            switchTime=first->at;
            --first;
        }
        // Keep the last pose as the outgoing entry during a manual loop
        // transition. Do not replay its keys or alter the initial entrance.
        bool returning=!n && origin>1e-8 && time<loopMix_ && first==clips.begin();
        if (returning) {
            auto& tail=clips.back();
            double period=settings_.sequenceDuration();
            double at=std::max(tail.at,period-1e-6);
            bool repeat=tail.range.repeats(t.loop.value(at)>=.5);
            float local=float(wrap(clock(n,tail,at,repeat),tail.duration,repeat));
            keys.push_back({0,tail.action,0,0,local,local,1,0,origin-period+tail.at});
        }
        for (auto it=first;it!=end;++it) {
            bool loop=it->range.repeats(t.loop.value(time)>=.5);
            double alpha=it->fade?std::clamp((time-it->at)/it->mix,0.,1.):1.;
            if (it+1==end && it->range.fadeOut>0 && it->range.length>0)
                alpha*=std::clamp((it->at+it->range.length-time)/it->range.fadeOut,0.,1.);
            double local=wrap(clock(n,*it,time,loop),it->duration,loop);
            double last=previous<it->at-1e-9?-1:wrap(clock(n,*it,previous,loop),it->duration,loop);
            keys.push_back({int(n),it->action,loop,t.additive.value(time)>=.5,
                            float(local),float(last),float(alpha*std::clamp(t.weight.value(time),0.,1.)),
                            float(returning && it==first?loopMix_:it->mix),origin+it->at});
        }
    }
}
}
