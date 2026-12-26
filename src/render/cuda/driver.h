#pragma once
#include <windows.h>
#include <cuda.h>
#include <stdexcept>
#include <string>

namespace sae::gpu {
void check(CUresult code,const char* call);
#define CUDA_CHECK(call) ::sae::gpu::check((call),#call)
// No import library: a CPU-only render node can load the same effect without an NVIDIA driver.
class Driver {
    HMODULE module;
    template<class F> F symbol(const char* name) {
        auto p=GetProcAddress(module,name);
        if (!p) throw std::runtime_error(std::string("缺少 CUDA 接口 ")+name);
        return reinterpret_cast<F>(p);
    }
    Driver();
public:
    ~Driver();
    Driver(const Driver&)=delete;
    static const Driver& get();
#define SAE_CUDA_FN(field,fn) decltype(&::fn) field=symbol<decltype(&::fn)>(#fn)
    SAE_CUDA_FN(init,cuInit);
    SAE_CUDA_FN(errorName,cuGetErrorName);
    SAE_CUDA_FN(moduleLoad,cuModuleLoadData);
    SAE_CUDA_FN(moduleUnload,cuModuleUnload);
    SAE_CUDA_FN(function,cuModuleGetFunction);
    SAE_CUDA_FN(launch,cuLaunchKernel);
    SAE_CUDA_FN(sync,cuStreamSynchronize);
    SAE_CUDA_FN(streamCreate,cuStreamCreate);
    SAE_CUDA_FN(streamDestroy,cuStreamDestroy_v2);
    SAE_CUDA_FN(eventCreate,cuEventCreate);
    SAE_CUDA_FN(eventDestroy,cuEventDestroy_v2);
    SAE_CUDA_FN(record,cuEventRecord);
    SAE_CUDA_FN(query,cuEventQuery);
    SAE_CUDA_FN(wait,cuEventSynchronize);
    SAE_CUDA_FN(depend,cuStreamWaitEvent);
    SAE_CUDA_FN(uploadAsync,cuMemcpyHtoDAsync_v2);
    SAE_CUDA_FN(pin,cuMemAllocHost_v2);
    SAE_CUDA_FN(unpin,cuMemFreeHost);
    SAE_CUDA_FN(memoryInfo,cuMemGetInfo_v2);
    SAE_CUDA_FN(upload,cuMemcpyHtoD_v2);
    SAE_CUDA_FN(copy2D,cuMemcpy2DAsync_v2);
    SAE_CUDA_FN(deviceGet,cuDeviceGet);
    SAE_CUDA_FN(contextRetain,cuDevicePrimaryCtxRetain);
    SAE_CUDA_FN(contextRelease,cuDevicePrimaryCtxRelease_v2);
    SAE_CUDA_FN(push,cuCtxPushCurrent_v2);
    SAE_CUDA_FN(pop,cuCtxPopCurrent_v2);
    SAE_CUDA_FN(alloc,cuMemAlloc_v2);
    SAE_CUDA_FN(free,cuMemFree_v2);
    SAE_CUDA_FN(download,cuMemcpyDtoH_v2);
#undef SAE_CUDA_FN
};
}
