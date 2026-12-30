#include "project/actions.h"
#include "model/mask.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>
#include <set>
#include <sstream>

namespace sae::ae::project {
namespace {
struct CompTags {
    std::vector<Link> links;
    std::vector<ShapeLink> shapes;
};
struct TagCache {
    AEGP_TimeStamp stamp{};
    uint64_t layerHash=0;
    ULONGLONG at=0;
    bool hasStamp=false;
    CompTags tags;
};
AEGP_ProjectH tagProject=nullptr;
std::map<int,TagCache> tagCache;
ULONGLONG tagRetryAt=0;

std::string jsQuote(std::string_view text) {
    std::string out;
    out.reserve(text.size()+2);
    out.push_back('"');
    for (unsigned char c:text) {
        if (c=='\\' || c=='"') { out.push_back('\\'); out.push_back(char(c)); }
        else if (c=='\n') out+="\\n";
        else if (c=='\r') out+="\\r";
        else out.push_back(char(c));
    }
    out.push_back('"');
    return out;
}

bool scanCompLayout(const Session& h,AEGP_CompH comp,uint64_t& layerHash) {
    A_long count=0;
    SAE_CHECK(h.layers->AEGP_GetCompNumLayers(comp,&count));
    uint64_t hash=14695981039346656037ull;
    auto mix=[&](uint64_t v){ hash=(hash^v)*1099511628211ull; };
    mix(uint64_t(count));
    bool candidate=false;
    for (A_long i=0;i<count;++i) {
        AEGP_LayerH layer=nullptr;
        SAE_CHECK(h.layers->AEGP_GetCompLayerByIndex(comp,i,&layer));
        int id=h.layerId(layer);
        auto flags=h.flags(layer);
        bool isNull=(flags&AEGP_LayerFlag_NULL_LAYER)!=0;
        bool isVector=false;
        if (!isNull) {
            AEGP_ObjectType type{};
            if (!h.layers->AEGP_GetLayerObjectType(layer,&type)) isVector=(type==AEGP_ObjectType_VECTOR);
        }
        if (isNull || isVector) {
            candidate=true;
            mix(uint64_t(uint32_t(id)));
            mix(isNull?1ull:2ull);
        }
    }
    layerHash=hash;
    return candidate;
}

CompTags readCompTags(const Session& h,AEGP_CompH comp,int compId) {
    Suite<AEGP_ProjSuite6> projects(h.basic,kAEGPProjSuite,kAEGPProjSuiteVersion6);
    AEGP_ProjectH project=nullptr;
    if (!projects->AEGP_GetProjectByIndex(0,&project) && project!=tagProject) {
        tagCache.clear();
        tagRetryAt=0;
        tagProject=project;
    }
    uint64_t layerHash=0;
    if (!scanCompLayout(h,comp,layerHash)) {
        tagCache.erase(compId);
        return {};
    }
    Suite<AEGP_RenderSuite5> render(h.basic,kAEGPRenderSuite,kAEGPRenderSuiteVersion5);
    AEGP_TimeStamp stamp{};
    bool hasStamp=!render->AEGP_GetCurrentTimestamp(&stamp);
    auto now=GetTickCount64();
    auto it=tagCache.find(compId);
    auto cached=[&]() -> CompTags { return it!=tagCache.end()?it->second.tags:CompTags{}; };
    if (it!=tagCache.end() && it->second.layerHash==layerHash && it->second.hasStamp==hasStamp &&
        (hasStamp?!std::memcmp(&it->second.stamp,&stamp,sizeof(stamp)):now-it->second.at<1500))
        return it->second.tags;
    A_Boolean available=false;
    if (now<tagRetryAt || modalDialogOpen(h.basic) || h.util->AEGP_IsScriptingAvailable(&available) || !available)
        return cached();
    auto code="(function(cid){var c=app.project.itemByID(cid),out=[],i,l,s;if(!c)return '';"
              "for(i=1;i<=c.numLayers;i++){l=c.layer(i);s=l.comment;"
              "if(s&&(s.indexOf('"+std::string(bakeTagPrefix)+"')===0||s.indexOf('"+std::string(shapeTagPrefix)+
              "')===0))out.push(l.id+'\\t'+s.replace(/[\\r\\n]+/g,' '));}return out.join('\\n');})("+
              std::to_string(compId)+")";
    auto result=runScript(h.basic,h.id,code.c_str());
    if (!result) {
        tagRetryAt=now+1500;
        return cached();
    }
    tagRetryAt=0;
    const auto& text=result.value;
    CompTags tags;
    size_t pos=0;
    while (pos<text.size()) {
        auto end=text.find('\n',pos);
        if (end==std::string::npos) end=text.size();
        auto line=std::string_view(text).substr(pos,end-pos);
        if (!line.empty() && line.back()=='\r') line.remove_suffix(1);
        auto tab=line.find('\t');
        if (tab!=std::string_view::npos && tab>0) {
            int actualId=0;
            try { actualId=std::stoi(std::string(line.substr(0,tab))); } catch (...) { actualId=0; }
            auto comment=line.substr(tab+1);
            if (actualId) {
                if (auto link=decodeBakeTag(comment); link && link->layer==actualId)
                    tags.links.push_back(std::move(*link));
                else if (auto shape=decodeShapeTag(comment); shape && shape->layer==actualId)
                    tags.shapes.push_back(std::move(*shape));
            }
        }
        pos=end+1;
    }
    std::sort(tags.links.begin(),tags.links.end(),[](auto& a,auto& b){return a.layer<b.layer;});
    std::sort(tags.shapes.begin(),tags.shapes.end(),[](auto& a,auto& b){return a.layer<b.layer;});
    tagCache[compId]=TagCache{stamp,layerHash,now,hasStamp,tags};
    return tags;
}
}

void invalidateCompTags(int compId) {
    tagRetryAt=0;
    if (compId) tagCache.erase(compId);
    else tagCache.clear();
}

void setLayerComments(const Session& h,int compId,const std::vector<std::pair<int,std::string>>& updates) {
    if (updates.empty()) return;
    invalidateCompTags(compId);
    std::ostringstream code;
    code << "(function(cid,items){var c=app.project.itemByID(cid),byId={},i,l,p;if(!c)return 'comp';"
            "for(i=1;i<=c.numLayers;i++){l=c.layer(i);byId[l.id]=l;}"
            "for(i=0;i<items.length;i++){p=items[i];l=byId[p[0]];if(!l)continue;"
            "if(l.locked){if(p[1]!=='')return 'locked';continue;}l.comment=p[1];}return 'ok';})("
         << compId << ",[";
    for (size_t i=0;i<updates.size();++i) {
        if (i) code << ',';
        code << '[' << updates[i].first << ',' << jsQuote(updates[i].second) << ']';
    }
    code << "])";
    auto result=runScript(h.basic,h.id,code.str().c_str());
    if (result.value=="locked") throw std::runtime_error(tr("请先解锁烘焙图层","Unlock baked layers first"));
    if (!result || result.value!="ok")
        throw std::runtime_error(tr("保存烘焙标记失败 ","Cannot save bake metadata  ")+(result.error.empty()?result.value:result.error));
}

int findBakeMaster(const Session& h,AEGP_LayerH nullLayer) {
    if (!nullLayer) return 0;
    AEGP_CompH comp=nullptr;
    SAE_CHECK(h.layers->AEGP_GetLayerParentComp(nullLayer,&comp));
    int id=h.layerId(nullLayer);
    auto tags=readCompTags(h,comp,h.compId(nullLayer));
    for (auto& link:tags.links) if (link.layer==id) return link.master;
    return 0;
}
AEGP_StreamVal2 scalar(double n) {
    AEGP_StreamVal2 v{};
    v.one_d=n;
    return v;
}
AEGP_StreamVal2 vector(double x,double y,double z) {
    AEGP_StreamVal2 v{};
    v.three_d={x,y,z};
    return v;
}
Stream::Stream(const Session& h,AEGP_LayerH layer,AEGP_LayerStream type) : host(h) {
    SAE_CHECK(h.streams->AEGP_GetNewLayerStream(h.id,layer,type,&ref));
}
Stream::Stream(const Session& h,AEGP_EffectRefH effect,Param p) : host(h) {
    SAE_CHECK(h.streams->AEGP_GetNewEffectStreamByIndex(h.id,effect,p,&ref));
}
Stream::Stream(const Session& h,AEGP_MaskRefH mask) : host(h) {
    SAE_CHECK(h.streams->AEGP_GetNewMaskStream(h.id,mask,AEGP_MaskStream_OUTLINE,&ref));
}
Stream::~Stream() {
    if (ref) host.streams->AEGP_DisposeStream(ref);
}
A_long Stream::count() const {
    A_long n=0;
    SAE_CHECK(host.keys->AEGP_GetStreamNumKFs(ref,&n));
    return std::max<A_long>(0,n);
}
std::vector<double> Stream::times() const {
    std::vector<double> result;
    auto n=count();
    result.reserve(n);
    for (A_long i=0;i<n;++i) {
        A_Time t{};
        SAE_CHECK(host.keys->AEGP_GetKeyframeTime(ref,i,AEGP_LTimeMode_LayerTime,&t));
        result.push_back(seconds(t));
    }
    return result;
}
void Stream::set(AEGP_StreamVal2 value) const {
    AEGP_StreamValue2 d{ref,value};
    SAE_CHECK(host.streams->AEGP_SetStreamValue(host.id,ref,&d));
}
void Stream::setKey(A_Time time,AEGP_StreamVal2 value,bool hold) const {
    AEGP_KeyframeIndex index=0;
    AEGP_StreamValue2 d{ref,value};
    SAE_CHECK(host.keys->AEGP_InsertKeyframe(ref,AEGP_LTimeMode_LayerTime,&time,&index));
    SAE_CHECK(host.keys->AEGP_SetKeyframeValue(ref,index,&d));
    if (hold) SAE_CHECK(host.keys->AEGP_SetKeyframeInterpolation(ref,index,AEGP_KeyInterp_HOLD,AEGP_KeyInterp_HOLD));
}
void Stream::clearKeys() const {
    for (auto n=count();n>0;--n) SAE_CHECK(host.keys->AEGP_DeleteKeyframe(ref,n-1));
}
Value::Value(const Session& h,const Stream& stream,A_Time t,bool preExpression) : host(h) {
    SAE_CHECK(host.streams->AEGP_GetNewStreamValue(host.id,stream.ref,AEGP_LTimeMode_LayerTime,&t,preExpression,&data));
}
Value::Value(const Session& h,const Stream& stream,AEGP_KeyframeIndex key) : host(h) {
    SAE_CHECK(h.keys->AEGP_GetNewKeyframeValue(h.id,stream.ref,key,&data));
}

// Preserve the user's effect compositing options across a change of split
// renderer. Copy the underlying value separately from the expression.
void Stream::copyScalarTo(const Stream& dest) const {
    auto& h=host;
    auto n=count();
    if (!n) dest.set(Value(h,*this,ticks(0),true).data.val);
    for (A_long i=0;i<n;++i) {
        A_Time time{};
        SAE_CHECK(h.keys->AEGP_GetKeyframeTime(ref,i,AEGP_LTimeMode_LayerTime,&time));
        dest.setKey(time,Value(h,*this,i).data.val);
    }
#ifdef kAEGPKeyframeSuiteVersion5
    Suite<AEGP_KeyframeSuite5> labels(h.basic,kAEGPKeyframeSuite,kAEGPKeyframeSuiteVersion5,true);
#endif
    for (A_long i=0;i<n;++i) {
        AEGP_KeyframeInterpolationType in{},out{};
        SAE_CHECK(h.keys->AEGP_GetKeyframeInterpolation(ref,i,&in,&out));
        SAE_CHECK(h.keys->AEGP_SetKeyframeInterpolation(dest.ref,i,in,out));
        if (in==AEGP_KeyInterp_BEZIER || out==AEGP_KeyInterp_BEZIER) {
            AEGP_KeyframeEase left{},right{};
            SAE_CHECK(h.keys->AEGP_GetKeyframeTemporalEase(ref,i,0,&left,&right));
            SAE_CHECK(h.keys->AEGP_SetKeyframeTemporalEase(dest.ref,i,0,&left,&right));
            AEGP_KeyframeFlags flags{};
            SAE_CHECK(h.keys->AEGP_GetKeyframeFlags(ref,i,&flags));
            for (auto bit:{AEGP_KeyframeFlag_TEMPORAL_CONTINUOUS,AEGP_KeyframeFlag_TEMPORAL_AUTOBEZIER})
                if (flags&bit) SAE_CHECK(h.keys->AEGP_SetKeyframeFlag(dest.ref,i,bit,true));
        }
#ifdef kAEGPKeyframeSuiteVersion5
        if (labels) {
            A_long label=0;
            SAE_CHECK(labels->AEGP_GetKeyframeLabelColorIndex(ref,i,&label));
            if (label) SAE_CHECK(labels->AEGP_SetKeyframeLabelColorIndex(dest.ref,i,label));
        }
#endif
    }
    AEGP_MemHandle handle=nullptr;
    SAE_CHECK(h.streams->AEGP_GetExpression(h.id,ref,&handle));
    auto text=takeText(h.basic,handle);
    if (!text.empty()) {
        A_Boolean enabled=false;
        SAE_CHECK(h.streams->AEGP_GetExpressionState(h.id,ref,&enabled));
        SAE_CHECK(h.streams->AEGP_SetExpression(h.id,dest.ref,unicode(text)));
        SAE_CHECK(h.streams->AEGP_SetExpressionState(h.id,dest.ref,enabled));
    }
}

double Session::layerTime(AEGP_LayerH layer) const {
    A_Time t{};
    SAE_CHECK(layers->AEGP_GetLayerCurrentTime(layer,AEGP_LTimeMode_LayerTime,&t));
    return seconds(t);
}
double Session::playbackTime(AEGP_LayerH layer,bool* previewing) const {
    if (previewing) *previewing=false;
    AEGP_CompH comp=nullptr;
    AEGP_ItemH item=nullptr;
    AEGP_ItemViewP view=nullptr;
    Suite<AEGP_ItemViewSuite1> itemView(basic,kAEGPItemViewSuite,kAEGPItemViewSuiteVersion1,true);
    if (itemView && !layers->AEGP_GetLayerParentComp(layer,&comp) && comp &&
        !comps->AEGP_GetItemFromComp(comp,&item) && item &&
        !items->AEGP_GetItemMRUView(item,&view) && view) {
        A_Boolean active=false;
        A_Time compTime{},local{};
        if (!itemView->AEGP_GetItemViewPlaybackTime(view,&active,&compTime) && active) {
            if (previewing) *previewing=true;
            if (!layers->AEGP_ConvertCompToLayerTime(layer,&compTime,&local))
                return seconds(local);
        }
    }
    return layerTime(layer);
}
Instance::Instance(const Session& h,AEGP_LayerH l,AEGP_EffectRefH e,bool isView)
    : effect(e),view(isView),host(h),layer(l) {
    AEGP_ItemH item=nullptr;
    try {
        now=h.layerTime(layer);
        SAE_CHECK(h.layers->AEGP_GetLayerSourceItem(layer,&item));
        if (item) SAE_CHECK(h.items->AEGP_GetItemDimensions(item,&width,&height));
        else {
            Comp parent(h,l);
            width=parent.width;height=parent.height;
        }
    } catch (...) { h.effects->AEGP_DisposeEffect(e); throw; }
}
Instance::~Instance() {
    for (auto& stream:channels) stream.reset();
    host.effects->AEGP_DisposeEffect(effect);
}
std::unique_ptr<Instance> Instance::find(const Session& h,AEGP_LayerH layer) {
    bool view=false;
    if (layer) if (auto effect=h.findEffect(layer,nullptr,&view)) return std::make_unique<Instance>(h,layer,effect,view);
    return {};
}
std::unique_ptr<Instance> Instance::create(const Comp& comp,const std::wstring& name,AEGP_ItemH source,bool view) {
    auto& h=comp.host;
    auto key=h.installed(view);
    AEGP_LayerH layer=nullptr;
    if (source) {
        SAE_CHECK(h.layers->AEGP_AddLayer(source,comp.comp,&layer));
    } else {
        const AEGP_ColorVal color{1,0,0,0};
        SAE_CHECK(h.comps->AEGP_CreateSolidInComp(unicode(L"SpineAE"),comp.width,comp.height,&color,comp.comp,&comp.duration,&layer));
        AEGP_ItemH item=nullptr;
        if (!h.layers->AEGP_GetLayerSourceItem(layer,&item) && item)
            SAE_CHECK(h.items->AEGP_SetItemComment(item,unicode(wide(solidTag))));
    }
    SAE_CHECK(h.layers->AEGP_SetLayerName(layer,unicode(name)));
    A_Time zero{0,1};
    SAE_CHECK(h.layers->AEGP_SetLayerOffset(layer,&zero));
    SAE_CHECK(h.layers->AEGP_SetLayerInPointAndDuration(layer,AEGP_LTimeMode_CompTime,&zero,&comp.duration));
    AEGP_EffectRefH effect=nullptr;
    SAE_CHECK(h.effects->AEGP_ApplyEffect(h.id,layer,key,&effect));
    return std::make_unique<Instance>(h,layer,effect,view);
}
Stream& Instance::stream(Param p) {
    auto& s=channels[p];
    if (!s) {
        auto index=view?Param(viewIndex(p)):p;
        if (!index) throw std::logic_error("Missing SpineAE stream");
        s=std::make_unique<Stream>(host,effect,index);
    }
    return *s;
}
double Instance::value(Param p,double time) {
    Value v(host,stream(p),ticks(time));
    return parameters[p-1].kind==Kind::mask?v.data.val.mask_id:v.data.val.one_d;
}
LayerMask::LayerMask(const Session& h,AEGP_LayerH layer,AEGP_MaskIDVal id)
    : api(h.basic,kAEGPMaskSuite,kAEGPMaskSuiteVersion6) {
    if (!id) return;
    A_long count=0;
    SAE_CHECK(api->AEGP_GetLayerNumMasks(layer,&count));
    for (A_long i=0;i<count;++i) {
        SAE_CHECK(api->AEGP_GetLayerMaskByIndex(layer,i,&ref));
        AEGP_MaskIDVal current=0;
        auto err=api->AEGP_GetMaskID(ref,&current);
        if (!err && id==current) { index=i;return; }
        api->AEGP_DisposeMask(ref);
        ref=nullptr;
        SAE_CHECK(err);
    }
}

CubicPath Instance::mask(Param p,double time) {
    LayerMask mask(host,layer,AEGP_MaskIDVal(value(p,time)));
    if (!mask.ref) return {};
    Suite<AEGP_MaskOutlineSuite3> paths(host.basic,kAEGPMaskOutlineSuite,kAEGPMaskOutlineSuiteVersion3);
    Stream outline(host,mask.ref);
    Value v(host,outline,ticks(time));
    auto shape=v.data.val.mask;
    A_Boolean open=false;
    A_long segments=0;
    SAE_CHECK(paths->AEGP_IsMaskOutlineOpen(shape,&open));
    SAE_CHECK(paths->AEGP_GetMaskOutlineNumSegments(shape,&segments));
    return maskCubics(segments,!open,width,height,[&](int j){
        AEGP_MaskVertex vertex{};
        SAE_CHECK(paths->AEGP_GetMaskOutlineVertexInfo(shape,j,&vertex));
        return vertex;
    });
}
Vector3 Instance::world(Param p,double time) {
    auto point=Value(host,stream(p),ticks(time)).data.val.three_d;
    return {point.x,point.y,point.z};
}
std::vector<double> Instance::times(Param p) { return stream(p).times(); }
void Instance::enableDrivers(Playback& playback,const Binding& b,const Rig& rig) {
    // UI checkouts lack a PF_State. Give each bind or bake a separate history
    // while retaining checkpoints between frames of that operation.
    static std::atomic<uint64_t> serial{0};
    auto revision=--serial;
    if (!rig.physics.empty()) enableMotion(playback,b.reference,revision);
    enableControls(playback,b,b.reference,revision);
}
void Instance::number(Param p,double n,bool key) {
    auto& s=stream(p);
    if (key || s.count()) s.setKey(ticks(now),scalar(n),parameters[p-1].kind==Kind::action);
    else s.set(scalar(n));
}
namespace {
Binding storedBinding(Instance& fx) {
    auto& host=fx.host;
    Value value(host,fx.stream(Data),ticks(fx.current()));
    Handles handles(host.basic,kPFHandleSuite,kPFHandleSuiteVersion1);
    return Binding::decode(readHandle(handles,reinterpret_cast<PF_Handle>(value.data.val.arbH)));
}
void storeBinding(Instance& fx,const Binding& b) {
    auto& host=fx.host;
    Handles handles(host.basic,kPFHandleSuite,kPFHandleSuiteVersion1);
    auto& s=fx.stream(Data);
    auto handle=makeHandle(handles,b.encode());
    AEGP_StreamValue2 data{};
    data.streamH=s.ref;
    data.val.arbH=reinterpret_cast<AEGP_ArbBlockVal>(handle);
    auto err=host.streams->AEGP_SetStreamValue(host.id,s.ref,&data);
    handles->host_dispose_handle(handle);
    check(err,tr("保存 Spine 数据","Save Spine Data"));
}
Binding readRaw(Instance& fx) {
    auto& host=fx.host;
    auto b=storedBinding(fx);
    if (!b.owner) {
        if (!b.parts.empty() && !ownsParts(b,*host.layers.operator->(),fx.layer)) {
            b.parts.clear();
            b.splitMaster=0;
        }
        auto id=[&](Param p){return Value(host,fx.stream(p),ticks(fx.current())).data.val.layer_id;};
        for (auto& d:b.ikDrivers) d.layer=id(ikLayerParam(d.slot));
        for (auto& d:b.boneDrivers) d.layer=id(boneLayerParam(d.slot));
        for (auto& d:b.textureReplaces)
            if (size_t(d.slot)<textureReplaceSlots) d.layer=id(textureLayerParam(d.slot));
    }
    return b;
}
}
void Instance::migrateWarmup(std::optional<Undo>& undo) {
    auto b=storedBinding(*this);
    if (!b.legacyWarmupCycles) return;
    if (!undo) undo.emplace(host,tr("迁移 Spine 预热次数","Migrate Spine warm-up cycles"));
    // Linked views read the master's existing LinkMotion channel.
    if (!b.owner && !view) {
        double old=value(Warmup,0);
        int count=b.warmupCount(old);
        if (old!=count) number(Warmup,count);
    }
    b.legacyWarmupCycles.reset();
    storeBinding(*this,b);
}
Binding Instance::read() {
    auto b=readRaw(*this);
    if (!b.owner && !b.file.empty()) {
        auto master=host.layerId(layer);
        // Ctrl+D copies arbitrary data verbatim. Only the original master owns its bakes.
        auto foreign=[&](auto& link){return link.master!=master;};
        b.links.erase(std::remove_if(b.links.begin(),b.links.end(),foreign),b.links.end());
        b.shapes.erase(std::remove_if(b.shapes.begin(),b.shapes.end(),foreign),b.shapes.end());
        AEGP_CompH comp=nullptr;
        SAE_CHECK(host.layers->AEGP_GetLayerParentComp(layer,&comp));
        auto tags=readCompTags(host,comp,host.compId(layer));
        std::set<int> linkIds;
        std::vector<Link> mergedLinks;
        for (auto& l:tags.links) if (l.master==master && linkIds.insert(l.layer).second) mergedLinks.push_back(l);
        for (auto& l:b.links) if (linkIds.insert(l.layer).second) mergedLinks.push_back(l);
        std::sort(mergedLinks.begin(),mergedLinks.end(),[](auto& a,auto& b){return a.layer<b.layer;});
        b.links=std::move(mergedLinks);
        std::set<int> shapeIds;
        std::vector<ShapeLink> mergedShapes;
        for (auto& s:tags.shapes) if (s.master==master && shapeIds.insert(s.layer).second) mergedShapes.push_back(s);
        for (auto& s:b.shapes) if (shapeIds.insert(s.layer).second) mergedShapes.push_back(s);
        std::sort(mergedShapes.begin(),mergedShapes.end(),[](auto& a,auto& b){return a.layer<b.layer;});
        b.shapes=std::move(mergedShapes);
        b.markerRevision=readMarkerRevision(host,layer,b.markerRevision);
    } else if (!b.links.empty() || !b.shapes.empty()) {
        b.links.clear();
        b.shapes.clear();
    }
    return b;
}
namespace {
std::array<bool,Count> visibleControls(const Binding& b) {
    std::array<bool,Count> visible{};
    if (b.file.empty() || !b.refRegion.empty()) return visible;
    if (b.owner) {
        visible[MasterButton]=true;
        return visible;
    }
    for (size_t n=1;n<std::size(trackParams);++n)
        if (b.keyedStart[n]) visible[TrackGroup]=visible[trackParams[n].group]=true;
    visitDriverGroups(b,[&](const DriverLayout& layout,int slot,const auto&) {
        visible[ControlGroup]=visible[layout.category]=true;
        std::fill(visible.begin()+layout.group(slot),visible.begin()+layout.end(slot),true);
    });
    for (auto& d:b.textureReplaces) if (size_t(d.slot)<textureReplaceSlots) {
        visible[TextureGroup]=visible[textureSlotGroup(d.slot)]=true;
        visible[textureLayerParam(d.slot)]=visible[textureModeParam(d.slot)]=true;
        for (auto p:textureTransforms(d.slot)) visible[p]=true;
    }
    return visible;
}
}

void Instance::write(const Binding& b) {
    auto current=readRaw(*this);
    auto before=visibleControls(current);
    // Migrate legacy Data-stored bake/shape entries to target layer comments when
    // another edit already writes Data, keeping baking itself Data-free.
    if (!current.owner && !b.owner && !b.file.empty() && (!current.links.empty() || !current.shapes.empty())) {
        AEGP_CompH comp=nullptr;
        SAE_CHECK(host.layers->AEGP_GetLayerParentComp(layer,&comp));
        int cid=host.compId(layer),master=host.layerId(layer);
        auto tags=readCompTags(host,comp,cid);
        std::set<int> taggedLinks,taggedShapes;
        for (auto& l:tags.links) if (l.master==master) taggedLinks.insert(l.layer);
        for (auto& s:tags.shapes) if (s.master==master) taggedShapes.insert(s.layer);
        std::vector<std::pair<int,std::string>> migrate;
        Comp targetComp(host,layer);
        for (auto& l:b.links)
            if (l.master==master && !taggedLinks.count(l.layer) && attached(targetComp,l))
                migrate.emplace_back(l.layer,encodeBakeTag(l));
        for (auto& s:b.shapes)
            if (s.master==master && !taggedShapes.count(s.layer) && targetComp.find(s.layer))
                migrate.emplace_back(s.layer,encodeShapeTag(s));
        setLayerComments(host,cid,migrate);
    }
    Binding stored=b;
    stored.links.clear();
    stored.shapes.clear();
    stored.markerRevision=0;
    storeBinding(*this,stored);
    // AE only honors PF_PUI_INVISIBLE at setup. Toggle actual stream visibility
    // in the same undo group as the binding, including the group header.
    if (view) return;
    auto after=visibleControls(b);
    if (before==after) return;
    Suite<AEGP_DynamicStreamSuite4> dynamic(host.basic,kAEGPDynamicStreamSuite,kAEGPDynamicStreamSuiteVersion4);
    auto setVisible=[&](Param p) {
        if (before[p]==after[p]) return;
        SAE_CHECK(dynamic->AEGP_SetDynamicStreamFlag(stream(p).ref,AEGP_DynStreamFlag_HIDDEN,true,!after[p]));
    };
    setVisible(MasterButton);
    for (int i=TrackGroup;i<Count;++i) setVisible(Param(i));
}
}
