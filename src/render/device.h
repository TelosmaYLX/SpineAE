#pragma once
#include "sae/gpu.h"
#include "textures.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <stdexcept>

namespace sae::gpu {
#include "layout.h"

inline size_t align16(size_t n) { return (n+15)&~size_t(15); }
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
// The device lock protects the LRU and keys. Keep the image locked through
// its GPU operation and mark it valid only once the write has succeeded.
struct CachedImage {
    std::mutex mutex;
    FrameKey key;
    Buffer pixels;
    bool valid=false;
    CachedImage(Memory& mem,size_t bytes,const FrameKey& k):key(k) { pixels.reserve(mem,bytes); }
    bool beginWrite(const FrameKey& next,std::unique_lock<std::mutex>& use) {
        use=std::unique_lock(mutex,std::try_to_lock);
        if (!use) return false;
        if (valid && key==next) { use.unlock();return false; }
        valid=false;
        key=next;
        return true;
    }
};
struct Levels {
    unsigned first=0,last=32;
    bool covers(Levels other) const { return first<=other.first && last>=other.last; }
};
// A cropped attachment uses one contiguous logical mip pyramid. Include
// both trilinear neighbors of every triangle.
inline std::vector<Levels> levelsFor(const Plan& plan,const Bindings& bindings) {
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
struct TextureSlice {
    size_t table=0,entries=0,payload=0,bytes=0;
    size_t header() const { return align16(entries*sizeof(uint32_t)); }
    TextureSlice(const Texture& t,Levels& range) {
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
    template<class Write>
    void upload(const Texture& t,PageView& view,Write write) const {
        if (entries) {
            view.firstBlock=unsigned(table);
            write(0,t.rgba.data()+4*table,4*entries);
            if (bytes) {
                view.skippedTexels=unsigned((payload-header())/(4*t.channelBytes));
                write(header(),t.rgba.data()+payload,bytes);
            }
        } else if (bytes) write(0,t.rgba.data(),bytes);
    }
};
struct Packet {
    std::vector<unsigned char> bytes;
    template<class T> unsigned pack(const std::vector<T>& src) {
        size_t at=align16(bytes.size());
        if (at+src.size()*sizeof(T)>UINT32_MAX) throw DeviceFull();
        bytes.resize(at+src.size()*sizeof(T));
        if (!src.empty()) std::memcpy(bytes.data()+at,src.data(),src.size()*sizeof(T));
        return unsigned(at);
    }
    Dispatch prepare(const Plan& plan,const Bindings& bindings,std::vector<PageView>& pages,int stride) {
        const auto& settings=plan.settings;
        applyAlpha(pages,settings.alpha);
        bytes.clear();
        Dispatch d{};
        d.triangles=pack(plan.triangles);
        d.materials=pack(bindings.materials);
        d.groups=pack(plan.groups);
        d.refs=pack(plan.refs);
        d.pages=pack(pages);
        d.tiles=pack(plan.tiles);
        d.width=plan.width;d.height=plan.height;d.stride=stride;
        d.columns=plan.columns;d.tileSize=Plan::tileSize;
        d.samples=settings.samples;d.nearest=settings.filter==Filter::nearest;
        d.front=settings.band!=0;d.straight=settings.straightOutput;d.grouped=!plan.groups.empty();
        d.quantum=d.straight && d.front?settings.quantum:0;
        return d;
    }
};

inline void validateFrame(const Plan& plan,void* dst,int stride,const FrameKey* key) {
    if ((key && (key->width!=plan.width || key->height!=plan.height)) || !dst || stride<plan.width*16 || plan.tiles.size()!=size_t(plan.columns)*plan.rows)
        throw std::invalid_argument("GPU 帧无效");
}

// Once a GPU world is checked out, allocation failure must still produce BGRA
// in that world. The backend transfers rows using its own buffer API.
template<class Download,class Upload>
void cpuFallback(const Plan& plan,const Asset& asset,const std::vector<PageView>& external,
                 Download download,Upload upload) {
    auto pages=external;
    std::vector<std::vector<unsigned char>> buffers;
    buffers.reserve(pages.size());
    for (auto& page:pages) {
        if (!page.rgba || page.width<=0 || page.height<=0) continue;
        size_t row=size_t(page.width)*16;
        auto& data=buffers.emplace_back(row*page.height);
        download(page,data.data(),row);
        page.rgba=data.data();
        page.rowBytes=int(row);
    }
    int row=plan.width*16;
    std::vector<SaColor> pixels(size_t(plan.width)*plan.height);
    renderCpu(plan,asset.textures,{pixels.data(),plan.width,plan.height,row,Format::rgba32f},true,pages);
    for (auto& p:pixels) std::swap(p.r,p.b);
    upload(pixels.data(),row);
}
}
