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
    FrameKey key;
    Buffer pixels;
};

class OpenCL final : public Renderer {
    cl::Api api;
    cl_kernel kernel;
    size_t budget;
    // The effects can render on different host queues. Keep the mutable
    // kernel arguments, scratch buffer and both LRUs exclusive until completion.
    mutable std::mutex mutex;
    std::list<Atlas> atlases;
    std::list<Image> images;
    Packet packet;
    Buffer scratch;
    Metrics stats;

    void dropAtlas(Memory& mem) noexcept {
        auto& pixels=atlases.back().pixels;
        stats.textureBytes-=pixels.size;
        pixels.reset(mem);
        atlases.pop_back();
        ++stats.evictions;
    }
    void dropImage(Memory& mem) noexcept {
        auto& pixels=images.back().pixels;
        stats.frameBytes-=pixels.size;
        pixels.reset(mem);
        images.pop_back();
    }
    void clear(Memory& mem) noexcept {
        while (!atlases.empty()) dropAtlas(mem);
        while (!images.empty()) dropImage(mem);
        scratch.reset(mem);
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

    void copy(cl_command_queue q,const FrameKey& key,void* src,int from,void* dst,int to) {
        const size_t origin[3]={},region[3]={size_t(key.width)*16,size_t(key.height),1};
        SAE_CL_CHECK(api.EnqueueCopyBufferRect(q,buffer(src),buffer(dst),origin,origin,region,from,0,to,0,0,nullptr,nullptr));
        SAE_CL_CHECK(api.Finish(q));
    }
    void remember(Memory& mem,cl_command_queue q,const FrameKey& key,void* dst,int stride) {
        int pitch=key.width*16;
        size_t bytes=size_t(pitch)*key.height;
        if (bytes>budget) return;
        for (auto& image:images) if (image.key==key) return;
        while (stats.frameBytes+bytes>budget || images.size()>=1024) dropImage(mem);
        Buffer pixels;
        try {
            pixels.reserve(mem,bytes);
            copy(q,key,dst,stride,pixels.data,pitch);
            images.push_front({key,pixels});
            stats.frameBytes+=bytes;
        } catch (const std::bad_alloc&) { pixels.reset(mem); }
        catch (const cl::Error&) { pixels.reset(mem); }
    }

    void draw(Memory& mem,cl_command_queue q,const Plan& plan,const Asset& asset,void* dst,int stride,
              const std::vector<PageView>& external) {
        Bindings bindings(plan,asset.textures,external.size());
        std::vector<PageView> pages;
        std::vector<cl_ulong> offsets;
        cl_mem texture=nullptr;
        if (!bindings.pages.empty()) {
            auto& entry=atlas(mem,q,asset,plan,bindings);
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
        SAE_CL_CHECK(api.EnqueueWriteBuffer(q,data,CL_TRUE,0,packet.bytes.size(),packet.bytes.data(),0,nullptr,nullptr));
        for (size_t i=0;i<external.size();++i) {
            auto at=offsets[bindings.pages.size()+i];
            if (at!=CL_ULONG_MAX)
                SAE_CL_CHECK(api.EnqueueCopyBuffer(q,buffer(external[i].rgba),data,0,at,worldBytes(external[i]),0,nullptr,nullptr));
        }
        if (!external.empty()) SAE_CL_CHECK(api.Finish(q));
        SAE_CL_CHECK(api.SetKernelArg(kernel,0,sizeof(data),&data));
        SAE_CL_CHECK(api.SetKernelArg(kernel,1,sizeof(texture),&texture));
        SAE_CL_CHECK(api.SetKernelArg(kernel,2,sizeof(output),&output));
        SAE_CL_CHECK(api.SetKernelArg(kernel,3,sizeof(d),&d));
        const size_t global[]={size_t(d.width),size_t(d.height)};
        SAE_CL_CHECK(api.EnqueueNDRangeKernel(q,kernel,2,nullptr,global,nullptr,0,nullptr,nullptr));
        SAE_CL_CHECK(api.Finish(q));
        if (scratch.size>(64ull<<20)) scratch.reset(mem);
        if (stats.textureBytes>budget) dropAtlas(mem);
    }
    static size_t worldBytes(const PageView& page) {
        size_t row=size_t(page.width)*16;
        return (page.height-1)*(page.rowBytes?page.rowBytes:row)+row;
    }

public:
    OpenCL(cl_context context,cl_device_id device,size_t limit):budget(limit) {
        if (!context || !device) throw std::runtime_error("Missing OpenCL context or device");
        cl_device_fp_config fp{};
        SAE_CL_CHECK(api.GetDeviceInfo(device,CL_DEVICE_SINGLE_FP_CONFIG,sizeof(fp),&fp,nullptr));
        const char* source=kernelSource;
        cl_int status;
        cl_program program=api.CreateProgramWithSource(context,1,&source,nullptr,&status);
        SAE_CL_CHECK(status);
        std::unique_ptr<_cl_program,decltype(api.ReleaseProgram)> release(program,api.ReleaseProgram);
        const char* options=(fp&CL_FP_CORRECTLY_ROUNDED_DIVIDE_SQRT)?
            "-cl-std=CL1.2 -cl-fp32-correctly-rounded-divide-sqrt":"-cl-std=CL1.2";
        status=api.BuildProgram(program,1,&device,options,nullptr,nullptr);
        if (status!=CL_SUCCESS) {
            size_t bytes=0;
            api.GetProgramBuildInfo(program,device,CL_PROGRAM_BUILD_LOG,0,nullptr,&bytes);
            std::string log(bytes,'\0');
            if (bytes) api.GetProgramBuildInfo(program,device,CL_PROGRAM_BUILD_LOG,bytes,log.data(),nullptr);
            throw std::runtime_error("OpenCL build failed "+std::to_string(status)+" "+log);
        }
        kernel=api.CreateKernel(program,"spineRaster",&status);
        SAE_CL_CHECK(status);
    }
    ~OpenCL() override { api.ReleaseKernel(kernel); }
    bool restore(const FrameKey& key,void* dst,int stride,void* queue) override {
        if (!queue || !dst || stride<key.width*16) return false;
        std::lock_guard lock(mutex);
        for (auto i=images.begin();i!=images.end();++i) if (i->key==key) {
            try { copy(static_cast<cl_command_queue>(queue),key,i->pixels.data,key.width*16,dst,stride); }
            catch (const cl::Error&) { return false; }
            images.splice(images.begin(),images,i);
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
        std::unique_lock lock(mutex);
        try {
            draw(mem,q,plan,asset,dst,stride,external);
            if (key) remember(mem,q,*key,dst,stride);
            return;
        } catch (const DeviceFull&) {
        } catch (const cl::Error& error) {
            api.Finish(q);
            if (error.code!=CL_MEM_OBJECT_ALLOCATION_FAILURE && error.code!=CL_OUT_OF_RESOURCES &&
                error.code!=CL_OUT_OF_HOST_MEMORY) throw;
        }
        clear(mem);
        lock.unlock();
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
        result.scratchBytes=scratch.size;
        return result;
    }
    void purge(Memory& mem) noexcept override {
        std::lock_guard lock(mutex);
        clear(mem);
    }
};
}

std::unique_ptr<Renderer> makeOpenCL(void* context,void* device,size_t budget) {
    return std::make_unique<OpenCL>(static_cast<cl_context>(context),static_cast<cl_device_id>(device),budget);
}
}
