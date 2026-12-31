#include "effect/cache.h"
#include <AE_HashSuite.h>
#include <algorithm>
#include <atomic>
#include <list>
#include <mutex>
#include <unordered_set>
#include <cstring>
#include <cmath>

namespace sae::ae::effect {
uint64_t stateSerial(const std::vector<PF_State>& current,
                     const std::function<bool(const PF_State&,const PF_State&)>& matches,MotionSource motion) {
    struct History { std::vector<PF_State> states; MotionSource motion; uint64_t serial; };
    static thread_local std::list<History> histories;
    static std::atomic<uint64_t> serial{0};
    auto same=[&](const History& h) {
        if (h.states.size()!=current.size() || h.motion.layer!=motion.layer ||
            std::memcmp(&h.motion.stamp,&motion.stamp,sizeof(motion.stamp))) return false;
        for (size_t i=0;i<current.size();++i)
            if (!matches(h.states[i],current[i])) return false;
        return true;
    };
    auto it=std::find_if(histories.begin(),histories.end(),same);
    if (it!=histories.end()) histories.splice(histories.begin(),histories,it);
    else {
        histories.push_front({current,motion,++serial});
        if (histories.size()>64) histories.pop_back();
    }
    return histories.front().serial;
}
uint64_t stateSerial(const PF_State& current,const std::function<bool(const PF_State&)>& matches) {
    return stateSerial(std::vector<PF_State>{current},[&](const PF_State& previous,const PF_State&) {
        return matches(previous);
    });
}

namespace {
constexpr char classId[]="SpineAE.geometry.v6";
std::atomic<bool> available{false};
using Cache=Suite<AEGP_ComputeCacheSuite1>;
using Hash=Suite<AEGP_HashSuite1>;

struct Value {
    std::shared_ptr<const Binding> binding;
    size_t bindingBytes=0;
    std::shared_ptr<Geometry> geometry;
    std::shared_ptr<Asset> textures;
    std::vector<uint8_t> pixels;
};
struct Request {
    AEGP_GUID key;
    std::function<void(Value&)> compute;
    std::exception_ptr failure;
};

const AEGP_ComputeCacheCallbacks callbacks{
    [](void* opaque,AEGP_GUID* key)->A_Err {
        *key=static_cast<Request*>(opaque)->key;
        return A_Err_NONE;
    },
    [](void* opaque,void** out)->A_Err {
        auto& request=*static_cast<Request*>(opaque);
        try {
            auto result=std::make_unique<Value>();
            request.compute(*result);
            *out=result.release();
            return A_Err_NONE;
        } catch (...) {
            request.failure=std::current_exception();
            return A_Err_GENERIC;
        }
    },
    [](void* opaque) {
        auto& v=*static_cast<Value*>(opaque);
        return sizeof(Value)+v.bindingBytes+v.pixels.capacity()+(v.textures?v.textures->memory():0)+(v.geometry?v.geometry->bytes():0);
    },
    [](void* opaque) { delete static_cast<Value*>(opaque); }
};

// Check receipts back in before returning to AE. A pre-render can retain
// shared geometry, but never an AE world, receipt or a borrowed runtime view.
template<class Use>
bool checkout(SPBasicSuite* basic,Request& request,Use use) {
    Cache cache(basic,kAEGPComputeCacheSuite,kAEGPComputeCacheSuiteVersion1,true);
    if (!cache) return false;
    AEGP_CCCheckoutReceiptP receipt=nullptr;
    if (cache->AEGP_ComputeIfNeededAndCheckout(classId,&request,true,&receipt)) {
        if (request.failure) {
            try { std::rethrow_exception(request.failure); }
            catch (const std::bad_alloc&) { return false; } // retry without a cache allocation
        }
        return false;
    }
    struct Release {
        const Cache& cache;
        AEGP_CCCheckoutReceiptP receipt;
        ~Release() { cache->AEGP_CheckinComputeReceipt(receipt); }
    } release{cache,receipt};
    void* ptr=nullptr;
    if (cache->AEGP_GetReceiptComputeValue(receipt,&ptr) || !ptr) return false;
    use(*static_cast<const Value*>(ptr));
    return true;
}

std::optional<AEGP_GUID> keyFor(SPBasicSuite* basic,const Frame& f,const Timeline& timeline,
                                double t,const Transform& matrix) {
    if (!available || !basic || f.transient) return {};
    const auto& p=timeline.settings();
    // Physics carries absolute history. Otherwise key by resolved clocks,
    // so a held pose also reuses its projection across composition frames.
    bool physics=p.physics && !f.source->rig().physics.empty();
    bool mask=std::any_of(p.constraints.begin(),p.constraints.end(),[](auto& d){return bool(d.mask);});
    std::vector<double> state{double(physics),double(f.options.sliced()),p.frame,
                              matrix.a,matrix.b,matrix.c,matrix.d,matrix.x,matrix.y};
    if (physics) state.push_back(t);
    else {
        std::vector<SaKey> keys;
        double origin=t-timeline.settings().sequenceTime(t);
        timeline.resolve(t,t,keys);
        state.push_back(double(keys.size()));
        int track=-1;
        bool mixing=false;
        for (auto& k:keys) {
            // Overlapping clips depend on elapsed mix time as well as local clocks.
            if (track==k.track) mixing=true;
            track=k.track;
            state.insert(state.end(),{double(k.track),double(k.animation),double(k.loop),
                double(k.additive),std::round(double(k.local)*1e6),
                k.previous<0?-1.:std::round(double(k.previous)*1e6),
                std::round(double(k.weight)*1e6),std::round(double(k.mix)*1e6),
                std::round((k.start-origin)*1e6)});
        }
        state.push_back(mixing?std::round((t-origin)*1e6):0.);
    }
    Hash hash(basic,kAEGPHashSuite,kAEGPHashSuiteVersion1,true);
    if (!hash) return {};
    AEGP_GUID key{};
    auto& path=f.source->asset().path.native();
    uint64_t keyRev=(f.textures().revision^f.generation)*1099511628211ull^
                    (physics?timeline.revision():timeline.baseRevision());
    if (hash->AEGP_CreateHashFromPtr(path.size()*sizeof(fs::path::value_type),path.data(),&key) ||
        hash->AEGP_HashMixInPtr(sizeof(keyRev),&keyRev,&key) ||
        hash->AEGP_HashMixInPtr(state.size()*sizeof(double),state.data(),&key)) return {};
    if (!f.placements.empty() &&
        hash->AEGP_HashMixInPtr(f.placements.size()*sizeof(SaTexturePlacement),f.placements.data(),&key))
        return {};
    bool controls=!p.iks.empty() || !p.bones.empty();
    // Single outputs can use the host's all-time revision directly. Do not re-walk
    // a long simulation just to establish its identity before snapshot restore.
    bool serial=physics && !f.options.sliced() && (!p.motion || p.motionRevision) &&
                (!(controls || mask) || p.controlRevision);
    if (serial) {
        uint64_t versions[]{p.motionRevision,p.controlRevision};
        if (hash->AEGP_HashMixInPtr(sizeof(versions),versions,&key)) return {};
        if (!mask) return key;
    }
    bool history=physics && !serial && (controls || mask || p.motion);
    if (!history && !mask && physics) return key;
    std::vector<SaConstraintControl> constraints;
    std::vector<CubicPath> paths;
    std::vector<SaIkTarget> iks;
    std::vector<SaSlider> sliders;
    std::vector<SaBoneControl> bones;
    SaForces forces{};
    auto append=[&](AEGP_GUID& digest,double previous,double at) {
        if (physics && p.motion && at>previous) {
            auto delta=p.motion(timeline,previous,at);
            if (hash->AEGP_HashMixInPtr(sizeof(delta),&delta,&digest)) return false;
        }
        if (!physics) {
            for (auto* set:{&timeline.skinsAt(at),&timeline.hiddenAt(at)}) {
                auto size=set->size();
                if (hash->AEGP_HashMixInPtr(sizeof(size),&size,&digest) ||
                    (size && hash->AEGP_HashMixInPtr(size*sizeof(int32_t),set->data(),&digest))) return false;
            }
        }
        if (mask || (!physics && !p.constraints.empty())) {
            timeline.constraintsAt(at,constraints,paths);
            bool any=false;
            for (auto& c:constraints) {
                if (!c.takeover && c.mix==1.f && c.position==0.f && c.spacing==0.f && !c.count) continue;
                if (!any) {
                    uint32_t tag=0x434f4e53u;
                    if (hash->AEGP_HashMixInPtr(sizeof(tag),&tag,&digest)) return false;
                    any=true;
                }
                int fields[]{c.kind,c.index,c.count,c.closed,c.takeover};
                float values[]{c.mix,c.position,c.spacing};
                if (hash->AEGP_HashMixInPtr(sizeof(fields),fields,&digest) ||
                    hash->AEGP_HashMixInPtr(sizeof(values),values,&digest) ||
                    (c.count && hash->AEGP_HashMixInPtr(c.count*sizeof(float),c.vertices,&digest))) return false;
            }
        }
        if (controls || (!physics && !p.sliders.empty())) {
            timeline.controlsAt(at,iks,sliders,forces,bones);
            if (!sliders.empty()) {
                uint32_t header[]{0x534c4944u,uint32_t(sliders.size())};
                if (hash->AEGP_HashMixInPtr(sizeof(header),header,&digest) ||
                    hash->AEGP_HashMixInPtr(sliders.size()*sizeof(SaSlider),sliders.data(),&digest)) return false;
            }
            if (!iks.empty()) {
                uint32_t header[]{0x494b5330u,uint32_t(iks.size())};
                if (hash->AEGP_HashMixInPtr(sizeof(header),header,&digest) ||
                    hash->AEGP_HashMixInPtr(iks.size()*sizeof(SaIkTarget),iks.data(),&digest)) return false;
            }
            if (!bones.empty()) {
                uint32_t header[]{0x424f4e45u,uint32_t(bones.size())};
                if (hash->AEGP_HashMixInPtr(sizeof(header),header,&digest) ||
                    hash->AEGP_HashMixInPtr(bones.size()*sizeof(SaBoneControl),bones.data(),&digest)) return false;
            }
        }
        return true;
    };
    constexpr int hz=SA_PHYSICS_HZ;
    if (history && t>0) {
        // Cache prefix hashes, never AE handles or callbacks. Identical parent
        // and child inputs still produce the same key regardless of PF serial.
        struct Trace {
            uint64_t motion,control,revision;
            std::vector<AEGP_GUID> seconds;
            int tick=-1;
            AEGP_GUID latest{};
        };
        static thread_local std::list<Trace> traces;
        auto it=std::find_if(traces.begin(),traces.end(),[&](auto& trace){
            return trace.motion==p.motionRevision && trace.control==p.controlRevision && trace.revision==keyRev;
        });
        if (it!=traces.end()) traces.splice(traces.begin(),traces,it);
        else {
            traces.push_front({p.motionRevision,p.controlRevision,keyRev,{}});
            if (traces.size()>32) traces.pop_back();
        }
        auto& trace=traces.front();
        if ((p.motion && !p.motionRevision) || ((controls || mask) && !p.controlRevision)) {
            trace.seconds.clear();trace.tick=-1;
        }
        int ticks=int(std::floor(t*hz+1e-8));
        int checkpoint=std::min(ticks/hz,int(trace.seconds.size())-1);
        if (trace.tick>ticks || checkpoint*hz>trace.tick) {
            trace.tick=checkpoint<0?-1:checkpoint*hz;
            if (checkpoint>=0) trace.latest=trace.seconds[checkpoint];
        }
        // One checkpoint per second plus the most recent tick, including beyond 10 minutes.
        while (trace.tick<ticks) {
            int n=trace.tick+1;
            auto digest=trace.latest;
            if (!n && hash->AEGP_CreateHashFromPtr(sizeof(hz),&hz,&digest)) return {};
            if (!append(digest,double(std::max(0,n-1))/hz,double(n)/hz)) return {};
            if (n%hz==0 && n/hz==int(trace.seconds.size())) trace.seconds.push_back(digest);
            trace.latest=digest;trace.tick=n;
        }
        if (hash->AEGP_HashMixInPtr(sizeof(trace.latest),&trace.latest,&key)) return {};
    }
    double tick=std::floor(t*hz+1e-8);
    if (history && !mask && t>0 && t*hz-tick<=1e-8) return key;
    if (!append(key,history && t>0?tick/hz:t,t)) return {};
    return key;
}

// Hash each projected draw once on the shared pose. Changing a bone outside a
// layer must not evict that layer's pixels. Positions already use the raster
// grid, while UVs, tint, blend and the mip footprint remain full precision.
void fingerprint(SPBasicSuite* basic,Geometry& geometry) {
    Hash hash(basic,kAEGPHashSuite,kAEGPHashSuiteVersion1,true);
    if (!hash) return;
    std::vector<AEGP_GUID> draws;
    const auto& pose=geometry.pose;
    draws.reserve(pose.draws.size());
    for (auto& draw:pose.draws) {
        auto paint=draw.paint;
        paint.start=0; // The preceding attachments may have changed size.
        AEGP_GUID id{};
        if (hash->AEGP_CreateHashFromPtr(sizeof(paint),&paint,&id) ||
            (draw.count && hash->AEGP_HashMixInPtr(draw.count*sizeof(Triangle),pose.triangles.data()+draw.first,&id)))
            return;
        draws.push_back(id);
    }
    geometry.draws=std::move(draws);
}

std::optional<AEGP_GUID> imageKey(SPBasicSuite* basic,const Frame& f,const Geometry& geometry) {
    if (!basic || f.transient) return {};
    Hash hash(basic,kAEGPHashSuite,kAEGPHashSuiteVersion1,true);
    if (!hash) return {};
    const auto& o=f.options;
    const auto& pose=geometry.pose;
    if (geometry.draws.size()!=pose.draws.size()) return {};
    auto& asset=f.textures();
    auto& path=asset.path.native();
    uint64_t tag[]{0x53414542414e44ull,asset.revision,f.generation};
    AEGP_GUID key{};
    if (hash->AEGP_CreateHashFromPtr(sizeof(tag),tag,&key) ||
        (!path.empty() && hash->AEGP_HashMixInPtr(path.size()*sizeof(fs::path::value_type),path.data(),&key))) return {};
    if (o.sliced()) {
        const auto& b=f.coverage;
        Bounds area{std::floor(b.left),std::floor(b.top),std::ceil(b.right),std::ceil(b.bottom)};
        std::vector<AEGP_GUID> visible;
        Slice slice(pose,o);
        int back=0;
        for (size_t index=0;index<pose.draws.size();++index) {
            if (!f.coverage.valid()) break;
            auto& d=pose.draws[index];
            auto& r=d.bounds;
            if (!slice.includes(d.paint.order) || r.right<=area.left || r.bottom<=area.top ||
                r.left>=area.right || r.top>=area.bottom) continue;
            if (d.paint.order<slice.first) ++back;
            visible.push_back(geometry.draws[index]);
        }
        int counts[]{back,int(visible.size()),int(pose.groups.size())};
        if (hash->AEGP_HashMixInPtr(sizeof(counts),counts,&key) ||
            (!visible.empty() && hash->AEGP_HashMixInPtr(visible.size()*sizeof(AEGP_GUID),visible.data(),&key))) return {};
    } else {
        int counts[]{0,int(geometry.draws.size()),int(pose.groups.size())};
        if (hash->AEGP_HashMixInPtr(sizeof(counts),counts,&key) ||
            (!geometry.draws.empty() && hash->AEGP_HashMixInPtr(geometry.draws.size()*sizeof(AEGP_GUID),geometry.draws.data(),&key))) return {};
    }
    if (!pose.groups.empty() && hash->AEGP_HashMixInPtr(pose.groups.size()*sizeof(SaGroup),pose.groups.data(),&key)) return {};
    int state[]{int(o.alpha),int(o.filter),o.samples,int(o.band!=0)};
    if (hash->AEGP_HashMixInPtr(sizeof(state),state,&key)) return {};
    return key;
}
}

void registerCache(SPBasicSuite* basic,bool setup) {
    Cache cache(basic,kAEGPComputeCacheSuite,kAEGPComputeCacheSuiteVersion1,true);
    if (!cache) return;
    if (setup) available=cache->AEGP_ClassRegister(classId,&callbacks)==A_Err_NONE;
    else if (available.exchange(false)) cache->AEGP_ClassUnregister(classId);
}

// Multiple pre-renders of a split layer receive copies of the same arbitrary
// parameter. Key by its bytes, never by a borrowed handle or an AE layer ID.
std::shared_ptr<const Binding> cachedBinding(SPBasicSuite* basic,std::string_view bytes) {
    auto decode=[&]{return std::make_shared<const Binding>(Binding::decode(bytes));};
    if (!available || !basic || bytes.size()<=2) return decode();
    // AE asks for bounds several times on the same thread. Verify the
    // original bytes on every hit and leave lifetime to AE's Compute Cache.
    struct Local { std::string bytes;std::weak_ptr<const Binding> binding; };
    static thread_local std::array<Local,128> recent;
    auto& slot=recent[std::hash<std::string_view>{}(bytes)%recent.size()];
    if (bytes==slot.bytes) if (auto hit=slot.binding.lock()) return hit;
    Hash hash(basic,kAEGPHashSuite,kAEGPHashSuiteVersion1,true);
    AEGP_GUID key{};
    constexpr char tag[]="binding";
    if (!hash || hash->AEGP_CreateHashFromPtr(sizeof(tag),tag,&key) ||
        hash->AEGP_HashMixInPtr(bytes.size(),bytes.data(),&key)) return decode();
    Request request{key,[&](Value& v) {
        v.binding=decode();
        v.bindingBytes=sizeof(Binding)+3*bytes.size();
    }};
    std::shared_ptr<const Binding> result;
    if (checkout(basic,request,[&](const Value& v){result=v.binding;}) && result) {
        if (bytes.size()<=8192) slot={std::string(bytes),result};
        return result;
    }
    return decode();
}

void prepareTextures(SPBasicSuite* basic,Frame& frame,const WorkingSpace& color) {
    auto& asset=frame.source->asset();
    auto alpha=frame.options.alpha;
    auto profile=color.revision();
    bool original=!profile && (alpha==Alpha::automatic || std::all_of(asset.textures.begin(),asset.textures.end(),
        [&](auto& t){return t.pma==(alpha==Alpha::premultiplied);}));
    asset.warmTextures(color,original?Alpha::automatic:alpha);
    if (original) return;
    // Alpha interpretation precedes color conversion. Alpha itself never goes through an ICC curve.
    uint64_t revision=((asset.textureRevision()^profile)*1099511628211ull^uint64_t(alpha))*1099511628211ull;
    auto build=[&]{return std::make_shared<Asset>(workingTextures(asset,color,alpha,revision));};
    Hash hash(basic,kAEGPHashSuite,kAEGPHashSuiteVersion1,true);
    AEGP_GUID key{};
    uint64_t tag[]{0x534145544558ull,revision};
    if (available && hash && !hash->AEGP_CreateHashFromPtr(sizeof(tag),tag,&key)) {
        Request request{key,[&](Value& v){v.textures=build();}};
        checkout(basic,request,[&](auto& v){frame.converted=v.textures;});
    }
    if (!frame.converted) frame.converted=build();
    frame.options.alpha=Alpha::automatic;
    frame.revision=(frame.revision^revision)*1099511628211ull;
}

size_t Geometry::bytes() const {
    return sizeof(*this)+pose.bytes()+draws.capacity()*sizeof(AEGP_GUID);
}

std::shared_ptr<Geometry> sampleGeometry(SPBasicSuite* basic,Frame& f,const Timeline& timeline,
                                         double time,const Transform& matrix) {
    auto build=[&] {
        auto player=f.source->checkout(&timeline);
        auto frame=player.sample(timeline,time,SA_DRAW,{},f.placements);
        auto result=std::make_shared<Geometry>(frame,matrix);
        if (!f.options.sliced()) result->bounds=measure(frame,matrix);
        return result;
    };
    std::shared_ptr<Geometry> result;
    auto key=keyFor(basic,f,timeline,time,matrix);
    // Siblings still resolve their own controls and output bounds. Reuse only
    // the projected pose under the full Compute Cache key, never a receipt.
    struct Recent { AEGP_GUID key{};std::weak_ptr<Geometry> pose; };
    static thread_local Recent recent;
    bool split=key && f.options.sliced();
    if (split && !std::memcmp(&recent.key,&*key,sizeof(*key))) result=recent.pose.lock();
    if (key && !result) {
        Request request{*key,[&](Value& value){
            value.geometry=build();
            fingerprint(basic,*value.geometry);
        }};
        checkout(basic,request,[&](const Value& v){result=v.geometry;});
        if (split && result) recent={*key,result};
    }
    if (!result) {
        result=build();
        if (basic && !f.transient) fingerprint(basic,*result);
    }
    const auto& pose=result->pose;
    f.coverage=f.options.sliced()?Slice(pose,f.options).bounds(pose):result->bounds;
    f.cacheKey=available?imageKey(basic,f,*result):std::nullopt;
    return result;
}

// A single 4K frame split across dozens of layers can exceed the entire
// device cache. Admit a split image only once it actually repeats. This
// history owns no pixels and is never used to validate a cache hit.
bool Frame::retainPixels() const {
    if (!geometry || !cacheKey) return false;
    if (!options.sliced()) return true;
    struct GuidKey {
        AEGP_GUID id{};
        bool operator==(const GuidKey& o) const noexcept { return !std::memcmp(&id,&o.id,sizeof(id)); }
    };
    struct GuidHash {
        size_t operator()(const GuidKey& k) const noexcept {
            uint64_t a=0,b=0;
            std::memcpy(&a,k.id.bytes,sizeof(a));
            std::memcpy(&b,k.id.bytes+2,sizeof(b));
            return size_t(a^(b*1099511628211ull));
        }
    };
    static std::mutex mutex;
    static std::array<GuidKey,16384> ring{};
    static std::unordered_set<GuidKey,GuidHash> seen;
    static size_t cursor=0;
    static bool wrapped=false;
    std::lock_guard lock(mutex);
    GuidKey current{*cacheKey};
    if (seen.count(current)) return true;
    if (wrapped) seen.erase(ring[cursor]);
    ring[cursor]=current;
    seen.insert(current);
    if (++cursor==ring.size()) { cursor=0; wrapped=true; }
    return false;
}

void drawCached(SPBasicSuite* basic,const Frame& f,Surface out,int x,int y) {
    if (!out.width || !out.height || !f.retainPixels()) return draw(f,out,x,y);
    Hash hash(basic,kAEGPHashSuite,kAEGPHashSuiteVersion1,true);
    auto key=*f.cacheKey;
    int region[]{x,y,out.width,out.height,int(out.format)};
    if (!hash || hash->AEGP_HashMixInPtr(sizeof(region),region,&key)) return draw(f,out,x,y);
    int stride=out.width*(out.format==Format::argb8?4:out.format==Format::argb16?8:16);
    Request request{key,[&](Value& v) {
        v.pixels.resize(size_t(stride)*out.height);
        draw(f,{v.pixels.data(),out.width,out.height,stride,out.format},x,y);
    }};
    if (!checkout(basic,request,[&](const Value& v) {
        for (int row=0;row<out.height;++row)
            std::memcpy(static_cast<uint8_t*>(out.data)+ptrdiff_t(row)*out.stride,
                        v.pixels.data()+size_t(row)*stride,stride);
    })) draw(f,out,x,y);
}
}
