#include "../device.h"
#include "api.h"
#include "raster.cl.inc"
#include <list>
#include <mutex>

namespace sae::gpu {
namespace {
cl_mem buffer(const void* p) { return static_cast<cl_mem>(const_cast<void*>(p)); }

struct Atlas {
    fs::path path;
    uint64_t revision;
    std::vector<Bindings::Key> keys;
    std::vector<Levels> levels;
    std::vector<PageView> pages;
    std::vector<cl_ulong> offsets;
    Buffer pixels;
};
struct Image {
    std::mutex mutex;
    FrameKey key{};
    Buffer pixels;
    bool valid=false;
};
struct Lane {
    std::mutex mutex;
    Packet packet;
    Buffer scratch;
    const Atlas* atlas=nullptr;
    std::vector<cl_event> events;
};

class OpenCL final : public Renderer {
    cl::Api api;
    cl_kernel plain,grouped;
    size_t budget;
    // Lock the device first, then the lane and image. Keep only the resources
    // actually used by a frame locked while the GPU works.
    mutable std::mutex mutex;
    std::list<Atlas> atlases;
    std::list<Image> images;
    std::array<Lane,8> lanes;
    size_t cursor=0;
    Metrics stats;

    bool unordered(cl_command_queue q) const {
        cl_command_queue_properties flags=0;
        SAE_CL_CHECK(api.GetCommandQueueInfo(q,CL_QUEUE_PROPERTIES,sizeof(flags),&flags,nullptr));
        return (flags&CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE)!=0;
    }
    // AE may still be writing a replacement world or using the output.
    // An empty wait list orders subsequent commands after all prior work.
    void barrier(cl_command_queue q) const {
        SAE_CL_CHECK(api.EnqueueBarrierWithWaitList(q,0,nullptr,nullptr));
    }
    cl_int wait(cl_command_queue q,cl_uint count,const cl_event* events) noexcept {
        auto status=api.WaitForEvents(count,events);
        // A failed wait itself need not mean that the commands finished.
        if (status!=CL_SUCCESS && status!=CL_EXEC_STATUS_ERROR_FOR_EVENTS_IN_WAIT_LIST) api.Finish(q);
        for (cl_uint i=0;i<count;++i) api.ReleaseEvent(events[i]);
        return status;
    }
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
            std::vector<cl_event>().swap(lane.events);
        }
    }
    // OpenCL buffers cannot be indexed via a table of host pointers. Place
    // just the visible regions and mip ranges in one reusable device buffer.
    const Atlas& atlas(Memory& mem,cl_command_queue q,const Asset& asset,const Plan& plan,Bindings& bindings) {
        auto levels=levelsFor(plan,bindings);
        for (auto i=atlases.begin();i!=atlases.end();++i) {
            if (i->revision!=asset.revision || i->path!=asset.path || i->keys!=bindings.keys) continue;
            if (!std::equal(levels.begin(),levels.end(),i->levels.begin(),i->levels.end(),
                            [](Levels want,Levels have){return have.covers(want);})) continue;
            atlases.splice(atlases.begin(),atlases,i);
            return atlases.front();
        }

        std::list<Atlas> pending(1);
        auto& entry=pending.front();
        entry.path=asset.path;
        entry.revision=asset.revision;
        entry.keys=bindings.keys;
        entry.levels=std::move(levels);
        std::vector<TextureSlice> slices;
        size_t bytes=0;
        for (size_t i=0;i<bindings.pages.size();++i) {
            bindings.resolve(i);
            auto& t=*bindings.pages[i];
            auto& slice=slices.emplace_back(t,entry.levels[bindings.streamed?i:0]);
            bytes=align16(bytes);
            entry.offsets.push_back(t.rgba.empty()?CL_ULONG_MAX:bytes);
            entry.pages.push_back(bindings.view(i,nullptr));
            bytes+=slice.header()+slice.bytes;
        }
        while (!atlases.empty() && (stats.textureBytes+bytes>budget || atlases.size()>=1024)) dropAtlas(mem);
        entry.pixels.reserve(mem,bytes);
        try {
            for (size_t i=0;i<slices.size();++i) {
                slices[i].upload(*bindings.pages[i],entry.pages[i],[&](size_t offset,const void* src,size_t n) {
                    SAE_CL_CHECK(api.EnqueueWriteBuffer(q,buffer(entry.pixels.data),CL_TRUE,entry.offsets[i]+offset,n,src,0,nullptr,nullptr));
                });
            }
        } catch (...) { entry.pixels.reset(mem);throw; }
        atlases.splice(atlases.begin(),pending);
        stats.textureBytes+=bytes;
        ++stats.uploads;
        return entry;
    }

    cl_int copy(cl_command_queue q,Image& image,void* src,int from,void* dst,int to,
                cl_event dependency,cl_event* result) {
        const auto& key=image.key;
        const size_t origin[3]={},region[3]={size_t(key.width)*16,size_t(key.height),1};
        return api.EnqueueCopyBufferRect(q,buffer(src),buffer(dst),origin,origin,region,from,0,to,0,
                                         dependency?1:0,dependency?&dependency:nullptr,result);
    }
    // Reserve space before dispatch so the optional cache write can share
    // the draw's single host wait. Never publish a failed frame.
    Image* reserveImage(Memory& mem,const FrameKey& key,std::unique_lock<std::mutex>& use) {
        size_t bytes=size_t(key.width)*16*key.height;
        if (bytes>budget) return nullptr;
        for (auto& image:images) if (image.key==key) {
            use=std::unique_lock(image.mutex,std::try_to_lock);
            if (use && image.valid) use.unlock();
            return use?&image:nullptr;
        }
        while (stats.frameBytes+bytes>budget || images.size()>=1024) {
            auto last=std::prev(images.end());
            use=std::unique_lock(last->mutex,std::try_to_lock);
            if (!use) return nullptr;
            if (last->pixels.size==bytes) {
                last->key=key;
                last->valid=false;
                images.splice(images.begin(),images,last);
                return &*last;
            }
            dropImage(mem,std::move(use));
        }
        try {
            auto& image=images.emplace_front();
            image.key=key;
            try { image.pixels.reserve(mem,bytes); }
            catch (...) { images.pop_front();throw; }
            stats.frameBytes+=bytes;
            use=std::unique_lock(image.mutex);
            return &image;
        } catch (const std::bad_alloc&) {}
        catch (const cl::Error&) {}
        return nullptr;
    }

    void draw(Memory& mem,cl_command_queue q,const Plan& plan,const Asset& asset,void* dst,int stride,
              const std::vector<PageView>& external,Bindings& bindings,const FrameKey* key,std::unique_lock<std::mutex>& lock) {
        std::unique_lock<std::mutex> laneUse,imageUse;
        auto& lane=acquire(laneUse);
        auto& packet=lane.packet;
        auto& scratch=lane.scratch;
        lane.atlas=nullptr;
        std::vector<PageView> pages;
        std::vector<cl_ulong> offsets;
        cl_mem texture=nullptr;
        if (!bindings.pages.empty()) {
            auto& entry=atlas(mem,q,asset,plan,bindings);
            lane.atlas=&entry;
            pages=entry.pages;
            offsets=entry.offsets;
            texture=buffer(entry.pixels.data);
        }
        for (auto page:external) {
            page.rgba=nullptr;
            page.windowed=true;
            pages.push_back(page);
        }
        auto d=packet.prepare(plan,bindings,pages,stride);
        // Append replacement worlds by device-to-device copies, retaining
        // their original row pitch. Empty checkouts stay transparent.
        size_t total=align16(packet.bytes.size())+pages.size()*sizeof(cl_ulong);
        for (auto& page:external) {
            if (!page.rgba || page.width<=0 || page.height<=0) {offsets.push_back(CL_ULONG_MAX);continue;}
            total=align16(total);
            offsets.push_back(total);
            total+=worldBytes(page);
        }
        d.offsets=packet.pack(offsets);
        scratch.reserve(mem,total);
        cl_mem data=buffer(scratch.data),output=buffer(dst);
        auto kernel=d.grouped?grouped:plain;
        SAE_CL_CHECK(api.SetKernelArg(kernel,0,sizeof(data),&data));
        SAE_CL_CHECK(api.SetKernelArg(kernel,1,sizeof(texture),&texture));
        SAE_CL_CHECK(api.SetKernelArg(kernel,2,sizeof(output),&output));
        SAE_CL_CHECK(api.SetKernelArg(kernel,3,sizeof(d),&d));
        // Odd layer bounds can force tiny work-groups. Dispatch complete
        // tiles and let the driver pick a supported local size.
        const size_t global[]={size_t(d.columns)*d.tileSize,size_t(plan.rows)*d.tileSize};
        lane.events.resize(external.size()+3);
        auto events=lane.events.data();
        auto* image=key?reserveImage(mem,*key,imageUse):nullptr;
        if (unordered(q)) barrier(q);
        SAE_CL_CHECK(api.EnqueueWriteBuffer(q,data,CL_FALSE,0,packet.bytes.size(),packet.bytes.data(),0,nullptr,events));
        cl_uint count=1;
        try {
            for (size_t i=0;i<external.size();++i) {
                auto at=offsets[bindings.pages.size()+i];
                if (at==CL_ULONG_MAX) continue;
                SAE_CL_CHECK(api.EnqueueCopyBuffer(q,buffer(external[i].rgba),data,0,at,worldBytes(external[i]),0,nullptr,events+count));
                ++count;
            }
            SAE_CL_CHECK(api.EnqueueNDRangeKernel(q,kernel,2,nullptr,global,nullptr,count,events,events+count));
            ++count;
        } catch (...) { wait(q,count,events);throw; }
        if (image && copy(q,*image,dst,stride,image->pixels.data,key->width*16,events[count-1],events+count)==CL_SUCCESS)
            ++count;
        else image=nullptr;

        bool retireAtlas=stats.textureBytes>budget,large=scratch.size>(64ull<<20);
        if (!retireAtlas && !large) lock.unlock();
        auto status=wait(q,count,events);
        if (image) image->valid=status==CL_SUCCESS;
        if (large) scratch.reset(mem);
        if (retireAtlas) {
            laneUse.unlock();
            dropAtlas(mem);
        }
        cl::check(status,"clWaitForEvents");
    }
    static size_t worldBytes(const PageView& page) {
        size_t row=size_t(page.width)*16;
        return (page.height-1)*(page.rowBytes?page.rowBytes:row)+row;
    }

public:
    OpenCL(cl::Api driver,cl_context context,cl_device_id device,size_t limit):api(std::move(driver)),budget(limit) {
        if (!context || !device) throw std::runtime_error("Missing OpenCL context or device");
        cl_device_fp_config fp{};
        SAE_CL_CHECK(api.GetDeviceInfo(device,CL_DEVICE_SINGLE_FP_CONFIG,sizeof(fp),&fp,nullptr));
        const char* source=kernelSource;
        cl_int status;
        cl_program program=api.CreateProgramWithSource(context,1,&source,nullptr,&status);
        SAE_CL_CHECK(status);
        std::unique_ptr<_cl_program,decltype(api.ReleaseProgram)> release(program,api.ReleaseProgram);
        std::string options="-cl-std=CL1.2 -DSAE_TILE_SIZE="+std::to_string(Plan::tileSize);
        if (fp&CL_FP_CORRECTLY_ROUNDED_DIVIDE_SQRT) options+=" -cl-fp32-correctly-rounded-divide-sqrt";
        status=api.BuildProgram(program,1,&device,options.c_str(),nullptr,nullptr);
        if (status!=CL_SUCCESS) {
            size_t bytes=0;
            api.GetProgramBuildInfo(program,device,CL_PROGRAM_BUILD_LOG,0,nullptr,&bytes);
            std::string log(bytes,'\0');
            if (bytes) api.GetProgramBuildInfo(program,device,CL_PROGRAM_BUILD_LOG,bytes,log.data(),nullptr);
            throw std::runtime_error("OpenCL build failed "+std::to_string(status)+" "+log);
        }
        plain=api.CreateKernel(program,"spineRasterPlain",&status);
        SAE_CL_CHECK(status);
        grouped=api.CreateKernel(program,"spineRasterGrouped",&status);
        if (status!=CL_SUCCESS) api.ReleaseKernel(plain);
        SAE_CL_CHECK(status);
    }
    ~OpenCL() override {
        api.ReleaseKernel(grouped);
        api.ReleaseKernel(plain);
    }
    bool restore(const FrameKey& key,void* dst,int stride,void* queue) override {
        if (!queue || !dst || stride<key.width*16) return false;
        std::unique_lock lock(mutex);
        for (auto i=images.begin();i!=images.end();++i) if (i->key==key) {
            std::unique_lock use(i->mutex);
            if (!i->valid) return false;
            images.splice(images.begin(),images,i);
            lock.unlock();
            auto q=static_cast<cl_command_queue>(queue);
            try {
                if (unordered(q)) barrier(q);
                cl_event done=nullptr;
                SAE_CL_CHECK(copy(q,*i,i->pixels.data,key.width*16,dst,stride,nullptr,&done));
                SAE_CL_CHECK(wait(q,1,&done));
            } catch (const cl::Error&) { i->valid=false;return false; }
            use.unlock();
            lock.lock();
            ++stats.hits;
            return true;
        }
        return false;
    }
    void render(Memory& mem,const Plan& plan,const Asset& asset,void* dst,int stride,void* queue,
                const FrameKey* key,const std::vector<PageView>& external) override {
        validateFrame(plan,dst,stride,key);
        if (!queue) throw std::invalid_argument("Missing OpenCL queue");
        auto q=static_cast<cl_command_queue>(queue);
        Bindings bindings(plan,asset.textures,external.size());
        std::unique_lock lock(mutex);
        try {
            draw(mem,q,plan,asset,dst,stride,external,bindings,key,lock);
            return;
        } catch (const DeviceFull&) {
        } catch (const cl::Error& error) {
            if (error.code!=CL_MEM_OBJECT_ALLOCATION_FAILURE && error.code!=CL_OUT_OF_RESOURCES &&
                error.code!=CL_OUT_OF_HOST_MEMORY && error.code!=CL_EXEC_STATUS_ERROR_FOR_EVENTS_IN_WAIT_LIST) throw;
        }
        if (!lock.owns_lock()) lock.lock();
        auto status=api.Finish(q);
        clear(mem);
        lock.unlock();
        SAE_CL_CHECK(status);
        const size_t origin[3]={};
        cpuFallback(plan,asset,external,[&](const PageView& page,unsigned char* pixels,size_t row) {
            const size_t region[]={row,size_t(page.height),1};
            SAE_CL_CHECK(api.EnqueueReadBufferRect(q,buffer(page.rgba),CL_TRUE,origin,origin,region,
                                                   page.rowBytes,0,row,0,pixels,0,nullptr,nullptr));
        },[&](const SaColor* pixels,int row) {
            const size_t region[]={size_t(row),size_t(plan.height),1};
            SAE_CL_CHECK(api.EnqueueWriteBufferRect(q,buffer(dst),CL_TRUE,origin,origin,region,
                                                    stride,0,row,0,pixels,0,nullptr,nullptr));
        });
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

std::unique_ptr<Renderer> cl::makeRenderer(Api api,cl_context context,cl_device_id device,size_t budget) {
    return std::make_unique<OpenCL>(std::move(api),context,device,budget);
}
std::unique_ptr<Renderer> makeOpenCL(void* context,void* device,size_t budget) {
    return cl::makeRenderer({},static_cast<cl_context>(context),static_cast<cl_device_id>(device),budget);
}
}
