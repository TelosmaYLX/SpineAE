#include "project/actions.h"
#include "model/pins.h"
#include <algorithm>

namespace sae::ae::project {
namespace {
struct Span {
    A_Time start{},duration{},offset{};
    A_Ratio stretch{};
    explicit Span(Instance& fx) {
        auto& layers=fx.host.layers;
        SAE_CHECK(layers->AEGP_GetLayerInPoint(fx.layer,AEGP_LTimeMode_CompTime,&start));
        SAE_CHECK(layers->AEGP_GetLayerDuration(fx.layer,AEGP_LTimeMode_CompTime,&duration));
        SAE_CHECK(layers->AEGP_GetLayerOffset(fx.layer,&offset));
        SAE_CHECK(layers->AEGP_GetLayerStretch(fx.layer,&stretch));
    }
    uint64_t fingerprint(Instance& fx,const Binding& b,const Timeline& tl,const Comp& comp) const {
        auto hash=fx.signature(b,tl);
        for (double n:{seconds(start),seconds(duration),seconds(offset),double(stretch.num)/stretch.den,
                       seconds(comp.frame),double(fx.width),double(fx.height)})
            hash=(hash^uint64_t(std::llround(n*1e6)))*1099511628211ull;
        return hash;
    }
};

template<class Convert>
void bulk(const Session& h,AEGP_LayerH layer,AEGP_LayerStream type,const BakeGrid& grid,bool partial,
          const std::vector<Pin>& pins,Convert convert) {
    Stream s(h,layer,type);
    auto first=grid.clear(h,s,partial);
    auto sample=[&](size_t i){return convert(pins[i]);};
    auto frames=pinFrames(pins.size(),grid.options.simplify,partial && s.count()>0,sample);
    AEGP_AddKeyframesInfoH batch=nullptr;
    SAE_CHECK(h.keys->AEGP_StartAddKeyframes(s.ref,&batch));
    try {
        for (auto i:frames) {
            A_long index=0;
            SAE_CHECK(h.keys->AEGP_AddKeyframes(batch,AEGP_LTimeMode_CompTime,&grid.times[i],&index));
            auto p=sample(i);
            AEGP_StreamValue2 value{s.ref,type==AEGP_LayerStream_ROTATE_Z?scalar(p.x):vector(p.x,p.y,p.z)};
            SAE_CHECK(h.keys->AEGP_SetAddKeyframe(batch,index,&value));
        }
    } catch (...) {
        h.keys->AEGP_EndAddKeyframes(false,batch);
        throw;
    }
    SAE_CHECK(h.keys->AEGP_EndAddKeyframes(true,batch));
    if (type!=AEGP_LayerStream_POSITION || frames.size()==pins.size()) return;
    // A cubic with controls at 1/3 and 2/3 is linear in both space and time.
    for (size_t j=1;j<frames.size();++j) {
        if (frames[j]-frames[j-1]==1) continue;
        auto a=sample(frames[j-1]),b=sample(frames[j]);
        AEGP_StreamValue2 out{s.ref,vector((b.x-a.x)/3,(b.y-a.y)/3,(b.z-a.z)/3)};
        AEGP_StreamValue2 in{s.ref,vector((a.x-b.x)/3,(a.y-b.y)/3,(a.z-b.z)/3)};
        SAE_CHECK(h.keys->AEGP_SetKeyframeSpatialTangents(s.ref,first+A_long(j)-1,nullptr,&out));
        SAE_CHECK(h.keys->AEGP_SetKeyframeSpatialTangents(s.ref,first+A_long(j),&in,nullptr));
    }
}
bool same(const Link& link,const Target& t) { return link.target==t; }
// AE uses row vectors. Solve in the current parent's basis, including its anchor and ancestors.
void rebase(const Session& h,AEGP_LayerH master,AEGP_LayerH parent,const std::vector<A_Time>& times,
            std::vector<Pin>& pins) {
    if (parent==master) return;
    for (size_t i=0;i<times.size();++i) {
        auto [u,v,origin]=parentSpace(h,master,parent,times[i]);
        auto& pin=pins[i];
        auto pos=pin.position;
        pin.z=origin.z+u.z*pos.x+v.z*pos.y;
        Transform t{float(u.x),float(v.x),float(u.y),float(v.y),float(origin.x),float(origin.y)};
        pin.position=t.map(pos.x,pos.y);
        float angle=pin.rotation*.01745329252f,cs=std::cos(angle),sn=std::sin(angle);
        auto axes=decompose({0,0,cs,sn,sn,-cs,1},t);
        pin.rotation=i?unwrap(pins[i-1].rotation,axes.rotation):axes.rotation;
        pin.scaleX*=axes.scaleX*.01f;
        pin.scaleY*=axes.scaleY*.01f;
    }
}
void validate(const Session& h,AEGP_LayerH layer,const Link& l) {
    auto flags=h.flags(layer);
    if (flags&AEGP_LayerFlag_LOCKED) throw std::runtime_error(tr("请先解锁烘焙空对象 ","Unlock baked null  ")+l.target.name);
    if (!!(flags&AEGP_LayerFlag_LAYER_IS_3D)!=l.threeD)
        throw std::runtime_error(tr("烘焙空对象维度已改变 ","Baked null dimensions changed  ")+l.target.name);
}
}

BakeGrid::BakeGrid(Instance& fx,const Comp& comp,BakeOptions options):options(options) {
    auto& h=fx.host;
    SAE_CHECK(h.layers->AEGP_GetLayerInPoint(fx.layer,AEGP_LTimeMode_CompTime,&start));
    SAE_CHECK(h.layers->AEGP_GetLayerDuration(fx.layer,AEGP_LTimeMode_CompTime,&duration));
    double begin=seconds(start),stop=begin+seconds(duration);
    if (options.workArea) {
        A_Time at{},length{};
        SAE_CHECK(h.comps->AEGP_GetCompWorkAreaStart(comp.comp,&at));
        SAE_CHECK(h.comps->AEGP_GetCompWorkAreaDuration(comp.comp,&length));
        begin=std::max(begin,seconds(at));
        stop=std::min(stop,seconds(at)+seconds(length));
        start=ticks(begin);
        duration=ticks(stop-begin);
    }
    end=ticks(stop);
    // Sample on the composition frame grid, evaluating drivers in layer time.
    double frame=seconds(comp.frame);
    int last=int(std::ceil(stop/frame-1e-7));
    for (int i=int(std::ceil(begin/frame-1e-7));i<last;++i) {
        A_Time t=ticks(i*frame),layer{};
        SAE_CHECK(h.layers->AEGP_ConvertCompToLayerTime(fx.layer,&t,&layer));
        times.push_back(t);
        local.push_back(seconds(layer));
    }
    if (times.empty()) throw std::runtime_error(tr("烘焙范围内没有可用帧","No frames in bake range"));
}

A_long BakeGrid::clear(const Session& h,const Stream& s,bool partial) const {
    if (!partial) {
        s.clearKeys();
        return 0;
    }
    for (auto i=s.count();i>0;--i) {
        A_Time t{};
        SAE_CHECK(h.keys->AEGP_GetKeyframeTime(s.ref,i-1,AEGP_LTimeMode_CompTime,&t));
        if (seconds(t)<seconds(start)) return i;
        if (seconds(t)<seconds(end)) SAE_CHECK(h.keys->AEGP_DeleteKeyframe(s.ref,i-1));
    }
    return 0;
}

void BakeGrid::fit(const Session& h,AEGP_LayerH layer,bool partial) const {
    auto at=start,length=duration;
    if (partial) {
        A_Time in{},span{};
        SAE_CHECK(h.layers->AEGP_GetLayerInPoint(layer,AEGP_LTimeMode_CompTime,&in));
        SAE_CHECK(h.layers->AEGP_GetLayerDuration(layer,AEGP_LTimeMode_CompTime,&span));
        if (seconds(in)<seconds(at)) at=in;
        length=ticks(std::max(seconds(end),seconds(in)+seconds(span))-seconds(at));
    }
    SAE_CHECK(h.layers->AEGP_SetLayerInPointAndDuration(layer,AEGP_LTimeMode_CompTime,&at,&length));
}

void neutral(const Session& h,AEGP_LayerH layer,bool threeD) {
    Stream(h,layer,AEGP_LayerStream_ROTATE_Z).set(scalar(0));
    Stream(h,layer,AEGP_LayerStream_SCALE).set(vector(100,100,100));
    if (threeD) {
        Stream(h,layer,AEGP_LayerStream_ORIENTATION).set(vector(0,0,0));
        Stream(h,layer,AEGP_LayerStream_ROTATE_X).set(scalar(0));
        Stream(h,layer,AEGP_LayerStream_ROTATE_Y).set(scalar(0));
    }
}

bool attached(const Comp& comp,const Link& l) {
    auto layer=comp.find(l.layer);
    return layer && (comp.host.flags(layer)&AEGP_LayerFlag_NULL_LAYER);
}
bool dirty(Instance& fx,const Binding& b,const Timeline& tl) {
    auto current=Span(fx).fingerprint(fx,b,tl,Comp(fx.host,fx.layer));
    return std::any_of(b.links.begin(),b.links.end(),[&](auto& l){return l.baked!=current;});
}

WritePins prepareBake(Instance& fx,const Binding& b,Source& source,Playback playback,
                      std::vector<Link> jobs,bool refresh,BakeOptions settings) {
    auto& h=fx.host;
    Comp comp(h,fx.layer);
    if (refresh) {
        jobs.erase(std::remove_if(jobs.begin(),jobs.end(),[&](auto& job){
            return job.master!=h.layerId(fx.layer) || !attached(comp,job) || findTarget(source.rig(),job.target)<0;
        }),jobs.end());
        for (auto& job:jobs) validate(h,comp.find(job.layer),job);
    }
    if (jobs.empty()) return {};
    Span span(fx);
    // Compare the same playback settings as the panel, before adding sampling callbacks.
    auto fingerprint=span.fingerprint(fx,b,Timeline(source.rig(),playback),comp);
    fx.enableDrivers(playback,b,source.rig());
    Timeline tl(source.rig(),std::move(playback));
    BakeGrid grid(fx,comp,settings);
    auto& times=grid.times;
    auto pins=trajectories(source,tl,b,fx,fx.width,fx.height,jobs,grid.local);
    if (refresh) for (size_t i=0;i<jobs.size();++i) {
        auto layer=comp.find(jobs[i].layer);
        rebase(h,fx.layer,h.parent(layer),times,pins[i]);
        // AE compensates 3D parenting in Orientation. Keep that stream intact.
        if (jobs[i].threeD && jobs[i].rotate) {
            Stream orientation(h,layer,AEGP_LayerStream_ORIENTATION);
            for (size_t j=0;j<times.size();++j) {
                A_Time t{};
                SAE_CHECK(h.layers->AEGP_ConvertCompToLayerTime(layer,&times[j],&t));
                double z=Value(h,orientation,t).data.val.three_d.z;
                auto& angle=pins[i][j].rotation;
                angle-=float(std::remainder(z,360.));
                if (j) angle=unwrap(pins[i][j-1].rotation,angle);
            }
        }
    }
    return [&fx,fingerprint,refresh,jobs=std::move(jobs),grid=std::move(grid),
            pins=std::move(pins)](Binding& b) mutable {
        auto& h=fx.host;
        Comp comp(h,fx.layer);
        auto& links=b.links;
        std::vector<std::pair<int,std::string>> comments;
        comments.reserve(jobs.size());
        for (size_t i=0;i<jobs.size();++i) {
            auto& l=jobs[i];
            AEGP_LayerH nullLayer=nullptr;
            if (refresh) {
                nullLayer=comp.find(l.layer);
                l.baked=fingerprint;
                for (auto& link:links) if (link.layer==l.layer) link.baked=fingerprint;
            } else {
                l.baked=fingerprint;
                auto name=wide(l.target.name)+tr(L" 烘焙",L" Baked");
                nullLayer=comp.nullObject(name,fx.layer,l.threeD);
                neutral(h,nullLayer,l.threeD);
                l.master=h.layerId(fx.layer);
                l.layer=h.layerId(nullLayer);
                links.push_back(l);
            }
            bool partial=grid.options.workArea && refresh;
            grid.fit(h,nullLayer,partial);
            bulk(h,nullLayer,AEGP_LayerStream_POSITION,grid,partial,pins[i],[](auto& p){return Vector3{p.position.x,p.position.y,p.z};});
            if (l.rotate) bulk(h,nullLayer,AEGP_LayerStream_ROTATE_Z,grid,partial,pins[i],[](auto& p){return Vector3{p.rotation,0,0};});
            if (l.scale) bulk(h,nullLayer,AEGP_LayerStream_SCALE,grid,partial,pins[i],[](auto& p){return Vector3{p.scaleX,p.scaleY,100};});
            comments.emplace_back(l.layer,encodeBakeTag(l));
        }
        setLayerComments(h,h.compId(fx.layer),comments);
        return int(jobs.size());
    };
}

void selectBaked(Instance& fx,const std::vector<Target>& selected) {
    Comp comp(fx.host,fx.layer);
    auto b=fx.read();
    std::vector<AEGP_LayerH> layers;
    for (auto& link:b.links) {
        if (std::find(selected.begin(),selected.end(),link.target)==selected.end()) continue;
        if (attached(comp,link)) layers.push_back(comp.find(link.layer));
    }
    if (layers.empty()) throw std::runtime_error(tr("未找到所选项目的烘焙空对象","No baked nulls for selection"));
    comp.select(layers);
}

int bake(Instance& fx,const std::vector<Target>& selected,Inherit options,bool refresh,BakeOptions settings) {
    auto& h=fx.host;
    Comp comp(h,fx.layer);
    auto b=fx.read();
    auto source=sourceFor(h,b);
    auto& links=b.links;
    links.erase(std::remove_if(links.begin(),links.end(),[&](auto& l){return !attached(comp,l);}),links.end());
    std::vector<Link> jobs;
    if (refresh) {
        for (auto& link:links)
            if (selected.empty() || std::find(selected.begin(),selected.end(),link.target)!=selected.end())
                jobs.push_back(link);
    } else {
        for (auto& target:selected) {
            auto has=[&](const Link& l){return same(l,target);};
            if (std::none_of(links.begin(),links.end(),has) && std::none_of(jobs.begin(),jobs.end(),has))
                jobs.push_back({target,0,options.rotate,options.scale,options.threeD});
        }
    }
    if (jobs.empty()) return 0;

    auto write=prepareBake(fx,b,*source,fx.playback(b),std::move(jobs),refresh,settings);
    if (!write) return 0;
    Undo undo(h,refresh?tr("重新烘焙 Spine 动画","Rebake Spine Animation"):tr("烘焙 Spine 骨骼","Bake Spine Bones"));
    int count=write(b);
    comp.select(fx.layer);
    return count;
}

}
