#include "../packed.h"
#include "api.h"
#include "raster.cl.inc"

namespace sae::gpu {
namespace {
cl_mem buffer(const void* p) { return static_cast<cl_mem>(const_cast<void*>(p)); }

class OpenCL final : public PackedRenderer {
    cl::Api api;
    cl_kernel plain,grouped;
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
    cl_int copy(cl_command_queue q,int width,int height,void* src,int from,void* dst,int to,
                cl_event dependency,cl_event* result) {
        const size_t origin[3]={},region[3]={size_t(width)*16,size_t(height),1};
        return api.EnqueueCopyBufferRect(q,buffer(src),buffer(dst),origin,origin,region,from,0,to,0,
                                         dependency?1:0,dependency?&dependency:nullptr,result);
    }
    void upload(Memory&,void* queue,Buffer atlas,const std::vector<Transfer>& writes) override {
        auto q=static_cast<cl_command_queue>(queue);
        for (auto& w:writes)
            SAE_CL_CHECK(api.EnqueueWriteBuffer(q,buffer(atlas.data),CL_TRUE,w.offset,w.bytes,w.src,0,nullptr,nullptr));
    }
    bool execute(Memory&,void* queue,const Batch& batch,std::unique_lock<std::mutex>* parallel) override {
        auto q=static_cast<cl_command_queue>(queue);
        auto& d=batch.d;
        cl_mem data=buffer(batch.scratch),output=buffer(batch.dst),texture=buffer(batch.atlas);
        auto kernel=d.grouped?grouped:plain;
        SAE_CL_CHECK(api.SetKernelArg(kernel,0,sizeof(data),&data));
        SAE_CL_CHECK(api.SetKernelArg(kernel,1,sizeof(texture),&texture));
        SAE_CL_CHECK(api.SetKernelArg(kernel,2,sizeof(output),&output));
        SAE_CL_CHECK(api.SetKernelArg(kernel,3,sizeof(d),&d));
        const size_t global[]={size_t(d.columns)*d.tileSize,(size_t(d.height)+d.tileSize-1)/d.tileSize*d.tileSize};
        std::vector<cl_event> pending(batch.worlds.size()+3);
        auto events=pending.data();
        if (unordered(q)) barrier(q);
        auto& bytes=batch.packet.bytes;
        SAE_CL_CHECK(api.EnqueueWriteBuffer(q,data,CL_FALSE,0,bytes.size(),bytes.data(),0,nullptr,events));
        cl_uint count=1;
        try {
            for (auto& w:batch.worlds) {
                SAE_CL_CHECK(api.EnqueueCopyBuffer(q,buffer(w.src),data,0,w.offset,w.bytes,0,nullptr,events+count));
                ++count;
            }
            SAE_CL_CHECK(api.EnqueueNDRangeKernel(q,kernel,2,nullptr,global,nullptr,count,events,events+count));
            ++count;
        } catch (...) { wait(q,count,events);throw; }
        bool copied=batch.cache && copy(q,d.width,d.height,batch.dst,d.stride,batch.cache,d.width*16,
                                        events[count-1],events+count)==CL_SUCCESS;
        if (copied) ++count;
        if (parallel) parallel->unlock();
        SAE_CL_CHECK(wait(q,count,events));
        return copied;
    }
    bool read(void* queue,const CachedImage& image,void* dst,int stride) override {
        auto q=static_cast<cl_command_queue>(queue);
        const auto& key=image.key;
        try {
            if (unordered(q)) barrier(q);
            cl_event done=nullptr;
            SAE_CL_CHECK(copy(q,key.width,key.height,image.pixels.data,key.width*16,dst,stride,nullptr,&done));
            SAE_CL_CHECK(wait(q,1,&done));
            return true;
        } catch (const cl::Error&) {return false;}
    }
public:
    OpenCL(cl::Api driver,cl_context context,cl_device_id device,size_t limit):PackedRenderer(limit),api(std::move(driver)) {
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
    void render(Memory& mem,const Plan& plan,const Asset& asset,void* dst,int stride,void* queue,
                const FrameKey* key,const std::vector<PageView>& external) override {
        if (!queue) throw std::invalid_argument("Missing OpenCL queue");
        auto q=static_cast<cl_command_queue>(queue);
        try {
            draw(mem,plan,asset,dst,stride,q,key,external);
            return;
        } catch (const DeviceFull&) {
        } catch (const cl::Error& error) {
            if (error.code!=CL_MEM_OBJECT_ALLOCATION_FAILURE && error.code!=CL_OUT_OF_RESOURCES &&
                error.code!=CL_OUT_OF_HOST_MEMORY && error.code!=CL_EXEC_STATUS_ERROR_FOR_EVENTS_IN_WAIT_LIST) throw;
        }
        auto status=api.Finish(q);
        purge(mem);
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
};
}

std::unique_ptr<Renderer> cl::makeRenderer(Api api,cl_context context,cl_device_id device,size_t budget) {
    return std::make_unique<OpenCL>(std::move(api),context,device,budget);
}
std::unique_ptr<Renderer> makeOpenCL(void* context,void* device,size_t budget) {
    return cl::makeRenderer({},static_cast<cl_context>(context),static_cast<cl_device_id>(device),budget);
}
}
