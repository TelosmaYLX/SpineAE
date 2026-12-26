#include "driver.h"

namespace sae::gpu {
Driver::Driver() : module(LoadLibraryExW(L"nvcuda.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32)) {
    if (init(0)!=CUDA_SUCCESS) throw std::runtime_error("无法初始化 CUDA");
}
Driver::~Driver() { FreeLibrary(module); }
const Driver& Driver::get() {
    static const Driver driver;
    return driver;
}
void check(CUresult code,const char* call) {
    if (code==CUDA_SUCCESS) return;
    const char* name=nullptr;
    Driver::get().errorName(code,&name);
    throw std::runtime_error(std::string(call)+" "+(name?name:std::to_string(code)));
}
}
