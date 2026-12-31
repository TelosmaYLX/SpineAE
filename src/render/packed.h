#pragma once
#include "device.h"
#include <list>

namespace sae::gpu {
// OpenCL and Metal bind opaque buffers. Store texture and replacement world
// addresses as byte offsets into the atlas and packet respectively.
class PackedRenderer : public Renderer {
protected:
    struct Transfer {
        const void* src;
        size_t offset,bytes;
    };
    struct Batch {
        const Packet& packet;
        Dispatch d;
        void* scratch;
        void* atlas;
        void* dst;
        void* cache;
        std::vector<Transfer> worlds;
    };
    explicit PackedRenderer(size_t limit):budget(limit) {}
    virtual void upload(Memory&,void* queue,Buffer atlas,const std::vector<Transfer>&)=0;
    // Submit before dropping the device lock. A null lock keeps oversized
    // allocations exclusive until retired. Return true only for a valid copy.
    virtual bool execute(Memory&,void* queue,const Batch&,std::unique_lock<std::mutex>* parallel)=0;
    virtual bool read(void* queue,const CachedImage&,void* dst,int stride)=0;

private:
    struct Atlas {
        fs::path path;
        uint64_t revision;
        std::vector<Bindings::Key> keys;
        std::vector<Levels> levels;
        std::vector<PageView> pages;
        std::vector<uint64_t> offsets;
        Buffer pixels;
    };
    struct Lane {
        std::mutex mutex;
        Packet packet;
        Buffer scratch;
        const Atlas* atlas=nullptr;
    };

    size_t budget;
    // Lock the device first, then the lane and image. Keep only the resources
    // actually used by a frame locked while the GPU works.
    mutable std::mutex mutex;
    std::list<Atlas> atlases;
    std::list<CachedImage> images;
    std::array<Lane,8> lanes;
    size_t cursor=0;
    Metrics stats;

    Lane& acquire(std::unique_lock<std::mutex>& use) {
        for (auto& lane:lanes) {
            use=std::unique_lock(lane.mutex,std::try_to_lock);
            if (use) return lane;
        }
        auto& lane=lanes[cursor++%lanes.size()];
        use=std::unique_lock(lane.mutex);
        return lane;
    }
    void dropAtlas(Memory& mem) noexcept {
        for (auto& lane:lanes) if (lane.atlas==&atlases.back()) {
            std::lock_guard use(lane.mutex);
            lane.atlas=nullptr;
        }
        auto& pixels=atlases.back().pixels;
        stats.textureBytes-=pixels.size;
        pixels.reset(mem);
        atlases.pop_back();
        ++stats.evictions;
    }
    void dropImage(Memory& mem,std::unique_lock<std::mutex> use) noexcept {
        auto& pixels=images.back().pixels;
        stats.frameBytes-=pixels.size;
        pixels.reset(mem);
        use.unlock();
        images.pop_back();
    }
    void clear(Memory& mem) noexcept {
        while (!atlases.empty()) dropAtlas(mem);
        while (!images.empty()) dropImage(mem,std::unique_lock(images.back().mutex));
        for (auto& lane:lanes) {
            std::lock_guard use(lane.mutex);
            lane.scratch.reset(mem);
            std::vector<unsigned char>().swap(lane.packet.bytes);
        }
    }
    const Atlas& atlas(Memory& mem,void* q,const Asset& asset,const Plan& plan,Bindings& bindings) {
        auto levels=levelsFor(plan,bindings);
        for (auto i=atlases.begin();i!=atlases.end();++i) {
            if (i->revision!=asset.textureRevision() || i->path!=asset.path || i->keys!=bindings.keys) continue;
            if (!std::equal(levels.begin(),levels.end(),i->levels.begin(),i->levels.end(),
                            [](Levels want,Levels have){return have.covers(want);})) continue;
            atlases.splice(atlases.begin(),atlases,i);
            return atlases.front();
        }

        std::list<Atlas> pending(1);
        auto& entry=pending.front();
        entry.path=asset.path;
        entry.revision=asset.textureRevision();
        entry.keys=bindings.keys;
        entry.levels=std::move(levels);
        std::vector<TextureSlice> slices;
        size_t bytes=0;
        for (size_t i=0;i<bindings.pages.size();++i) {
            bindings.resolve(i);
            auto& t=*bindings.pages[i];
            auto& slice=slices.emplace_back(t,entry.levels[bindings.streamed?i:0]);
            bytes=align16(bytes);
            entry.offsets.push_back(t.rgba.empty()?UINT64_MAX:bytes);
            entry.pages.push_back(bindings.view(i,nullptr));
            bytes+=slice.header()+slice.bytes;
        }
        while (!atlases.empty() && (stats.textureBytes+bytes>budget || atlases.size()>=1024)) dropAtlas(mem);
        std::vector<Transfer> writes;
        for (size_t i=0;i<slices.size();++i) {
            slices[i].upload(*bindings.pages[i],entry.pages[i],[&](size_t offset,const void* src,size_t n) {
                writes.push_back({src,entry.offsets[i]+offset,n});
            });
        }
        entry.pixels.reserve(mem,bytes);
        try {
            if (bytes) upload(mem,q,entry.pixels,writes);
        } catch (...) { entry.pixels.reset(mem);throw; }
        atlases.splice(atlases.begin(),pending);
        stats.textureBytes+=bytes;
        ++stats.uploads;
        return entry;
    }

    // Reserve space before dispatch so the optional cache write can share
    // the draw's single host wait. Never publish a failed frame.
    CachedImage* reserveImage(Memory& mem,const FrameKey& key,std::unique_lock<std::mutex>& use) {
        size_t bytes=size_t(key.width)*16*key.height;
        if (bytes>budget) return nullptr;
        for (auto& image:images) if (image.key==key) return image.beginWrite(key,use)?&image:nullptr;
        while (stats.frameBytes+bytes>budget || images.size()>=1024) {
            auto last=std::prev(images.end());
            if (!last->beginWrite(key,use)) return nullptr;
            if (last->pixels.size==bytes) {
                images.splice(images.begin(),images,last);
                return &*last;
            }
            dropImage(mem,std::move(use));
        }
        try {
            auto& image=images.emplace_front(mem,bytes,key);
            stats.frameBytes+=bytes;
            use=std::unique_lock(image.mutex);
            return &image;
        } catch (const std::bad_alloc&) {}
        catch (const std::runtime_error&) {} // Optional host allocation.
        return nullptr;
    }

    static size_t worldBytes(const PageView& page) {
        size_t row=size_t(page.width)*16;
        return (page.height-1)*(page.rowBytes?page.rowBytes:row)+row;
    }

protected:
    void draw(Memory& mem,const Plan& plan,const Asset& asset,void* dst,int stride,void* q,
              const FrameKey* key,const std::vector<PageView>& external) {
        validateFrame(plan,dst,stride,key);
        Bindings bindings(plan,asset.textures,external.size());
        std::unique_lock lock(mutex);
        std::unique_lock<std::mutex> laneUse,imageUse;
        auto& lane=acquire(laneUse);
        auto& packet=lane.packet;
        auto& scratch=lane.scratch;
        lane.atlas=nullptr;
        std::vector<PageView> pages;
        std::vector<uint64_t> offsets;
        void* texture=nullptr;
        if (!bindings.pages.empty()) {
            auto& entry=atlas(mem,q,asset,plan,bindings);
            lane.atlas=&entry;
            pages=entry.pages;
            offsets=entry.offsets;
            texture=entry.pixels.data;
        }
        for (auto page:external) {
            page.rgba=nullptr;
            page.windowed=true;
            pages.push_back(page);
        }
        auto d=packet.prepare(plan,bindings,pages,stride);
        Batch batch{packet,d,nullptr,texture,dst,nullptr,{}};
        // Keep row pitch when appending checked-out worlds. Empty checkouts
        // retain the transparent sentinel and require no transfer.
        size_t total=align16(packet.bytes.size())+pages.size()*sizeof(uint64_t);
        for (auto& page:external) {
            if (!page.rgba || page.width<=0 || page.height<=0) {offsets.push_back(UINT64_MAX);continue;}
            total=align16(total);
            offsets.push_back(total);
            batch.worlds.push_back({page.rgba,total,worldBytes(page)});
            total+=batch.worlds.back().bytes;
        }
        batch.d.offsets=packet.pack(offsets);
        scratch.reserve(mem,total);
        batch.scratch=scratch.data;
        auto* image=key?reserveImage(mem,*key,imageUse):nullptr;
        if (image) batch.cache=image->pixels.data;
        bool retireAtlas=stats.textureBytes>budget,large=scratch.size>(64ull<<20);
        bool copied=execute(mem,q,batch,retireAtlas || large?nullptr:&lock);
        if (image) image->valid=copied;
        if (large) scratch.reset(mem);
        if (retireAtlas) {
            laneUse.unlock();
            dropAtlas(mem);
        }
    }

public:
    bool restore(const FrameKey& key,void* dst,int stride,void* queue) override {
        if (!queue || !dst || stride<key.width*16) return false;
        std::unique_lock lock(mutex);
        for (auto i=images.begin();i!=images.end();++i) if (i->key==key) {
            auto& image=*i;
            // A different queue may be stalled on this image. Let the caller
            // redraw without holding the device lock across that GPU wait.
            std::unique_lock use(image.mutex,std::try_to_lock);
            if (!use || !image.valid) return false;
            images.splice(images.begin(),images,i);
            lock.unlock();
            if (!read(queue,image,dst,stride)) {image.valid=false;return false;}
            use.unlock();
            lock.lock();
            ++stats.hits;
            return true;
        }
        return false;
    }
    Metrics metrics() const override {
        std::lock_guard lock(mutex);
        auto result=stats;
        result.entries=atlases.size();
        for (auto& lane:lanes) result.scratchBytes+=lane.scratch.size;
        return result;
    }
    void purge(Memory& mem) noexcept override {
        std::lock_guard lock(mutex);
        clear(mem);
    }
};
}
