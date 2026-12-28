#pragma once
#include "sae/gpu.h"
#include <windows.h>
#define CL_TARGET_OPENCL_VERSION 120
#include <CL/cl.h>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace sae::gpu::cl {
// No import library. Loading the effect on CUDA and CPU machines must not
// require a working OpenCL installation.
class Api {
    std::unique_ptr<std::remove_pointer_t<HMODULE>,decltype(&FreeLibrary)> module{
        LoadLibraryExW(L"OpenCL.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32),FreeLibrary};
protected:
    template<class F> F symbol(const char* name) {
        auto p=module?GetProcAddress(module.get(),name):nullptr;
        if (!p) throw std::runtime_error(std::string("Missing OpenCL entry point ")+name);
        return reinterpret_cast<F>(p);
    }
public:
#define SAE_CL_FN(name) decltype(&::cl##name) name=symbol<decltype(&::cl##name)>("cl" #name)
    SAE_CL_FN(GetDeviceInfo);
    SAE_CL_FN(GetCommandQueueInfo);
    SAE_CL_FN(GetEventInfo);
    SAE_CL_FN(WaitForEvents);
    SAE_CL_FN(ReleaseEvent);
    SAE_CL_FN(CreateProgramWithSource);
    SAE_CL_FN(BuildProgram);
    SAE_CL_FN(GetProgramBuildInfo);
    SAE_CL_FN(ReleaseProgram);
    SAE_CL_FN(CreateKernel);
    SAE_CL_FN(ReleaseKernel);
    SAE_CL_FN(SetKernelArg);
    SAE_CL_FN(EnqueueBarrierWithWaitList);
    SAE_CL_FN(EnqueueNDRangeKernel);
    SAE_CL_FN(EnqueueWriteBuffer);
    SAE_CL_FN(EnqueueCopyBuffer);
    SAE_CL_FN(EnqueueCopyBufferRect);
    SAE_CL_FN(EnqueueReadBufferRect);
    SAE_CL_FN(EnqueueWriteBufferRect);
    SAE_CL_FN(Flush);
    SAE_CL_FN(Finish);
#undef SAE_CL_FN
};
std::unique_ptr<Renderer> makeRenderer(Api api,cl_context context,cl_device_id device,size_t budget=Renderer::defaultBudget);

struct Error : std::runtime_error {
    cl_int code;
    Error(cl_int code,const char* call):std::runtime_error(std::string(call)+" "+std::to_string(code)),code(code) {}
};
inline void check(cl_int code,const char* call) {
    if (code!=CL_SUCCESS) throw Error(code,call);
}
#define SAE_CL_CHECK(call) ::sae::gpu::cl::check((call),#call)
}
