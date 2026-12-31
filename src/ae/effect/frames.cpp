#include "effect/cache.h"
#include "model/mask.h"
#include "shared/media.h"
#include "AE_EffectPixelFormat.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <thread>

namespace sae::ae::effect {
namespace {
std::thread::id uiThread;
AEGP_PluginID observer=0;

// Keep all project suite calls on the UI thread, including after undo and relinks.
A_Err afterOpen(AEGP_GlobalRefcon,AEGP_IdleRefcon context,A_long*) {
    auto* basic=reinterpret_cast<SPBasicSuite*>(context);
    try {
        if (!modalDialogOpen(basic)) refreshMedia(basic,observer);
    } catch (...) {} // The next idle can retry after project changes finish.
    return A_Err_NONE;
}

struct Checkout {
    PF_InData& in;
    PF_ParamDef def{};
    Checkout(PF_InData& input,int param,double t) : in(input) {
        SAE_CHECK(PF_CHECKOUT_PARAM(&in,param,A_long(std::llround(t*in.time_scale)),
                                    in.time_step,in.time_scale,&def));
    }
    ~Checkout() { PF_CHECKIN_PARAM(&in,&def); }
};
class Values final : public Reader {
    PF_InData& in;
    Suite<PF_ParamUtilsSuite3> ui;
    const bool view;
    bool linked=false;
    int index(Param p) const {
        if (!view) return p;
        if (!viewIndex(p)) throw std::runtime_error(tr("请检查分层关联","Check layer links"));
        return viewIndex(p);
    }
    struct Channels {
        double time=INFINITY;
        std::array<double,3> values{};
    };
    std::array<Channels,LinkSummary-LinkSwitches+1> controls;
    const auto& group(Param p,double t) {
        auto& entry=controls[p-LinkSwitches];
        if (entry.time!=t) {
            auto v=world(p,t);
            entry={t,{v.x,v.y,v.z}};
        }
        return entry.values;
    }
    Channels zero;
    const std::array<double,3>& summary(double t) {
        auto& now=group(LinkSummary,current());
        auto flags=unsigned(std::round(now[0]));
        if (!(flags&linkReady)) throw std::runtime_error(tr("请检查分层关联","Check layer links"));
        if (t!=0 || !(flags&linkOriginChanged)) return now;
        if (zero.time!=0) {
            auto v=world(LinkSummary,0);
            zero={0,{v.x,v.y,v.z}};
        }
        return zero.values;
    }
    bool drivers=false;
    std::optional<double> firstKey;
    std::map<Param,std::vector<double>> keys;
    std::array<bool,std::size(keyStreams)> loaded{};
    void readKeys(size_t i) {
        if (!firstKey) firstKey=value(LinkFirstKey,current());
        if (*firstKey>=keyEnd) return;
        // AE tracks the full span of checkouts, including negative pre-roll.
        double t=std::max(*firstKey-std::max(frameDuration(),.001),double(INT32_MIN)/in.time_scale);
        for (;;) {
            auto key=world(keyStreams[i],t);
            key.x=std::round(key.x*in.time_scale)/in.time_scale;
            if (key.x>=keyEnd) break;
            if (!(key.x>t)) throw std::runtime_error(tr("请检查分层关联","Check layer links"));
            auto& ids=keyChannels[i];
            unsigned masks[]{unsigned(std::round(key.y)),unsigned(std::round(key.z))};
            for (size_t j=0;j<ids.size();++j)
                if (masks[j/keyBits]&(1u<<(j%keyBits))) keys[ids[j]].push_back(key.x);
            t=key.x;
        }
    }
    std::vector<double> linkedTimes(Param p) {
        for (size_t i=0;i<std::size(keyStreams);++i) {
            auto& ids=keyChannels[i];
            if (loaded[i] || std::find(ids.begin(),ids.end(),p)==ids.end()) continue;
            loaded[i]=true;
            readKeys(i);
            break;
        }
        auto it=keys.find(p);
        return it!=keys.end()?it->second:std::vector<double>{};
    }
public:
    explicit Values(PF_InData& input,bool compact=false)
        : in(input),ui(in.pica_basicP,kPFParamUtilsSuite,kPFParamUtilsSuiteVersion3),view(compact) {}
    int paramIndex(Param p) const { return index(p); }
    Vector3 world(Param p,double time) override {
        Checkout item(in,index(p),time);
        auto& v=item.def.u.point3d_d;
        return Vector3{v.x_value,v.y_value,v.z_value}.fullResolution(
            double(in.downsample_x.num)/in.downsample_x.den,double(in.downsample_y.num)/in.downsample_y.den);
    }
    CubicPath mask(Param p,double t) override {
        auto id=PF_PathID(value(p,t));
        Suite<PF_PathQuerySuite1> query(in.pica_basicP,kPFPathQuerySuite,kPFPathQuerySuiteVersion1);
        Suite<PF_PathDataSuite1> data(in.pica_basicP,kPFPathDataSuite,kPFPathDataSuiteVersion1);
        PF_PathOutlinePtr outline=nullptr;
        SAE_CHECK(query->PF_CheckoutPath(in.effect_ref,id,A_long(std::llround(t*in.time_scale)),
                                         in.time_step,in.time_scale,&outline));
        if (!outline) return {};
        struct Checkin {
            const PF_PathQuerySuite1* api;
            PF_ProgPtr effect;
            PF_PathID id;
            PF_PathOutlinePtr path;
            ~Checkin(){ api->PF_CheckinPath(effect,id,false,path); }
        } release{query.operator->(),in.effect_ref,id,outline};
        PF_Boolean open=false;
        A_long count=0;
        SAE_CHECK(data->PF_PathIsOpen(in.effect_ref,outline,&open));
        SAE_CHECK(data->PF_PathNumSegments(in.effect_ref,outline,&count));
        return maskCubics(count,!open,in.width,in.height,[&](int i){
            PF_PathVertex vertex{};
            SAE_CHECK(data->PF_PathVertexInfo(in.effect_ref,outline,i,&vertex));
            // PF supplies absolute control points, AEGP supplies relative tangents.
            vertex.tan_in_x-=vertex.x; vertex.tan_in_y-=vertex.y;
            vertex.tan_out_x-=vertex.x; vertex.tan_out_y-=vertex.y;
            return vertex;
        });
    }
    uint64_t stateFor(const std::vector<int>& indices,MotionSource motion={}) {
        std::vector<PF_State> states;
        states.reserve(indices.size());
        for (int idx:indices) {
            PF_State current{};
            SAE_CHECK(ui->PF_GetCurrentState(in.effect_ref,idx,nullptr,nullptr,&current));
            states.push_back(current);
        }
        return stateSerial(states,[&](const PF_State& previous,const PF_State& current) {
            A_Boolean same=false;
            SAE_CHECK(ui->PF_AreStatesIdentical(in.effect_ref,&previous,&current,&same));
            return same!=0;
        },motion);
    }
    uint64_t motionState() {
        std::vector<int> indices{index(WorldCenter),index(WorldX),index(WorldY)};
        if (linked) {
            for (auto p:{LinkPose,LinkForces,LinkMotion,LinkSwitches}) indices.push_back(index(p));
        } else {
            for (auto p:motionParams) indices.push_back(index(p));
        }
        // An interior transform key can change the entire simulation while
        // AE reports identical all-time states for the toWorld expressions.
        Suite<AEGP_RenderSuite5> render(in.pica_basicP,kAEGPRenderSuite,kAEGPRenderSuiteVersion5);
        MotionSource motion{effectLayerId(in)};
        SAE_CHECK(render->AEGP_GetCurrentTimestamp(&motion.stamp));
        return stateFor(indices,motion);
    }
    uint64_t controlState(const Binding& b) {
        if (!b.pathDrivers.empty()) return stateFor({PF_ParamIndex_CHECK_ALL_EXCEPT_LAYER_PARAMS});
        std::vector<int> indices{index(WorldCenter),index(WorldX),index(WorldY)};
        if (linked) {
            for (auto p:{LinkPose,LinkForces,LinkSwitches}) indices.push_back(index(p));
        } else {
            for (auto p:{X,Y,Scale,Rotation,Align}) indices.push_back(index(p));
        }
        for (auto& d:b.ikDrivers) if (size_t(d.slot)<driverSlots) indices.push_back(index(ikPosParam(d.slot)));
        for (auto& d:b.boneDrivers) if (size_t(d.slot)<boneDriverSlots) {
            indices.push_back(index(bonePosParam(d.slot)));
            indices.push_back(index(boneXParam(d.slot)));
            indices.push_back(index(boneYParam(d.slot)));
        }
        return stateFor(indices);
    }
    double current() const override { return double(in.current_time)/in.time_scale; }
    double frameDuration() const override { return std::abs(double(in.time_step)/in.time_scale); }
    int layerHeight() const override { return in.height; }
    // With only scale and speed overridden, the master summary describes
    // every scalar input (including the origin). Keyed curves take the normal path.
    bool simpleInputs(std::array<double,2>& inputs) {
        if (!linked || drivers || preview) return false;
        auto& v=summary(current());
        if (std::round(v[0])!=linkReady) return false;
        inputs={v[1],v[2]};
        return true;
    }
    std::optional<BonePreview> preview;
    std::shared_ptr<const Binding> binding() {
        Checkout data(in,Data,current());
        Handles h(in.pica_basicP,kPFHandleSuite,kPFHandleSuiteVersion1);
        auto b=cachedBinding(in.pica_basicP,readHandle(h,data.def.u.arb_d.value));
        linked=b->owner!=0;
        if (!linked && !b->parts.empty() && !ownsParts(*b,in)) {
            // Never mutate the decoded binding shared with the original layer.
            auto copy=std::make_shared<Binding>(*b);
            copy->parts.clear();
            copy->splitMaster=0;
            b=std::move(copy);
        }
        drivers=b->hasDrivers();
        double frame=double(in.time_step)/in.time_scale;
        double open=in.shutter_angle?frame*in.shutter_phase/65536.:0;
        preview=BonePreview::current(*b,current(),open,open+frame*in.shutter_angle/65536.);
        if (preview && !linked && preview->layer!=effectLayerId(in)) preview.reset();
        return b;
    }
    double value(Param p,double t) override {
        if (linked && linkFields[p].output) {
            auto field=linkFields[p];
            if (t==current() || t==0) {
                auto& sample=summary(t);
                auto flags=unsigned(std::round(sample[0]));
                if (p==Scale) return sample[1];
                if (p==Rate) return sample[2];
                if (!(flags&linkBit(field.output))) return parameters[p-1].value;
            }
            auto v=group(field.output,t)[field.axis];
            if (field.output!=LinkSwitches) return v;
            return parameters[p-1].lo+((unsigned(std::round(v))>>field.shift)&3u);
        }
        Checkout item(in,index(p),t);
        auto& v=item.def.u;
        switch (parameters[int(p)-1].kind) {
        case Kind::mask: return v.path_d.path_id;
        case Kind::number: return v.fs_d.value;
        case Kind::angle: return v.ad.value/65536.;
        case Kind::action: return v.sd.value;
        case Kind::check: return v.bd.value;
        case Kind::popup: return v.pd.value;
        default: throw std::logic_error(tr("无效的数值参数","Invalid numeric parameter"));
        }
    }
    std::vector<double> times(Param p) override {
        if (linked) {
            auto bits=unsigned(std::round(summary(current())[0]));
            if (!drivers && !(bits&linkKeysBit)) return {};
            return linkedTimes(p);
        }
        std::vector<double> result;
        PF_KeyIndex count=0;
        SAE_CHECK(ui->PF_GetKeyframeCount(in.effect_ref,p,&count));
        for (PF_KeyIndex i=0;i<count;++i) {
            A_long tick;
            A_u_long scale;
            SAE_CHECK(ui->PF_KeyIndexToTime(in.effect_ref,p,i,&tick,&scale));
            result.push_back(double(tick)/scale);
        }
        return result;
    }
};

PF_LRect intersect(PF_LRect a,PF_LRect b) {
    PF_LRect r{std::max(a.left,b.left),std::max(a.top,b.top),std::min(a.right,b.right),std::min(a.bottom,b.bottom)};
    return r.left<r.right && r.top<r.bottom?r:PF_LRect{};
}
PF_LRect rect(Bounds b) {
    if (!b.valid()) return {};
    auto edge=[](float f){return A_long(std::clamp(f,-1000000.f,1000000.f));};
    return {edge(std::floor(b.left)),edge(std::floor(b.top)),edge(std::ceil(b.right)),edge(std::ceil(b.bottom))};
}

Timeline playbackTimeline(Values& reader,const Binding& b,const Rig& rig,bool hostState=true) {
    auto playback=reader.playback(b);
    // Each drag position is transient. Both guides and pixels must evaluate the
    // same current pose without replaying all prior controller expressions.
    if (reader.preview) playback.physics=false;
    uint64_t controlRev=0;
    bool hasWorldDrivers=!b.ikDrivers.empty() || !b.boneDrivers.empty();
    bool hasPathDrivers=!b.pathDrivers.empty();
    bool usePhysics=playback.physics && !rig.physics.empty();
    if (usePhysics) reader.enableMotion(playback,b.reference,0);
    // PF_GetCurrentState hashes layer-referencing expressions over all time; calling it
    // from PF_Cmd_EVENT (overlay draw during a gizmo drag) crashes AE in BEE.dll.
    if (hostState && usePhysics) {
        if (playback.motion) playback.motionRevision=reader.motionState();
        if (hasWorldDrivers || hasPathDrivers) controlRev=reader.controlState(b);
    }
    if (hasPathDrivers) playback.controlRevision=controlRev;
    if (hasWorldDrivers)
        reader.enableControls(playback,b,b.reference,controlRev,reader.preview?&reader.preview->change:nullptr);
    return Timeline(rig,std::move(playback));
}

// AE asks each layer for the same bounds several times per frame. Keep
// the last projection per band, holding neither host handles nor assets.
struct Projection {
    std::weak_ptr<const Binding> binding;
    std::weak_ptr<const Source> source;
    std::weak_ptr<Geometry> geometry;
    std::array<double,8> input{};
    Options options;
    Bounds coverage;
    std::optional<AEGP_GUID> key;
    uint64_t revision=0;
};

int findSlotIndex(const Rig& rig,const std::string& name) {
    for (size_t i=0;i<rig.slots.size();++i)
        if (rig.slots[i].name==name) return int(i);
    return -1;
}

// Read all channels at the same layer time for SmartFX, picking and overlays.
// Coordinates use full-resolution source pixels even for half-resolution previews.
SaTexturePlacement readPlacement(Values& reader,int channel,int slot,int width,int height) {
    double t=reader.current();
    int mode=int(std::round(reader.value(textureModeParam(channel),t)));
    auto get=[&](Param first){return float(reader.value(textureParam(channel,first),t));};
    return {slot,mode,width,height,get(TextureX0),get(TextureY0),
        get(TextureScaleX0)/100,get(TextureScaleY0)/100,get(TextureRotation0),
        get(TextureAnchorX0)/100,get(TextureAnchorY0)/100};
}

void collectReferenceRegion(PF_InData& in,Frame& f,const Binding& b,float sx,float sy) {
    f.managed=true;
    f.generation=b.generation;
    f.source=boundSource(b);
    auto color=workingSpace();
    f.options={Filter::linear,Alpha::automatic,1};
    float refW=b.reference.valid() && b.reference.width()>0?b.reference.width():0.f;
    float refH=b.reference.valid() && b.reference.height()>0?b.reference.height():0.f;
    f.revision=(f.source->asset().revision^b.generation)*1099511628211ull;
    for (unsigned char c:b.refRegion) f.revision=(f.revision^c)*1099511628211ull;
    f.revision=(f.revision^uint64_t(std::llround(refW*16.f))*1315423911ull^
                uint64_t(std::llround(refH*16.f))*2654435761ull)*1099511628211ull;
    prepareTextures(in.pica_basicP,f,*color);
    const auto& asset=f.textures();
    auto it=std::find_if(asset.regions.begin(),asset.regions.end(),[&](auto& reg){return reg.name==b.refRegion;});
    if (it==asset.regions.end()) return;
    const auto& r=*it;
    if (r.page<0 || size_t(r.page)>=asset.textures.size() || !asset.textures[r.page].available()) return;
    const auto& tex=asset.textures[r.page];
    int origW=r.originalWidth>0?r.originalWidth:r.width;
    int origH=r.originalHeight>0?r.originalHeight:r.height;
    if (origW<=0 || origH<=0 || r.width<=0 || r.height<=0 || tex.width<=0 || tex.height<=0) return;
    if (refW<=0.f) refW=float(origW);
    if (refH<=0.f) refH=float(origH);
    float cx=in.width*.5f*sx, cy=in.height*.5f*sy;
    float x0=cx-refW*.5f*sx, y0=cy-refH*.5f*sy;
    float scaleX=refW/origW*sx, scaleY=refH/origH*sy;
    float left=x0+r.offsetX*scaleX, right=x0+(r.offsetX+r.width)*scaleX;
    float top=y0+(origH-r.offsetY-r.height)*scaleY, bottom=y0+(origH-r.offsetY)*scaleY;
    bool rot=r.degrees==90 || r.degrees==270;
    int pw=rot?r.height:r.width, ph=rot?r.width:r.height;
    float u=float(r.x)/tex.width, v=float(r.y)/tex.height;
    float u2=float(r.x+pw)/tex.width, v2=float(r.y+ph)/tex.height;
    float uUL,vUL,uUR,vUR,uBR,vBR,uBL,vBL;
    switch (r.degrees) {
    case 90:  uUL=u;  vUL=v2; uUR=u;  vUR=v;  uBR=u2; vBR=v;  uBL=u2; vBL=v2; break;
    case 180: uUL=u2; vUL=v2; uUR=u;  vUR=v2; uBR=u;  vBR=v;  uBL=u2; vBL=v;  break;
    case 270: uUL=u2; vUL=v;  uUR=u2; vUR=v2; uBR=u;  vBR=v2; uBL=u;  vBL=v;  break;
    default:  uUL=u;  vUL=v;  uUR=u2; vUR=v;  uBR=u2; vBR=v2; uBL=u;  vBL=v2; break;
    }
    SaVertex verts[4]={
        {left,top,uUL,vUL},
        {right,top,uUR,vUR},
        {right,bottom,uBR,vBR},
        {left,bottom,uBL,vBL}
    };
    uint32_t idx[6]={0,1,2,2,3,0};
    SaDraw d{};
    d.start=0; d.count=6; d.page=r.page; d.slot=0; d.order=0; d.blend=SA_NORMAL;
    d.light={1,1,1,1};
    d.patch={r.x,r.y,pw,ph,r.mip,tex.width,tex.height};
    d.region=int32_t(it-asset.regions.begin());
    d.uv_map={1,0,0,0,1,0,origW,origH};
    int32_t slotOrder=0;
    SaFrame sf{};
    sf.vertices=verts; sf.vertex_count=4;
    sf.indices=idx; sf.index_count=6;
    sf.draws=&d; sf.draw_count=1;
    sf.order=&slotOrder; sf.slot_count=1;
    f.geometry=std::make_shared<Geometry>(sf,Transform{});
    f.coverage={left,top,right,bottom};
    f.bounds=rect(f.coverage);
}

void collect(PF_InData& in,Frame& f,bool view,PF_PreRenderExtra* extra=nullptr) {
    float sx=float(in.downsample_x.num)/in.downsample_x.den;
    float sy=float(in.downsample_y.num)/in.downsample_y.den;
    PF_LRect layer{0,0,A_long(std::ceil(in.width*sx)),A_long(std::ceil(in.height*sy))};
    try {
        Values reader(in,view);
        auto binding=reader.binding();
        auto& b=*binding;
        if (b.file.empty()) return;
        if (!b.refRegion.empty()) {
            collectReferenceRegion(in,f,b,sx,sy);
            return;
        }
        if (view && !b.owner) throw std::runtime_error(tr("请检查分层关联","Check layer links"));
        f.managed=true;
        f.generation=b.generation;
        f.source=frameSource(b,reader.current());
        auto& rig=f.source->rig();
        auto color=workingSpace();
        double time=reader.current();
        Projection* last=nullptr;
        bool reuseOptions=false;
        std::array<double,2> controls;
        std::array<double,8> inputs{};
        if (b.textureReplaces.empty() && rig.physics.empty() && !color->revision() && reader.simpleInputs(controls)) {
            static thread_local std::array<Projection,128> projections;
            last=&projections[b.output%projections.size()];
            inputs={time,reader.frameDuration(),double(in.width),double(in.height),sx,sy,controls[0],controls[1]};
            // A ready, unkeyed summary has default raster options. The slot
            // indices are stable across times for this exact binding and rig.
            reuseOptions=last->binding.lock()==binding && last->source.lock()==f.source;
            if (reuseOptions && last->input==inputs) f.geometry=last->geometry.lock();
            if (f.geometry) {
                f.options=last->options;
                f.coverage=last->coverage;
                f.bounds=rect(f.coverage);
                f.cacheKey=last->key;
                f.revision=last->revision;
                return;
            }
        }
        auto timeline=playbackTimeline(reader,b,rig);
        f.revision=(f.source->asset().revision^b.generation)*1099511628211ull^timeline.revision();
        if (reader.preview) f.revision^=reader.preview->revision;
        // A free replacement can extend beyond a completely clipped original.
        // Obtain source dimensions before sampling geometry, including those slots.
        if (extra) {
            for (const auto& d:b.textureReplaces) {
                if (size_t(d.slot)>=textureReplaceSlots) continue;
                int slotIdx=findSlotIndex(rig,d.slotName);
                if (slotIdx<0) continue;
                auto req=extra->input->output_request;
                req.rect={0,0,30000,30000};
                req.field=PF_Field_FRAME;
                req.channel_mask=PF_ChannelMask_ARGB;
                req.preserve_rgb_of_zero_alpha=false;
                PF_CheckoutResult res{};
                int paramIdx=reader.paramIndex(textureLayerParam(d.slot));
                int checkoutId=paramIdx;
                checkCheckout(extra->cb->checkout_layer(in.effect_ref,paramIdx,
                    checkoutId,&req,in.current_time,in.time_step,in.time_scale,&res));
                if (res.ref_width>0 && res.ref_height>0) {
                    bool empty=res.result_rect.left>=res.result_rect.right || res.result_rect.top>=res.result_rect.bottom;
                    f.checkedOut.push_back({slotIdx,checkoutId,float(res.ref_width)*sx,float(res.ref_height)*sy,empty});
                    f.placements.push_back(readPlacement(reader,d.slot,slotIdx,res.ref_width,res.ref_height));
                }
            }
        }
        f.options=reuseOptions?last->options:reader.options(time,b,rig);
        prepareTextures(in.pica_basicP,f,*color);
        bool expand=reader.value(Expand,time)!=0;
        auto matrix=reader.placement(time,in.width,in.height,timeline).matrix(b.reference).raster(sx,sy);
        f.transient=bool(reader.preview);
        f.geometry=sampleGeometry(in.pica_basicP,f,timeline,time,matrix);
        // AE's current transform can be unchanged after a motion edit.
        // Identify the simulated pose in the host's frame cache as well.
        if (timeline.settings().motion && f.cacheKey && extra && extra->cb->GuidMixInPtr)
            SAE_CHECK(extra->cb->GuidMixInPtr(in.effect_ref,sizeof(*f.cacheKey),&*f.cacheKey));
        // Split layers need the same placement for geometry, but only the
        // layer drawing the slot needs to request its pixels.
        if (!f.checkedOut.empty()) {
            Slice slice(f.geometry->pose,f.options);
            const auto& draws=f.geometry->pose.draws;
            auto unused=[&](const LayerCheckout& layer) {
                return std::none_of(draws.begin(),draws.end(),[&](const auto& d) {
                    return d.paint.slot==layer.slot && slice.includes(d.paint.order);
                });
            };
            f.checkedOut.erase(std::remove_if(f.checkedOut.begin(),f.checkedOut.end(),unused),f.checkedOut.end());
            if (!f.checkedOut.empty()) f.cacheKey.reset();
        }
        // Don't copy single-use drag images into the CPU or GPU frame cache.
        if (reader.preview) f.cacheKey.reset();
        f.bounds=rect(f.coverage);
        if (!expand) f.bounds=intersect(f.bounds,layer);
        if (last && expand && !f.converted)
            *last={binding,f.source->weak_from_this(),f.geometry,inputs,f.options,f.coverage,f.cacheKey,f.revision};
    } catch (const HostError&) { throw; }
    catch (const std::bad_alloc&) { throw; }
    catch (const std::exception&) {
        // A failed sample contributes no pixels, including on render nodes.
        f.geometry.reset();
        f.bounds={};
    }
}

// Read live PF_Param_LAYER IDs from AEGP streams so comp-viewer guides and
// hit-testing reflect ECW edits and deleted layers without rewriting Data.
std::optional<Binding> liveTextureBinding(PF_InData& in,const Binding& b,Values& reader,const Rig& rig,
                                          std::vector<SaTexturePlacement>& placements) {
    if (!observer || b.textureReplaces.empty()) return {};
    Suite<AEGP_PFInterfaceSuite1> pf(in.pica_basicP,kAEGPPFInterfaceSuite,kAEGPPFInterfaceSuiteVersion1,true);
    Suite<AEGP_EffectSuite4> effects(in.pica_basicP,kAEGPEffectSuite,kAEGPEffectSuiteVersion4,true);
    Suite<AEGP_StreamSuite5> streams(in.pica_basicP,kAEGPStreamSuite,kAEGPStreamSuiteVersion5,true);
    Suite<AEGP_LayerSuite8> layers(in.pica_basicP,kAEGPLayerSuite,kAEGPLayerSuiteVersion8,true);
    if (!pf || !effects || !streams || !layers) return {};
    AEGP_EffectRefH fx=nullptr;
    if (pf->AEGP_GetNewEffectForEffect(observer,in.effect_ref,&fx) || !fx) return {};
    struct EffectGuard { const AEGP_EffectSuite4* api; AEGP_EffectRefH ref; ~EffectGuard(){ api->AEGP_DisposeEffect(ref); } } eg{effects.operator->(),fx};
    AEGP_LayerH self=nullptr;
    AEGP_CompH comp=nullptr;
    if (!pf->AEGP_GetEffectLayer(in.effect_ref,&self) && self)
        layers->AEGP_GetLayerParentComp(self,&comp);
    Suite<AEGP_ItemSuite9> items(in.pica_basicP,kAEGPItemSuite,kAEGPItemSuiteVersion9);
    std::optional<Binding> copy;
    A_Time t{in.current_time,in.time_scale};
    for (size_t i=0;i<b.textureReplaces.size();++i) {
        const auto& d=b.textureReplaces[i];
        if (size_t(d.slot)>=textureReplaceSlots) continue;
        AEGP_StreamRefH stream=nullptr;
        if (streams->AEGP_GetNewEffectStreamByIndex(observer,fx,textureLayerParam(d.slot),&stream) || !stream) continue;
        struct StreamGuard { const AEGP_StreamSuite5* api; AEGP_StreamRefH ref; ~StreamGuard(){ api->AEGP_DisposeStream(ref); } } sg{streams.operator->(),stream};
        AEGP_StreamValue2 val{};
        if (streams->AEGP_GetNewStreamValue(observer,stream,AEGP_LTimeMode_LayerTime,&t,false,&val)) continue;
        int lid=int(val.val.layer_id);
        streams->AEGP_DisposeStreamValue(&val);
        if (lid && comp) {
            AEGP_LayerH target=nullptr;
            if (layers->AEGP_GetLayerFromLayerID(comp,lid,&target) || !target) lid=0;
            else {
                int slot=findSlotIndex(rig,d.slotName);
                A_long width=in.width,height=in.height;
                AEGP_ItemH src=nullptr;
                if (!layers->AEGP_GetLayerSourceItem(target,&src) && src)
                    SAE_CHECK(items->AEGP_GetItemDimensions(src,&width,&height));
                if (slot>=0 && width>0 && height>0)
                    placements.push_back(readPlacement(reader,d.slot,slot,width,height));
            }
        }
        if (lid!=d.layer) {
            if (!copy) copy=b;
            copy->textureReplaces[i].layer=lid;
        }
    }
    return copy;
}
}

template<class Result,class Use>
static void sampleView(PF_InData& in,ViewCache<Result>& cache,SaSampleMode mode,Use use,
                       unsigned flags=0,const std::vector<std::string>& slots={},const std::string& previewSlot={}) {
    Values reader(in);
    auto binding=reader.binding();
    auto& b=*binding;
    if (b.file.empty() || b.owner) { cache={};return; }
    // AE may redraw overlays between clearing a binding and publishing its new
    // footage. Skip overlays until the source is available.
    auto media=resolveMedia(b);
    if (!media || media->file.empty()) { cache={};return; }
    std::shared_ptr<Source> source;
    try { source=openSource(media->file,b.generation,media->links); }
    catch (const std::runtime_error&) { cache={};return; }
    // The project stamp tracks edits, including changes to a controller's parent.
    Suite<AEGP_RenderSuite5> render(in.pica_basicP,kAEGPRenderSuite,kAEGPRenderSuiteVersion5);
    AEGP_TimeStamp stamp{};
    std::optional<ViewKey> key;
    if (!render->AEGP_GetCurrentTimestamp(&stamp))
        key=ViewKey{stamp,in.current_time,in.time_step,in.time_scale,in.width,in.height,source,
                    reader.preview?reader.preview->revision:0,flags,slots,previewSlot};
    cache.update(std::move(key),[&] {
        std::vector<SaTexturePlacement> placements;
        auto live=liveTextureBinding(in,b,reader,source->rig(),placements);
        const auto& viewB=live?*live:b;
        auto timeline=playbackTimeline(reader,viewB,source->rig(),false);
        auto t=reader.current();
        auto matrix=reader.placement(t,in.width,in.height,timeline).matrix(viewB.reference);
        auto player=source->checkout(&timeline);
        return use(reader,viewB,*source,player.sample(timeline,t,mode,previewSlot,placements),matrix);
    });
}

void slotProbe(PF_InData& in,ViewCache<SlotProbe>& cache) {
    sampleView(in,cache,SA_DRAW,[](Values& reader,const Binding& b,const Source& source,
                                    const SaFrame& pose,const Transform& matrix) {
        auto filter=reader.options(reader.current(),b,source.rig()).filter;
        std::vector<int> replaced;
        for (const auto& d:b.textureReplaces) {
            if (!d.layer) continue;
            int idx=findSlotIndex(source.rig(),d.slotName);
            if (idx>=0) replaced.push_back(idx);
        }
        return SlotProbe{source.shared_from_this(),Pose(pose,matrix),filter,std::move(replaced)};
    });
}

void poseGuides(PF_InData& in,ViewCache<Guides>& cache,unsigned flags,const std::vector<std::string>& slots,const std::string& hoverSlot) {
    auto mode=!slots.empty() || !hoverSlot.empty()?SA_MESH_GUIDES:flags&(Clips|Paths)?SA_GUIDES:SA_POSE;
    sampleView(in,cache,mode,[&](Values&,const Binding& b,const Source& source,
                                  const SaFrame& pose,const Transform& matrix) {
        return buildGuides(source.rig(),b,pose,matrix,flags,slots,hoverSlot);
    },flags,slots,hoverSlot);
}

void observeProject(SPBasicSuite* basic) {
    uiThread=std::this_thread::get_id();
    Suite<AEGP_UtilitySuite6> util(basic,kAEGPUtilitySuite,kAEGPUtilitySuiteVersion6);
    Suite<AEGP_RegisterSuite5> reg(basic,kAEGPRegisterSuite,kAEGPRegisterSuiteVersion5);
    SAE_CHECK(util->AEGP_RegisterWithAEGP(nullptr,"SpineAE",&observer));
    SAE_CHECK(reg->AEGP_RegisterIdleHook(observer,afterOpen,reinterpret_cast<AEGP_IdleRefcon>(basic)));
}

void readProjectMedia(SPBasicSuite* basic) {
    // aerender may begin rendering before the first idle callback.
    if (std::this_thread::get_id()!=uiThread) return;
    try { refreshMedia(basic,observer,MediaScan::sequence); } catch (...) {}
}

void preRender(PF_InData& in,PF_PreRenderExtra& extra,bool view) {
#ifdef SAE_GPU_ENABLED
    extra.output->flags|=PF_RenderOutputFlag_GPU_RENDER_POSSIBLE;
#endif
    auto f=std::make_unique<Frame>();
    collect(in,*f,view,&extra);
    if (f->managed) {
        // Track the source composition as an AE dependency without fetching pixels.
        auto request=extra.input->output_request;
        request.rect={0,0,1,1};
        PF_CheckoutResult result{};
        checkCheckout(extra.cb->checkout_layer(in.effect_ref,0,0,&request,in.current_time,in.time_step,in.time_scale,&result));
    }
    auto& out=*extra.output;
    f->result=intersect(f->bounds,extra.input->output_request.rect);
    out.result_rect=f->result;
    out.max_result_rect=f->bounds;
#ifdef SAE_GPU_ENABLED
    if (!f->geometry)
        out.flags&=~PF_RenderOutputFlag_GPU_RENDER_POSSIBLE;
#endif
    if (extra.cb->GuidMixInPtr) {
        uint64_t guid=f->revision;
        if (f->options.sliced()) {
            guid=(guid^uint64_t(f->options.band+1)*1099511628211ull^(f->options.extract?0x55aa55aaull:0ull))*1099511628211ull;
            for (int c:f->options.cuts) guid=(guid^uint64_t(c+1))*1099511628211ull;
            for (int x:f->options.fixed) guid=(guid^uint64_t(x+1)*1315423911ull)*1099511628211ull;
        }
        SAE_CHECK(extra.cb->GuidMixInPtr(in.effect_ref,sizeof(guid),&guid));
        if (!f->placements.empty())
            SAE_CHECK(extra.cb->GuidMixInPtr(in.effect_ref,f->placements.size()*sizeof(SaTexturePlacement),f->placements.data()));
    }
    out.delete_pre_render_data_func=[](void* ptr){ delete static_cast<Frame*>(ptr); };
    out.pre_render_data=f.release();
}
// SmartFX rejects input checkouts after checkout_output. Keep every successful
// checkout alive until the CPU draw or synchronous device submission finishes.
LayerInputs::~LayerInputs() {
    for (int id:ids) extra.cb->checkin_layer_pixels(ref,id);
}
void LayerInputs::read(const Frame& f,const PF_WorldSuite2* worlds,const PF_GPUDeviceSuite1* gpu) {
    ids.reserve(f.checkedOut.size());
    replacements.reserve(f.checkedOut.size());
    pages.reserve(f.checkedOut.size());
    for (const auto& lc:f.checkedOut) {
        replacements.push_back({lc.slot,int(pages.size()),std::max(1,int(std::ceil(lc.refWidth))),
                                std::max(1,int(std::ceil(lc.refHeight)))});
        auto& page=pages.emplace_back();
        page.pma=0;
        page.lockAlpha=true;
        page.windowed=true;
        page.refWidth=lc.refWidth;
        page.refHeight=lc.refHeight;
        if (lc.empty) continue;
        PF_EffectWorld* world=nullptr;
        checkCheckout(extra.cb->checkout_layer_pixels(ref,lc.checkoutId,&world));
        if (!world) continue;
        ids.push_back(lc.checkoutId);
        if (world->width<=0 || world->height<=0) continue;
        PF_PixelFormat format{};
        if (gpu) {
            checkCheckout(worlds->PF_GetPixelFormat(world,&format));
            if (format!=PF_PixelFormat_GPU_BGRA128)
                throw std::runtime_error(tr("GPU 替换图层像素格式不支持","Unsupported GPU replacement layer pixel format"));
            void* data=nullptr;
            checkCheckout(gpu->GetGPUWorldData(ref,world,&data));
            if (!data) throw CheckoutError{PF_Err_BAD_CALLBACK_PARAM};
            page.rgba=static_cast<const unsigned char*>(data);
            page.format=SA_PIXEL_AE_BGRA32F;
        } else {
            if (!world->data) continue;
            page.rgba=reinterpret_cast<const unsigned char*>(world->data);
            int bits=extra.input->bitdepth;
            page.format=bits==32?SA_PIXEL_AE_ARGB32F:bits==16?SA_PIXEL_AE_ARGB16:SA_PIXEL_AE_ARGB8;
            if (worlds && !worlds->PF_GetPixelFormat(world,&format)) {
                if (format==PF_PixelFormat_ARGB128) page.format=SA_PIXEL_AE_ARGB32F;
                else if (format==PF_PixelFormat_ARGB64) page.format=SA_PIXEL_AE_ARGB16;
                else if (format==PF_PixelFormat_ARGB32) page.format=SA_PIXEL_AE_ARGB8;
            }
        }
        page.width=world->width;
        page.height=world->height;
        page.rowBytes=world->rowbytes;
        page.originX=world->origin_x;
        page.originY=world->origin_y;
    }
}
PF_EffectWorld* LayerInputs::output() const {
    PF_EffectWorld* world=nullptr;
    checkCheckout(extra.cb->checkout_output(ref,&world));
    return world;
}

void smartRender(PF_InData& in,PF_SmartRenderExtra& extra) {
    auto& f=*static_cast<Frame*>(extra.input->pre_render_data);
    int bits=extra.input->bitdepth;
    auto format=bits==32?Format::argb32f:bits==16?Format::argb16:Format::argb8;
    LayerInputs layers(in.effect_ref,extra);
    if (!f.checkedOut.empty()) {
        Suite<PF_WorldSuite2> worlds(in.pica_basicP,kPFWorldSuite,kPFWorldSuiteVersion2,true);
        layers.read(f,worlds.operator->());
    }
    auto* w=layers.output();
    if (!w || !w->width || !w->height) return;
    Surface out{w->data,w->width,w->height,w->rowbytes,format};
    if (layers.pages.empty()) drawCached(in.pica_basicP,f,out,w->origin_x,w->origin_y);
    else draw(f,out,w->origin_x,w->origin_y,layers.replacements,layers.pages);
}
void classic(PF_InData& in,PF_LayerDef& out,bool view) {
    Frame f;
    collect(in,f,view);
    auto format=PF_WORLD_IS_DEEP(&out)?Format::argb16:Format::argb8;
    drawCached(in.pica_basicP,f,{out.data,out.width,out.height,out.rowbytes,format},-in.output_origin_x,-in.output_origin_y);
}
}
