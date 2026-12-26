#include "project/actions.h"
#include "model/pins.h"
#include <algorithm>
#include <cstring>
#include <set>

namespace sae::ae::project {
namespace {
struct OutlineShape {
    bool closed=false;
    std::vector<AEGP_MaskVertex> vertices;
};
OutlineShape outlineVertices(const SaFrame&,const SaOutline&,const Transform&);

bool sameShape(const OutlineShape& a,const OutlineShape& b) {
    return a.closed==b.closed && std::equal(a.vertices.begin(),a.vertices.end(),b.vertices.begin(),b.vertices.end(),
        [](const auto& u,const auto& v) {
            return u.x==v.x && u.y==v.y && u.tan_in_x==v.tan_in_x && u.tan_in_y==v.tan_in_y &&
                   u.tan_out_x==v.tan_out_x && u.tan_out_y==v.tan_out_y;
        });
}
AEGP_LayerH createShape(Instance& fx,const Comp& comp,const std::string& name) {
    auto& h=fx.host;
    AEGP_LayerH layer=nullptr;
    SAE_CHECK(h.comps->AEGP_CreateVectorLayerInComp(comp.comp,&layer));
    SAE_CHECK(h.layers->AEGP_SetLayerName(layer,unicode(wide(name))));
    bool threeD=h.flags(fx.layer)&AEGP_LayerFlag_LAYER_IS_3D;
    if (threeD) SAE_CHECK(h.layers->AEGP_SetLayerFlag(layer,AEGP_LayerFlag_LAYER_IS_3D,true));
    SAE_CHECK(h.layers->AEGP_SetLayerParent(layer,fx.layer));
    neutral(h,layer,threeD);
    Stream(h,layer,AEGP_LayerStream_ANCHORPOINT).set(vector(0,0,0));
    Stream(h,layer,AEGP_LayerStream_POSITION).set(vector(fx.width*.5,fx.height*.5,0));
    return layer;
}

void pathStream(const Session& h,AEGP_LayerH layer,Stream& path) {
    Suite<AEGP_DynamicStreamSuite4> api(h.basic,kAEGPDynamicStreamSuite,kAEGPDynamicStreamSuiteVersion4);
    Stream root(h),contents(h),group(h);
    SAE_CHECK(api->AEGP_GetNewStreamRefForLayer(h.id,layer,&root.ref));
    SAE_CHECK(api->AEGP_GetNewStreamRefByMatchname(h.id,root.ref,"ADBE Root Vectors Group",&contents.ref));
    constexpr char match[]="ADBE Vector Shape - Group";
    A_long count=0;
    SAE_CHECK(api->AEGP_GetNumStreamsInGroup(contents.ref,&count));
    for (A_long i=0;i<count;++i) {
        Stream item(h);
        SAE_CHECK(api->AEGP_GetNewStreamRefByIndex(h.id,contents.ref,i,&item.ref));
        char type[AEGP_MAX_STREAM_MATCH_NAME_SIZE]{};
        SAE_CHECK(api->AEGP_GetMatchName(item.ref,type));
        if (std::strcmp(type,match)) continue;
        if (group.ref) throw std::runtime_error(tr("形状图层有多条顶层路径，无法确定烘焙目标","Multiple top-level paths on baked shape layer"));
        std::swap(group.ref,item.ref);
    }
    if (!group.ref) SAE_CHECK(api->AEGP_AddStream(h.id,contents.ref,match,&group.ref));
    SAE_CHECK(api->AEGP_GetNewStreamRefByMatchname(h.id,group.ref,"ADBE Vector Shape",&path.ref));
}

void resizeOutline(const Session& h,const AEGP_MaskOutlineSuite3& api,AEGP_MaskOutlineValH shape,int count) {
    SAE_CHECK(api.AEGP_SetMaskOutlineOpen(shape,true));
    A_long segments=0;
    SAE_CHECK(api.AEGP_GetMaskOutlineNumSegments(shape,&segments));
    int existing=segments?int(segments)+1:0;
    if (!existing) {
        AEGP_ErrReportState quiet{};
        AEGP_MaskVertex probe{};
        bool quieted=!h.util->AEGP_StartQuietErrors(&quiet);
        if (!api.AEGP_GetMaskOutlineVertexInfo(shape,0,&probe)) existing=1;
        if (quieted) h.util->AEGP_EndQuietErrors(false,&quiet);
    }
    for (int j=existing;j<count;++j) SAE_CHECK(api.AEGP_CreateVertex(shape,j));
    for (int j=existing-1;j>=count;--j) SAE_CHECK(api.AEGP_DeleteVertex(shape,j));
}

void writeOutlineVertices(const AEGP_MaskOutlineSuite3& api,AEGP_MaskOutlineValH shape,const OutlineShape& key,int count) {
    SAE_CHECK(api.AEGP_SetMaskOutlineOpen(shape,!key.closed));
    for (int j=0;j<count;++j) {
        auto vertex=key.vertices.empty()?AEGP_MaskVertex{}:key.vertices[j];
        SAE_CHECK(api.AEGP_SetMaskOutlineVertexInfo(shape,j,&vertex));
    }
}

void writeOutlineKeys(const Session& h,AEGP_LayerH layer,const Stream& path,const BakeGrid& grid,
                      const std::vector<OutlineShape>& keys,bool partial,bool fitLayer) {
    Value value(h,path,ticks(0),true);
    auto shape=value.data.val.mask;
    Suite<AEGP_MaskOutlineSuite3> api(h.basic,kAEGPMaskOutlineSuite,kAEGPMaskOutlineSuiteVersion3);
    auto active=std::find_if(keys.begin(),keys.end(),[](auto& key){return !key.vertices.empty();});
    int count=int(active->vertices.size());
    resizeOutline(h,*api.operator->(),shape,count);
    if (fitLayer) grid.fit(h,layer,partial);
    grid.clear(h,path,partial);
    auto frames=bakeFrames(keys.size(),grid.options.simplify,partial && path.count()>0,
        [&](size_t i,size_t j){return sameShape(keys[i],keys[j]);},[](size_t,size_t){return false;});
    for (auto i:frames) {
        auto& key=keys[i];
        // Keep the path topology stable. Collapse detached frames without keying opacity.
        writeOutlineVertices(*api.operator->(),shape,key,count);
        A_Time local{};
        SAE_CHECK(h.layers->AEGP_ConvertCompToLayerTime(layer,&grid.times[i],&local));
        path.setKey(local,value.data.val,key.vertices.empty() || (i+1<keys.size() && keys[i+1].vertices.empty()));
    }
}

struct MaskHandle {
    const AEGP_MaskSuite6* api;
    AEGP_MaskRefH ref=nullptr;
    ~MaskHandle() { if (ref) api->AEGP_DisposeMask(ref); }
};

void maskParade(const Session& h,AEGP_LayerH layer,Stream& group) {
    Suite<AEGP_DynamicStreamSuite4> dynamic(h.basic,kAEGPDynamicStreamSuite,kAEGPDynamicStreamSuiteVersion4);
    Stream root(h);
    SAE_CHECK(dynamic->AEGP_GetNewStreamRefForLayer(h.id,layer,&root.ref));
    SAE_CHECK(dynamic->AEGP_GetNewStreamRefByMatchname(h.id,root.ref,"ADBE Mask Parade",&group.ref));
}

std::wstring maskName(const Session& h,AEGP_StreamRefH group,A_long index) {
    Suite<AEGP_DynamicStreamSuite4> dynamic(h.basic,kAEGPDynamicStreamSuite,kAEGPDynamicStreamSuiteVersion4);
    Stream stream(h);
    SAE_CHECK(dynamic->AEGP_GetNewStreamRefByIndex(h.id,group,index,&stream.ref));
    AEGP_MemHandle handle=nullptr;
    SAE_CHECK(h.streams->AEGP_GetStreamName(h.id,stream.ref,false,&handle));
    return takeText(h.basic,handle);
}

void setMaskName(const Session& h,AEGP_StreamRefH group,A_long index,const std::wstring& name) {
    Suite<AEGP_DynamicStreamSuite4> dynamic(h.basic,kAEGPDynamicStreamSuite,kAEGPDynamicStreamSuiteVersion4);
    Stream stream(h);
    SAE_CHECK(dynamic->AEGP_GetNewStreamRefByIndex(h.id,group,index,&stream.ref));
    SAE_CHECK(dynamic->AEGP_SetStreamName(stream.ref,unicode(name)));
}

using OutlineJobs=std::map<std::pair<int,std::string>,std::vector<OutlineShape>>;
enum class OutlineUse { shape,mask,constraint };

OutlineJobs sampleOutlines(Instance& fx,const Binding& b,Source& source,
                           const std::vector<std::string>& slots,const BakeGrid& grid,OutlineUse use) {
    if (use!=OutlineUse::shape && (fx.host.flags(fx.layer)&AEGP_LayerFlag_LOCKED))
        throw std::runtime_error(tr("请先解锁 Spine 主图层","Unlock the main Spine layer"));
    auto& rig=source.rig();
    auto playback=fx.playback(b);
    fx.enableDrivers(playback,b,rig);
    Timeline timeline(rig,std::move(playback));
    auto player=source.checkout();
    OutlineJobs jobs;
    for (size_t i=0;i<grid.local.size();++i) {
        double t=grid.local[i];
        auto frame=player.sample(timeline,t,SA_OUTLINES);
        auto m=fx.placement(t,fx.width,fx.height,timeline).matrix(b.reference);
        if (use==OutlineUse::shape) {
            m.x-=fx.width*.5f;
            m.y-=fx.height*.5f;
        }
        for (size_t j=0;j<frame.outline_count;++j) {
            auto& o=frame.outlines[j];
            if (use==OutlineUse::constraint && o.clip) continue;
            auto& slot=rig.slots.at(o.slot).name;
            if (std::find(slots.begin(),slots.end(),slot)==slots.end()) continue;
            // A constraint follows its target slot, including changes of path attachment.
            auto& keys=jobs.try_emplace({o.slot,use==OutlineUse::constraint?slot:o.name},grid.times.size()).first->second;
            keys[i]=outlineVertices(frame,o,m);
        }
    }
    if (jobs.empty() && use!=OutlineUse::constraint)
        throw std::runtime_error(tr("所选插槽在烘焙范围内没有路径或裁剪附件","No path or clipping attachments in the selected slots and range"));
    for (auto& [id,keys]:jobs) {
        size_t count=0;
        for (auto& key:keys) if (!key.vertices.empty()) {
            if (count && count!=key.vertices.size())
                throw std::runtime_error(tr("附件顶点数发生变化，请分段烘焙 ","Vertex count changes. Bake separate ranges  ")+id.second);
            count=key.vertices.size();
        }
    }
    return jobs;
}

OutlineShape outlineVertices(const SaFrame& frame,const SaOutline& outline,const Transform& m) {
    OutlineShape result{bool(outline.closed),std::vector<AEGP_MaskVertex>(outline.count+!outline.closed)};
    for (size_t i=0;i<outline.count;++i) {
        auto& v=result.vertices[i];
        if (outline.clip) {
            auto& edge=frame.clip_edges[outline.first+i];
            auto p=m.map(edge.x0,edge.y0);
            v.x=p.x;v.y=p.y;
            continue;
        }
        auto& curve=frame.paths[outline.first+i];
        auto point=[&](int j){return m.map(curve.x[j],curve.y[j]);};
        auto p=point(0),a=point(1),b=point(2),q=point(3);
        v.x=p.x;v.y=p.y;
        v.tan_out_x=a.x-p.x;v.tan_out_y=a.y-p.y;
        auto& next=result.vertices[(i+1)%result.vertices.size()];
        next.x=q.x;next.y=q.y;
        next.tan_in_x=b.x-q.x;next.tan_in_y=b.y-q.y;
    }
    return result;
}

struct MaskWriter {
    const Session& h;
    AEGP_LayerH layer;
    Suite<AEGP_MaskSuite6> masks;
    Stream parade;
    std::map<std::wstring,A_long> names;

    explicit MaskWriter(Instance& fx):h(fx.host),layer(fx.layer),masks(h.basic,kAEGPMaskSuite,kAEGPMaskSuiteVersion6),parade(h) {
        maskParade(h,layer,parade);
        A_long count=0;
        SAE_CHECK(masks->AEGP_GetLayerNumMasks(layer,&count));
        for (A_long i=0;i<count;++i) names.emplace(maskName(h,parade.ref,i),i);
    }

    AEGP_MaskIDVal write(const BakeGrid& grid,const std::vector<OutlineShape>& keys,const std::wstring& base,bool reuse) {
        MaskHandle mask{masks.operator->()};
        auto existing=names.find(base);
        bool update=reuse && existing!=names.end();
        if (update) {
            SAE_CHECK(masks->AEGP_GetLayerMaskByIndex(layer,existing->second,&mask.ref));
            A_Boolean locked=false;
            SAE_CHECK(masks->AEGP_GetMaskLockState(mask.ref,&locked));
            if (locked) throw std::runtime_error(tr("请先解锁蒙版 ","Unlock mask  ")+utf8(base));
        } else {
            auto name=base;
            for (int i=2;names.count(name);++i) name=base+L" "+std::to_wstring(i);
            A_long index=-1;
            SAE_CHECK(masks->AEGP_CreateNewMask(layer,&mask.ref,&index));
            SAE_CHECK(masks->AEGP_SetMaskMode(mask.ref,PF_MaskMode_NONE));
            setMaskName(h,parade.ref,index,name);
            names.emplace(name,index);
        }
        Stream path(h,mask.ref);
        writeOutlineKeys(h,layer,path,grid,keys,update && grid.options.workArea,false);
        AEGP_MaskIDVal id=0;
        SAE_CHECK(masks->AEGP_GetMaskID(mask.ref,&id));
        return id;
    }
};
}

// Sample the original animation before any of the new drivers or masks can affect it.
// Commit the keys and their assignments inside the caller's single binding undo group.
WritePathMasks preparePathMasks(Instance& fx,const Comp& comp,const Binding& original,Source& source,
                                std::vector<PathBind> paths,BakeOptions options) {
    BakeGrid grid(fx,comp,options);
    std::vector<std::string> slots;
    for (auto& p:paths) slots.push_back(source.rig().slots.at(p.targetSlot).name);
    auto jobs=sampleOutlines(fx,original,source,slots,grid,OutlineUse::constraint);
    if (jobs.empty()) return {};
    A_Time end{};
    SAE_CHECK(fx.host.layers->AEGP_ConvertCompToLayerTime(fx.layer,&grid.end,&end));
    return [&fx,grid=std::move(grid),jobs=std::move(jobs),paths=std::move(paths),stop=seconds(end)](Binding& b) {
        MaskWriter masks(fx);
        for (auto& p:paths) {
            auto it=std::find_if(jobs.begin(),jobs.end(),[&](auto& job){return job.first.first==p.targetSlot;});
            if (it==jobs.end()) continue;
            auto& driver=b.pathDrivers.at(p.driver);
            auto& keys=it->second;
            AEGP_StreamVal2 value{};
            value.mask_id=masks.write(grid,keys,wide(driver.constraint),false);
            fx.stream(pathMaskParam(driver.slot)).set(value);
            for (size_t i=0;i<keys.size();) {
                if (keys[i].vertices.empty()) { ++i;continue; }
                auto first=i;
                while (i<keys.size() && !keys[i].vertices.empty()) ++i;
                if (!grid.options.workArea && !first && i==keys.size()) break;
                driver.bakedMask=value.mask_id;
                driver.maskRanges.emplace_back(grid.local[first],i==keys.size()?stop:grid.local[i]);
            }
        }
    };
}

int bakeShapes(Instance& fx,const std::vector<std::string>& slots,BakeOptions options) {
    auto& h=fx.host;
    Comp comp(h,fx.layer);
    auto b=fx.read();
    auto source=sourceFor(h,b);
    auto& rig=source->rig();
    BakeGrid grid(fx,comp,options);
    auto jobs=sampleOutlines(fx,b,*source,slots,grid,OutlineUse::shape);
    Undo undo(h,tr("烘焙 Spine 形状图层","Bake Spine Shape Layers"));
    std::vector<std::pair<int,std::string>> comments;
    comments.reserve(jobs.size());
    for (auto& [id,keys]:jobs) {
        Target target{id.second,rig.slots[id.first].name};
        auto link=std::find_if(b.shapes.begin(),b.shapes.end(),[&](auto& s){return s.target==target;});
        auto layer=link==b.shapes.end()?nullptr:comp.find(link->layer);
        bool partial=options.workArea && layer;
        if (!layer) {
            layer=createShape(fx,comp,target.name);
            ShapeLink created{target,h.layerId(layer),h.layerId(fx.layer)};
            if (link==b.shapes.end()) b.shapes.push_back(created);
            else *link=created;
            comments.emplace_back(created.layer,encodeShapeTag(created));
        } else {
            if (h.flags(layer)&AEGP_LayerFlag_LOCKED)
                throw std::runtime_error(tr("请先解锁形状图层 ","Unlock shape layer  ")+target.name);
            comments.emplace_back(link->layer,encodeShapeTag(*link));
        }
        Stream path(h);
        pathStream(h,layer,path);
        writeOutlineKeys(h,layer,path,grid,keys,partial,true);
    }
    setLayerComments(h,h.compId(fx.layer),comments);
    comp.select(fx.layer);
    return int(jobs.size());
}

int bakeMasks(Instance& fx,const std::vector<std::string>& slots,BakeOptions options) {
    auto& h=fx.host;
    Comp comp(h,fx.layer);
    auto b=fx.read();
    auto source=sourceFor(h,b);
    BakeGrid grid(fx,comp,options);
    auto jobs=sampleOutlines(fx,b,*source,slots,grid,OutlineUse::mask);
    MaskWriter masks(fx);
    Undo undo(h,tr("烘焙 Spine 蒙版路径","Bake Spine Mask Paths"));
    std::set<std::wstring> touched;
    for (auto& [id,keys]:jobs) {
        auto name=wide(id.second);
        if (!touched.insert(name).second) {
            name=wide(source->rig().slots[id.first].name+"_"+id.second);
            touched.insert(name);
        }
        masks.write(grid,keys,name,true);
    }
    comp.select(fx.layer);
    return int(jobs.size());
}
}
