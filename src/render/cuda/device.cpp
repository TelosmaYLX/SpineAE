#include "sae/gpu.h"
#include "driver.h"
#include "../pixel.h"
#include "../textures.h"
#include "raster.ptx.inc"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <list>
#include <mutex>
#include <unordered_map>

namespace sae::gpu {
namespace {
struct Current {
    const Driver& api;
    CUcontext context;
    Current(const Driver& d,CUcontext c) : api(d),context(c) {
        if (context) CUDA_CHECK(api.push(context));
    }
    ~Current() { if (context) api.pop(&context); }
};
struct DeviceFull : std::bad_alloc {};
struct Buffer {
    void* data=nullptr;
    size_t size=0;
    void reset(Memory& mem) noexcept {
        if (data) mem.release(data);
        data=nullptr;size=0;
    }
    void reserve(Memory& mem,size_t bytes) {
        if (bytes<=size) return;
        reset(mem);
        try { data=mem.allocate(bytes); }
        catch (const std::bad_alloc&) { throw DeviceFull(); }
        if (!data) throw DeviceFull();
        size=bytes;
    }
};
struct Levels {
    unsigned first=0,last=32;
    bool covers(Levels other) const { return first<=other.first && last>=other.last; }
};
// A cropped attachment uses one contiguous logical mip pyramid. Include
// both trilinear neighbors of every triangle.
std::vector<Levels> levelsFor(const Plan& plan,const Bindings& bindings) {
    if (!bindings.streamed) return {Levels{}};
    std::vector<Levels> levels(bindings.pages.size(),{32,0});
    for (auto& tri:plan.triangles) {
        auto& m=bindings.materials[tri.material];
        if (size_t(m.page)>=levels.size()) continue;
        auto& range=levels[m.page];
        float lod=plan.settings.filter==Filter::nearest || !m.patch.offset?0.f:std::min(32.f,tri.footprint);
        range.first=std::min(range.first,unsigned(lod));
        range.last=std::max(range.last,unsigned(std::ceil(lod)));
    }
    return levels;
}

// Sparse blocks are appended in logical order. Copy just the required
// table entries and occupied blocks, preserving partial blocks at both ends.
struct Slice {
    size_t table=0,entries=0,payload=0,bytes=0;
    size_t header() const { return (entries*sizeof(uint32_t)+15)&~size_t(15); }
    Slice(const Texture& t,Levels& range) {
        if (!t.blockShift || t.rgba.size()<65536 || !t.sampling.mip || (!range.first && range.last)) {
            bytes=t.rgba.size();
            range={};
            return;
        }
        int w=t.width,h=t.height;
        size_t start=0,end=0;
        for (unsigned level=0;;++level) {
            end+=size_t(w)*h;
            if (level>=range.last || (w==1 && h==1)) break;
            if (level<range.first) start=end;
            w=std::max(1,w/2);h=std::max(1,h/2);
        }
        size_t block=1u<<t.blockShift,texel=4*t.channelBytes;
        table=start/block;
        entries=(end-1)/block+1-table;
        auto index=reinterpret_cast<const uint32_t*>(t.rgba.data())+table;
        size_t left=0,right=entries-1;
        while (left<entries && !index[left]) ++left;
        if (left==entries) return;
        while (!index[right]) --right;
        payload=index[left]*texel;
        bytes=(index[right]-index[left]+block)*texel;
        // The full-size level starts at the front of the original buffer.
        // Keep its table in place so this common case is a single transfer.
        if (!table) {
            bytes+=payload;
            entries=0;
        }
    }
};
struct Resident {
    fs::path path;
    uint64_t revision;
    std::vector<Bindings::Key> keys;
    std::weak_ptr<const TextureStream> stream;
    Levels levels;
    Buffer texture;
    std::vector<PageView> pages;
};
struct Packet {
    std::vector<unsigned char> bytes;
    template<class T> size_t pack(const std::vector<T>& src) {
        size_t at=(bytes.size()+15)&~size_t(15);
        bytes.resize(at+src.size()*sizeof(T));
        if (!src.empty()) std::memcpy(bytes.data()+at,src.data(),src.size()*sizeof(T));
        return at;
    }
};
}

struct Cuda::State {
    const Driver& api=Driver::get();
    CUcontext context;
    CUmodule module=nullptr;
    CUfunction plain=nullptr,grouped=nullptr;
    std::mutex mutex;
    // Misses serialize on their own stream. Cache hits never take this lock.
    std::mutex transfer;
    CUstream uploads=nullptr;
    using Residents=std::list<Resident>;
    Residents textures;
    std::unordered_multimap<size_t,Residents::iterator> index;
    static size_t hash(const Bindings::Key& key) {
        size_t h=0;
        for (int n:key) h=(h^unsigned(n))*1099511628211ull;
        return h;
    }
    struct Image { FrameKey key; Buffer pixels; CUevent used; uint64_t touched; };
    std::list<Image> images;
    struct Miss { FrameKey key; uint64_t at; };
    std::array<Miss,1024> misses{};
    size_t cursor=0;
    uint64_t clock=0;
    size_t budget,frameLimit,textureLimit;
    unsigned budgetChecks=0,frameBudgetChecks=0;
    struct Lane {
        std::mutex mutex;
        std::vector<const Resident*> textures,previous;
        CUevent done=nullptr;
        Buffer scratch;
        void* staging=nullptr;
        Packet packet;
        void clear(const Driver& api,Memory& mem) noexcept {
            scratch.reset(mem);
            if (staging) api.unpin(staging);
            staging=nullptr;
            std::vector<unsigned char>().swap(packet.bytes);
        }
    };
    std::list<Lane> lanes;
    Metrics stats;

    State(size_t limit,void* ctx) : context(static_cast<CUcontext>(ctx)),budget(limit),frameLimit(limit),textureLimit(limit) {
        Current current(api,context);
        CUDA_CHECK(api.moduleLoad(&module,ptx));
        auto status=api.function(&plain,module,"spineRasterPlain");
        if (status==CUDA_SUCCESS) status=api.function(&grouped,module,"spineRasterGrouped");
        if (status==CUDA_SUCCESS) status=api.streamCreate(&uploads,CU_STREAM_NON_BLOCKING);
        if (status!=CUDA_SUCCESS) {
            api.moduleUnload(module);
            check(status,"spineRaster");
        }
    }
    ~State() {
        if (context && api.push(context)!=CUDA_SUCCESS) return;
        api.streamDestroy(uploads);
        api.moduleUnload(module);
        if (context) api.pop(&context);
    }

    void dropImage(Memory& mem) noexcept {
        auto& pixels=images.back().pixels;
        api.wait(images.back().used);
        api.eventDestroy(images.back().used);
        stats.frameBytes-=pixels.size;
        pixels.reset(mem);
        images.pop_back();
    }
    void copy(const FrameKey& key,void* src,int from,void* dst,int to,CUstream stream) {
        CUDA_MEMCPY2D args{};
        args.srcMemoryType=args.dstMemoryType=CU_MEMORYTYPE_DEVICE;
        args.srcDevice=CUdeviceptr(src); args.srcPitch=from;
        args.dstDevice=CUdeviceptr(dst); args.dstPitch=to;
        args.WidthInBytes=size_t(key.width)*16; args.Height=key.height;
        CUDA_CHECK(api.copy2D(&args,stream));
    }
    void updateFrameLimit() {
        if (budget!=defaultBudget || !context || frameBudgetChecks++%64) return;
        size_t free=0,total=0;
        if (api.memoryInfo(&free,&total)==CUDA_SUCCESS)
            frameLimit=std::max(budget,std::min<size_t>({total/6,(free+stats.frameBytes)/4,2ull<<30}));
    }
    void remember(Memory& mem,const FrameKey& key,void* dst,int stride,CUstream stream,bool split) {
        updateFrameLimit();
        int pitch=key.width*16;
        size_t bytes=size_t(pitch)*key.height;
        if (bytes>frameLimit) return;
        for (auto& image:images) if (image.key==key) return;
        auto full=[&]{return stats.frameBytes+bytes>frameLimit || images.size()>=misses.size();};
        // A loop or multi-layer scan larger than VRAM must not flush the entire
        // cache every lap. Only displace images unused since this key's prior miss.
        uint64_t previous=0;
        if (full() && (split || images.size()>=4)) {
            for (auto& m:misses) if (m.key==key) previous=std::max(previous,m.at);
            misses[cursor++%misses.size()]={key,++clock};
            size_t freed=0;
            for (auto it=images.rbegin();it!=images.rend();++it) {
                if (it->touched>previous) return;
                freed+=it->pixels.size;
                if (stats.frameBytes+bytes<=frameLimit+freed && images.size()<misses.size()) break;
            }
        }
        while (!images.empty() && full()) {
            // UHD playback can retire a frame on every launch. Reuse a
            // fitting buffer on the device queue, without a host wait.
            auto last=std::prev(images.end());
            if (last->pixels.size>=bytes && last->pixels.size-bytes<=bytes/4) {
                CUDA_CHECK(api.depend(stream,last->used,0));
                try {
                    copy(key,dst,stride,last->pixels.data,pitch,stream);
                    CUDA_CHECK(api.record(last->used,stream));
                } catch (...) { api.sync(stream);dropImage(mem);throw; }
                last->key=key;
                last->touched=++clock;
                images.splice(images.begin(),images,last);
                return;
            }
            dropImage(mem);
        }
        // Cache allocation is optional. Never fail an already rendered frame
        // because AE declined another device allocation.
        Buffer pixels;
        CUevent used=nullptr;
        try {
            pixels.reserve(mem,bytes);
            CUDA_CHECK(api.eventCreate(&used,CU_EVENT_DISABLE_TIMING));
            copy(key,dst,stride,pixels.data,pitch,stream);
            CUDA_CHECK(api.record(used,stream));
            images.push_front({key,pixels,used,++clock});
            stats.frameBytes+=bytes;
        } catch (const std::bad_alloc&) {
            if (used) { api.sync(stream); api.eventDestroy(used); }
            pixels.reset(mem);
            frameLimit=budget;
        } catch (...) {
            if (used) { api.sync(stream); api.eventDestroy(used); }
            pixels.reset(mem);
            throw;
        }
    }

    // Called under transfer + mutex. Pin by identity, since hits on other
    // threads may reorder the LRU while the cache lock is released.
    bool evict(Memory& mem,std::unique_lock<std::mutex>& lock,const std::vector<const Resident*>& pinned={}) {
        auto it=textures.end();
        do {
            if (it==textures.begin()) return false;
            --it;
        } while (std::find(pinned.begin(),pinned.end(),&*it)!=pinned.end());
        for (auto& lane:lanes) {
            auto uses=[&](const auto& list){return std::find(list.begin(),list.end(),&*it)!=list.end();};
            if (!uses(lane.textures) && !uses(lane.previous)) continue;
            // Queue the dependency before allowing reuse of this lane's event.
            std::lock_guard guard(lane.mutex);
            CUDA_CHECK(api.depend(uploads,lane.done,0));
            lane.textures.clear();lane.previous.clear();
        }
        auto range=index.equal_range(hash(it->keys.front()));
        for (auto i=range.first;i!=range.second;++i) if (i->second==it) {index.erase(i);break;}
        auto buffer=it->texture;
        stats.textureBytes-=buffer.size;
        textures.erase(it);
        ++stats.evictions;
        lock.unlock();
        auto status=api.sync(uploads);
        buffer.reset(mem);
        lock.lock();
        CUDA_CHECK(status);
        return true;
    }
    // Let large devices retain sequence attachments across a loop. Keep the
    // frame cache separate and respect explicit budgets and the host allocator.
    void updateTextureLimit() {
        if (budget!=defaultBudget || !context || budgetChecks++%64) return;
        size_t free=0,total=0;
        if (api.memoryInfo(&free,&total)==CUDA_SUCCESS)
            textureLimit=std::max(budget,std::min<size_t>({total/4,(free+stats.textureBytes)/3,5ull<<30}));
    }
    const Resident* lookup(const Asset& asset,const Bindings& bindings,size_t first,size_t count,Levels levels) {
        auto begin=bindings.keys.begin()+first;
        auto range=index.equal_range(hash(*begin));
        for (auto i=range.first;i!=range.second;++i) {
            auto it=i->second;
            auto& t=*it;
            if (t.keys.size()!=count || !t.levels.covers(levels) || !std::equal(begin,begin+count,t.keys.begin())) continue;
            if ((t.revision!=asset.revision || t.path!=asset.path) &&
                !(count==1 && asset.textures[(*begin)[0]].sharesPixels(t.stream))) continue;
            textures.splice(textures.begin(),textures,it);
            return &t;
        }
        return nullptr;
    }
    const Resident* upload(Memory& mem,const Asset& asset,const Bindings& bindings,size_t first,size_t count,
                           const std::vector<const Resident*>& pinned,Levels levels,std::unique_lock<std::mutex>& lock) {
        auto begin=bindings.keys.begin()+first;
        Slice slice(*bindings.pages[first],levels);
        size_t total=slice.header()+slice.bytes;
        for (size_t i=first+1;i<first+count;++i) total+=bindings.pages[i]->rgba.size();
        while (stats.textureBytes+total>textureLimit || textures.size()>=1024)
            if (!evict(mem,lock,pinned)) break;
        Residents pending(1);
        auto& entry=pending.front();
        entry.path=asset.path;entry.revision=asset.revision;
        entry.keys.assign(begin,begin+count);
        if (count==1) entry.stream=asset.textures[(*begin)[0]].stream;
        entry.levels=levels;
        lock.unlock();
        try {
            try {
                entry.texture.reserve(mem,total);
            } catch (const DeviceFull&) {
                lock.lock();
                textureLimit=budget;
                while (evict(mem,lock,pinned)) {}
                lock.unlock();
                entry.texture.reserve(mem,total);
            }
            auto copy=[&](CUdeviceptr target,const void* bytes,size_t size) {
                CUDA_CHECK(api.uploadAsync(target,bytes,size,uploads));
            };
            auto address=static_cast<unsigned char*>(entry.texture.data);
            for (size_t i=first;i<first+count;++i) {
                auto& t=*bindings.pages[i];
                entry.pages.push_back(bindings.view(i,address));
                if (slice.entries) {
                    auto& view=entry.pages.back();
                    view.firstBlock=unsigned(slice.table);
                    copy(CUdeviceptr(address),t.rgba.data()+4*slice.table,4*slice.entries);
                    if (slice.bytes) {
                        view.skippedTexels=unsigned((slice.payload-slice.header())/(4*t.channelBytes));
                        copy(CUdeviceptr(address+slice.header()),t.rgba.data()+slice.payload,slice.bytes);
                    }
                } else if (!t.rgba.empty()) {
                    size_t bytes=i==first?slice.bytes:t.rgba.size();
                    copy(CUdeviceptr(address),t.rgba.data(),bytes);
                    address+=bytes;
                }
            }
            // Bindings retain all host pixels until this stream completes.
            CUDA_CHECK(api.sync(uploads));
            lock.lock();
            index.emplace(hash(*begin),pending.begin());
            textures.splice(textures.begin(),pending);
        } catch (...) {
            api.sync(uploads);entry.texture.reset(mem);throw;
        }
        stats.textureBytes+=total;
        ++stats.uploads;
        return &entry;
    }

    void render(Memory& mem,const Plan& plan,const Asset& asset,void* dst,int stride,CUstream stream,const FrameKey* key,
                const std::vector<PageView>& external) {
        Bindings bindings(plan,asset.textures,external.size());
        auto levels=levelsFor(plan,bindings);
        Current current(api,context);
        std::unique_lock lock(mutex);
        if (bindings.streamed) updateTextureLimit();
        const size_t batch=bindings.streamed?1:bindings.pages.size();
        std::vector<const Resident*> used(bindings.streamed?bindings.pages.size():size_t(batch!=0));
        std::vector<size_t> missing;
        std::unique_lock cold(transfer,std::defer_lock);
        for (;;) {
            bool miss=false;
            missing.clear();
            for (size_t i=0;i<used.size();++i) {
                used[i]=lookup(asset,bindings,i*batch,batch,levels[i]);
                if (used[i]) continue;
                miss=true;
                if (bindings.pages[i*batch]->stream) missing.push_back(i*batch);
            }
            if (!miss || (missing.empty() && cold)) break;
            // Other render threads can make progress during a cold decode.
            // Recheck residency after relocking. Each pass resolves at least
            // one previously unresolved page, even with concurrent eviction.
            lock.unlock();
            for (auto slot:missing) bindings.resolve(slot);
            if (missing.empty()) cold.lock();
            lock.lock();
        }
        std::vector<PageView> pages;
        pages.reserve(bindings.pages.size()+external.size());
        for (size_t i=0;i<used.size();++i) {
            if (!used[i]) {
                used[i]=upload(mem,asset,bindings,i*batch,batch,used,levels[i],lock);
            }
            pages.insert(pages.end(),used[i]->pages.begin(),used[i]->pages.end());
        }
        pages.insert(pages.end(),external.begin(),external.end());
        auto it=std::find_if(lanes.begin(),lanes.end(),[&](Lane& lane){
            std::unique_lock guard(lane.mutex,std::try_to_lock);
            return guard && api.query(lane.done)==CUDA_SUCCESS;
        });
        if (it==lanes.end() && lanes.size()<8) {
            CUevent done=nullptr;
            lanes.emplace_back();
            auto status=api.eventCreate(&done,CU_EVENT_DISABLE_TIMING);
            if (status!=CUDA_SUCCESS) { lanes.pop_back();check(status,"cuEventCreate"); }
            lanes.back().done=done;
            it=std::prev(lanes.end());
        }
        if (it==lanes.end()) it=lanes.begin();
        lanes.splice(lanes.end(),lanes,it);
        auto& lane=lanes.back();
        std::unique_lock guard(lane.mutex);
        lane.previous=std::move(lane.textures);
        lane.textures=std::move(used);
        lock.unlock();
        if (cold) cold.unlock();
        CUDA_CHECK(api.wait(lane.done));
        auto& scratch=lane.scratch;
        auto& packet=lane.packet;
        if (plan.settings.alpha!=Alpha::automatic)
            for (auto& page:pages) if (!page.lockAlpha) page.pma=plan.settings.alpha==Alpha::premultiplied;
        packet.bytes.clear();
        auto triangles=packet.pack(plan.triangles);
        auto materials=packet.pack(bindings.materials);
        auto groups=packet.pack(plan.groups);
        auto refs=packet.pack(plan.refs);
        auto views=packet.pack(pages);
        auto tiles=packet.pack(plan.tiles);
        if (packet.bytes.size()>scratch.size) {
            scratch.reserve(mem,packet.bytes.size());
            if (lane.staging) api.unpin(lane.staging);
            lane.staging=nullptr;
            auto status=api.pin(&lane.staging,scratch.size);
            if (status!=CUDA_SUCCESS) { scratch.reset(mem);check(status,"cuMemAllocHost"); }
        }
        auto p=static_cast<unsigned char*>(scratch.data);
        std::memcpy(lane.staging,packet.bytes.data(),packet.bytes.size());
        raster::Scene scene{reinterpret_cast<Triangle*>(p+triangles),reinterpret_cast<Material*>(p+materials),
                            reinterpret_cast<unsigned*>(p+refs),reinterpret_cast<PageView*>(p+views),
                            plan.settings.samples,plan.settings.filter==Filter::nearest,
                            plan.settings.band!=0,plan.settings.straightOutput,
                            plan.groups.empty()?nullptr:reinterpret_cast<SaGroup*>(p+groups),
                            plan.settings.straightOutput && plan.settings.band?plan.settings.quantum:0.f};
        auto tileData=p+tiles;
        int w=plan.width,h=plan.height;
        void* args[]={&scene,&tileData,&dst,&w,&h,&stride};
        CUDA_CHECK(api.uploadAsync(CUdeviceptr(p),lane.staging,packet.bytes.size(),stream));
        try {
            CUDA_CHECK(api.launch(plan.groups.empty()?plain:grouped,plan.columns,plan.rows,1,Plan::tileSize,Plan::tileSize,1,0,stream,args,nullptr));
            CUDA_CHECK(api.record(lane.done,stream));
        } catch (...) { api.sync(stream);throw; }
        if (scratch.size>(64ull<<20)) {
            CUDA_CHECK(api.wait(lane.done));
            lane.clear(api,mem);
        }
        // Never take the cache lock while holding a lane. Eviction waits only
        // for lanes that still reference the retired texture.
        guard.unlock();
        lock.lock();
        if (key) remember(mem,*key,dst,stride,stream,plan.settings.sliced());
        if (stats.textureBytes>textureLimit || textures.size()>1024) {
            lock.unlock();cold.lock();lock.lock();
            while (stats.textureBytes>textureLimit || textures.size()>1024)
                if (!evict(mem,lock)) break;
        }
    }
};

Cuda::Cuda(size_t bytes,void* context) : state(std::make_unique<State>(bytes,context)) {}
Cuda::~Cuda()=default;
bool Cuda::restore(const FrameKey& key,void* dst,int stride,void* stream) {
    std::lock_guard lock(state->mutex);
    auto& images=state->images;
    auto it=std::find_if(images.begin(),images.end(),[&](auto& i){return i.key==key;});
    if (it==images.end() || !dst || stride<key.width*16) return false;
    Current current(state->api,state->context);
    auto queue=static_cast<CUstream>(stream);
    CUDA_CHECK(state->api.depend(queue,it->used,0));
    state->copy(key,it->pixels.data,key.width*16,dst,stride,queue);
    auto status=state->api.record(it->used,queue);
    if (status!=CUDA_SUCCESS) { state->api.sync(queue); check(status,"cuEventRecord"); }
    it->touched=++state->clock;
    images.splice(images.begin(),images,it);
    ++state->stats.hits;
    return true;
}
void Cuda::render(Memory& mem,const Plan& plan,const Asset& asset,void* dst,int stride,void* stream,const FrameKey* key,
                  const std::vector<PageView>& external) {
    if ((key && (key->width!=plan.width || key->height!=plan.height)) || !dst || stride<plan.width*16 || plan.tiles.size()!=size_t(plan.columns)*plan.rows)
        throw std::invalid_argument("GPU 帧无效");
    auto queue=static_cast<CUstream>(stream);
    try {
        state->render(mem,plan,asset,dst,stride,queue,key,external);
    } catch (const DeviceFull&) {
        // AE already checked out a GPU world. Finish this frame on the CPU
        // and copy BGRA into that world without requesting more device memory.
        int row=plan.width*16;
        std::vector<SaColor> pixels(size_t(plan.width)*plan.height);
        std::vector<PageView> hostExternal=external;
        std::vector<std::vector<unsigned char>> downloaded;
        Current current(state->api,state->context);
        CUDA_CHECK(state->api.sync(queue));
        if (!hostExternal.empty()) {
            downloaded.reserve(hostExternal.size());
            for (auto& ext:hostExternal) {
                if (!ext.rgba || ext.width<=0 || ext.height<=0 || ext.format!=SA_PIXEL_AE_BGRA32F) continue;
                size_t rowBytes=size_t(ext.width)*16;
                size_t srcPitch=ext.rowBytes?size_t(ext.rowBytes):rowBytes;
                auto& buf=downloaded.emplace_back(rowBytes*size_t(ext.height));
                if (srcPitch==rowBytes) CUDA_CHECK(state->api.download(buf.data(),CUdeviceptr(ext.rgba),buf.size()));
                else for (int y=0;y<ext.height;++y)
                    CUDA_CHECK(state->api.download(buf.data()+size_t(y)*rowBytes,CUdeviceptr(ext.rgba)+size_t(y)*srcPitch,rowBytes));
                ext.rgba=buf.data();
                ext.rowBytes=int(rowBytes);
            }
        }
        renderCpu(plan,asset.textures,{pixels.data(),plan.width,plan.height,row,Format::rgba32f},true,hostExternal);
        for (auto& p:pixels) std::swap(p.r,p.b);
        if (row==stride) CUDA_CHECK(state->api.upload(CUdeviceptr(dst),pixels.data(),pixels.size()*16));
        else for (int y=0;y<plan.height;++y)
            CUDA_CHECK(state->api.upload(CUdeviceptr(dst)+size_t(y)*stride,pixels.data()+size_t(y)*plan.width,row));
        CUDA_CHECK(state->api.sync(nullptr));
    }
}
Metrics Cuda::metrics() const {
    std::lock_guard lock(state->mutex);
    auto m=state->stats;
    m.entries=state->textures.size();
    for (auto& lane:state->lanes) {
        std::lock_guard guard(lane.mutex);
        m.scratchBytes+=lane.scratch.size;
    }
    return m;
}
void Cuda::purge(Memory& mem) noexcept {
    std::lock_guard cold(state->transfer);
    std::lock_guard lock(state->mutex);
    auto context=state->context;
    if (context && state->api.push(context)!=CUDA_SUCCESS) return;
    while (!state->images.empty()) state->dropImage(mem);
    for (auto& lane:state->lanes) {
        std::lock_guard guard(lane.mutex);
        state->api.wait(lane.done);
        state->api.eventDestroy(lane.done);
        lane.clear(state->api,mem);
    }
    state->lanes.clear();
    state->index.clear();
    for (auto& t:state->textures) t.texture.reset(mem);
    state->textures.clear();
    state->stats.textureBytes=0;
    if (context) state->api.pop(&context);
}
}
