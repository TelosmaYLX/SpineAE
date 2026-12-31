#include "effect/effect.h"
#include "sae/gpu.h"
#include "AE_EffectPixelFormat.h"
#include <cstring>
#include <map>
#include <mutex>

namespace sae::ae::effect {
namespace {
// Both effects use AE's device allocator. Only share allocations within
// the same host, framework, device and context. The queue may change per render.
using DeviceKey=std::tuple<SPBasicSuite*,A_u_long,void*,PF_GPU_Framework,void*>;
std::mutex devicesMutex;
std::map<DeviceKey,std::weak_ptr<gpu::Renderer>> devices;
struct Device {
    DeviceKey key;
    std::shared_ptr<gpu::Renderer> renderer;
};

// Metal has no contextPV. Its MTLDevice owns the resources, and AE supplies
// the current MTLCommandQueue separately on each render.
DeviceKey deviceKey(PF_InData& in,A_u_long index,const PF_GPUDeviceInfo& info) {
    auto context=info.device_framework==PF_GPU_Framework_METAL?nullptr:info.contextPV;
    return {in.pica_basicP,index,context,info.device_framework,info.devicePV};
}

bool available(PF_GPU_Framework framework,const PF_GPUDeviceInfo& info) {
    if (!info.compatibleB || info.device_framework!=framework) return false;
    switch (framework) {
    case PF_GPU_Framework_CUDA: return true; // The default CUDA stream may be null.
    case PF_GPU_Framework_OPENCL: return info.contextPV && info.devicePV && info.command_queuePV;
    case PF_GPU_Framework_METAL: return info.devicePV && info.command_queuePV;
    default: return false;
    }
}

class HostMemory final : public gpu::Memory {
    PF_ProgPtr ref;
    A_u_long index;
public:
    Suite<PF_GPUDeviceSuite1> devices;
    HostMemory(PF_InData& in,A_u_long i) : ref(in.effect_ref),index(i),
        devices(in.pica_basicP,kPFGPUDeviceSuite,kPFGPUDeviceSuiteVersion1) {}
    void* allocate(size_t bytes) override {
        void* p=nullptr;
        if (devices->AllocateDeviceMemory(ref,index,bytes,&p) || !p) throw std::bad_alloc();
        return p;
    }
    void release(void* p) noexcept override { devices->FreeDeviceMemory(ref,index,p); }
#ifdef SAE_METAL_ENABLED
    void* allocateHost(size_t bytes) override {
        void* p=nullptr;
        if (devices->AllocateHostMemory(ref,index,bytes,&p) || !p) throw std::bad_alloc();
        return p;
    }
    void releaseHost(void* p) noexcept override { devices->FreeHostMemory(ref,index,p); }
#endif
};
}

void gpuSetup(PF_InData& in,PF_OutData& out,PF_GPUDeviceSetupExtra& extra) {
    out.out_flags2=0;
    extra.output->gpu_data=nullptr;
    auto framework=extra.input->what_gpu;
    Suite<PF_GPUDeviceSuite1> api(in.pica_basicP,kPFGPUDeviceSuite,kPFGPUDeviceSuiteVersion1,true);
    if (!api) return;
    try {
        PF_GPUDeviceInfo info{};
        SAE_CHECK(api->GetDeviceInfo(in.effect_ref,extra.input->device_index,&info));
        if (!available(framework,info)) return;
        auto handle=std::make_unique<Device>();
        handle->key=deviceKey(in,extra.input->device_index,info);
        std::lock_guard guard(devicesMutex);
        auto cached=devices.find(handle->key);
        if (cached!=devices.end()) handle->renderer=cached->second.lock();
        if (!handle->renderer) {
            switch (framework) {
#ifdef SAE_CUDA_ENABLED
            case PF_GPU_Framework_CUDA:
                handle->renderer=std::make_shared<gpu::Cuda>(gpu::Renderer::defaultBudget,info.contextPV);
                break;
#endif
#ifdef SAE_OPENCL_ENABLED
            case PF_GPU_Framework_OPENCL:
                handle->renderer=gpu::makeOpenCL(info.contextPV,info.devicePV);
                break;
#endif
#ifdef SAE_METAL_ENABLED
            case PF_GPU_Framework_METAL:
                handle->renderer=gpu::makeMetal(info.devicePV);
                break;
#endif
            default: return;
            }
            if (!handle->renderer) return;
            if (info.contextPV || framework==PF_GPU_Framework_METAL) devices[handle->key]=handle->renderer;
        }
        extra.output->gpu_data=handle.release();
        out.out_flags2=PF_OutFlag2_SUPPORTS_GPU_RENDER_F32;
    } catch (const std::runtime_error&) {
        // A device that cannot load the kernel is left to AE's CPU path.
    }
}

void gpuSetdown(PF_InData& in,PF_GPUDeviceSetdownExtra& extra) {
    if (!extra.input->gpu_data) return;
    std::unique_ptr<Device> handle(static_cast<Device*>(extra.input->gpu_data));
    HostMemory memory(in,extra.input->device_index);
    {
        std::lock_guard guard(devicesMutex);
        if (handle->renderer.use_count()>1) {handle.reset();return;}
        devices.erase(handle->key);
    }
    handle->renderer->purge(memory);
}

void gpuRender(PF_InData& in,PF_SmartRenderExtra& extra) {
    auto& f=*static_cast<Frame*>(extra.input->pre_render_data);
    auto* handle=static_cast<const Device*>(extra.input->gpu_data);
    auto* device=handle?handle->renderer.get():nullptr;
    if (!device) throw std::runtime_error(tr("没有可用的 GPU 上下文","No GPU context"));
    Suite<PF_WorldSuite2> worlds(in.pica_basicP,kPFWorldSuite,kPFWorldSuiteVersion2);
    HostMemory memory(in,extra.input->device_index);
    PF_GPUDeviceInfo info{};
    SAE_CHECK(memory.devices->GetDeviceInfo(in.effect_ref,extra.input->device_index,&info));
    if (!available(extra.input->what_gpu,info) || deviceKey(in,extra.input->device_index,info)!=handle->key)
        throw std::runtime_error(tr("GPU 设备不可用","GPU device unavailable"));
    std::vector<SlotTexture> replacements;
    std::vector<PageView> external;
    struct Checkins {
        PF_SmartRenderExtra& extra;
        PF_ProgPtr ref;
        std::vector<int> ids;
        ~Checkins() {
            for (int id:ids) extra.cb->checkin_layer_pixels(ref,id);
        }
    } checkins{extra,in.effect_ref,{}};
    if (!f.checkedOut.empty()) {
        replacements.reserve(f.checkedOut.size());
        external.reserve(f.checkedOut.size());
        for (const auto& lc:f.checkedOut) {
            PageView pv{};
            pv.pma=0;
            pv.lockAlpha=true;
            pv.windowed=true;
            pv.refWidth=lc.refWidth;
            pv.refHeight=lc.refHeight;
            if (!lc.empty) {
                PF_EffectWorld* lw=nullptr;
                auto err=extra.cb->checkout_layer_pixels(in.effect_ref,lc.checkoutId,&lw);
                if (!err && lw) {
                    checkins.ids.push_back(lc.checkoutId);
                    if (lw->width>0 && lw->height>0) {
                    PF_PixelFormat lfmt{};
                    SAE_CHECK(worlds->PF_GetPixelFormat(lw,&lfmt));
                    if (lfmt!=PF_PixelFormat_GPU_BGRA128)
                        throw std::runtime_error(tr("GPU 替换图层像素格式不支持","Unsupported GPU replacement layer pixel format"));
                    void* lptr=nullptr;
                    SAE_CHECK(memory.devices->GetGPUWorldData(in.effect_ref,lw,&lptr));
                    if (lptr) {
                        pv.rgba=static_cast<const unsigned char*>(lptr);
                        pv.width=lw->width;
                        pv.height=lw->height;
                        pv.rowBytes=lw->rowbytes;
                        pv.originX=lw->origin_x;
                        pv.originY=lw->origin_y;
                        pv.format=SA_PIXEL_AE_BGRA32F;
                    }
                    }
                }
            }
            int extIdx=int(external.size());
            external.push_back(pv);
            replacements.push_back({lc.slot,extIdx,std::max(1,int(std::ceil(lc.refWidth))),std::max(1,int(std::ceil(lc.refHeight)))});
        }
    }
    PF_EffectWorld* w=nullptr;
    SAE_CHECK(extra.cb->checkout_output(in.effect_ref,&w));
    if (!w || !w->width || !w->height) return;
    PF_PixelFormat format{};
    SAE_CHECK(worlds->PF_GetPixelFormat(w,&format));
    if (format!=PF_PixelFormat_GPU_BGRA128) throw std::runtime_error(tr("GPU 像素格式不支持","Unsupported GPU pixel format"));
    void* dst=nullptr;
    SAE_CHECK(memory.devices->GetGPUWorldData(in.effect_ref,w,&dst));
    gpu::FrameKey key{{},w->origin_x,w->origin_y,w->width,w->height};
    if (f.cacheKey) {
        static_assert(sizeof(key.state)==sizeof(AEGP_GUID));
        std::memcpy(key.state.data(),&*f.cacheKey,sizeof(AEGP_GUID));
        if (f.options.band && extra.input->bitdepth<32)
            key.state[3]^=uint32_t(extra.input->bitdepth)*0x9e3779b9u;
        if (device->restore(key,dst,w->rowbytes,info.command_queuePV)) return;
    }
    auto plan=prepare(f,w->width,w->height,w->origin_x,w->origin_y,replacements);
    if (plan.settings.band && extra.input->bitdepth<32)
        plan.settings.quantum=extra.input->bitdepth==8?1.f/255:1.f/32768;
    device->render(memory,plan,f.textures(),dst,w->rowbytes,info.command_queuePV,f.retainPixels()?&key:nullptr,external);
}
}
