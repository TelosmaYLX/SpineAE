#include "gpu_cases.h"
#include "api.h"
#include <algorithm>
#include <cstring>
#include <set>

namespace {
struct TestApi : cl::Api {
#define TEST_CL_FN(name) decltype(&::cl##name) name=symbol<decltype(&::cl##name)>("cl" #name)
    TEST_CL_FN(GetPlatformIDs);
    TEST_CL_FN(GetDeviceIDs);
    TEST_CL_FN(CreateContext);
    TEST_CL_FN(ReleaseContext);
    TEST_CL_FN(CreateCommandQueue);
    TEST_CL_FN(ReleaseCommandQueue);
    TEST_CL_FN(CreateBuffer);
    TEST_CL_FN(ReleaseMemObject);
    TEST_CL_FN(EnqueueReadBuffer);
#undef TEST_CL_FN
};
struct Context : Memory {
    const TestApi& api;
    cl_context ctx;
    cl_command_queue queue;
    std::set<cl_mem> blocks;

    Context(const TestApi& api,cl_device_id device):api(api) {
        cl_int err;
        ctx=api.CreateContext(nullptr,1,&device,nullptr,nullptr,&err);
        SAE_CL_CHECK(err);
        queue=api.CreateCommandQueue(ctx,device,0,&err);
        SAE_CL_CHECK(err);
    }
    ~Context() {
        for (auto p:blocks) api.ReleaseMemObject(p);
        api.ReleaseCommandQueue(queue);
        api.ReleaseContext(ctx);
    }
    void* allocate(size_t bytes) override {
        cl_int err;
        auto p=api.CreateBuffer(ctx,CL_MEM_READ_WRITE,bytes,nullptr,&err);
        SAE_CL_CHECK(err);
        blocks.insert(p);
        return p;
    }
    void release(void* address) noexcept override {
        auto p=static_cast<cl_mem>(address);
        if (blocks.erase(p)!=1 || api.ReleaseMemObject(p)!=CL_SUCCESS) std::terminate();
    }
    void upload(void* dst,const void* src,size_t n) {
        SAE_CL_CHECK(api.EnqueueWriteBuffer(queue,static_cast<cl_mem>(dst),CL_TRUE,0,n,src,0,nullptr,nullptr));
    }
    void download(void* dst,void* src,size_t n) {
        SAE_CL_CHECK(api.EnqueueReadBuffer(queue,static_cast<cl_mem>(src),CL_TRUE,0,n,dst,0,nullptr,nullptr));
    }
};

void compare(Renderer& renderer,Context& ctx,const Source& source,const Plan& plan,int repeat) {
    const int w=plan.width,h=plan.height,pitch=w+3;
    std::vector<SaColor> cpu(size_t(w)*h),gpu(size_t(pitch)*h,{-9,-9,-9,-9});
    size_t bytes=gpu.size()*sizeof(SaColor);
    auto dst=ctx.allocate(bytes);
    ctx.upload(dst,gpu.data(),bytes);
    for (int i=0;i<repeat;++i) renderer.render(ctx,plan,source.asset(),dst,pitch*16,ctx.queue);
    CHECK(renderer.metrics().scratchBytes>0); // A fallback must not pass as an OpenCL draw.
    ctx.download(gpu.data(),dst,bytes);
    ctx.release(dst);
    renderCpu(plan,source.asset().textures,{cpu.data(),w,h,w*16,Format::rgba32f});
    float peak=0;
    for (int y=0;y<h;++y) {
        for (int x=0;x<w;++x) {
            auto a=cpu[y*w+x],b=gpu[y*pitch+x];
            for (float e:{a.r-b.b,a.g-b.g,a.b-b.r,a.a-b.a}) {
                CHECK(std::isfinite(e));
                peak=std::max(peak,std::abs(e));
            }
        }
        for (int x=w;x<pitch;++x) CHECK(gpu[y*pitch+x].a==-9);
    }
    std::cout<<w<<"x"<<h<<" AA"<<plan.settings.samples<<" peak="<<peak<<std::endl;
    CHECK(peak<=2e-5f);
}

void cachedFrame(Renderer& renderer,Context& ctx,cl_device_id device) {
    auto source=std::make_shared<Source>(fixture());
    auto player=source->checkout();
    auto frame=player.sample(Timeline(source->rig(),{}),0);
    constexpr int w=39,h=27;
    Plan plan(w,h);
    plan.add(frame,fit(measure(frame),w,h));
    plan.bin();
    FrameKey key{{1,2,3,4},-1,8,w,h};
    auto a=ctx.allocate((w+2)*h*16),b=ctx.allocate(w*h*16);
    CHECK(!renderer.restore(key,a,(w+2)*16,ctx.queue));
    renderer.render(ctx,plan,source->asset(),a,(w+2)*16,ctx.queue,&key);
    cl_int status;
    auto second=ctx.api.CreateCommandQueue(ctx.ctx,device,0,&status);
    SAE_CL_CHECK(status);
    CHECK(renderer.restore(key,b,w*16,second));
    SAE_CL_CHECK(ctx.api.ReleaseCommandQueue(second));
    ++key.x;
    CHECK(!renderer.restore(key,b,w*16,ctx.queue));
    CHECK(renderer.metrics().hits==1 && renderer.metrics().frameBytes==w*h*16);
    std::vector<SaColor> original((w+2)*h),restored(w*h);
    ctx.download(original.data(),a,original.size()*16);
    ctx.download(restored.data(),b,restored.size()*16);
    for (int y=0;y<h;++y) CHECK(!std::memcmp(&original[y*(w+2)],&restored[y*w],w*16));
    CHECK(restored[h/2*w+w/2].a>0);
    ctx.release(a);
    ctx.release(b);
    renderer.purge(ctx);
    CHECK(ctx.blocks.empty());
}

void exercise(const TestApi& api,cl_device_id device,const fs::path& root) {
    char name[512]{};
    SAE_CL_CHECK(api.GetDeviceInfo(device,CL_DEVICE_NAME,sizeof(name),name,nullptr));
    std::cout<<"OpenCL "<<name<<std::endl;
    Context ctx(api,device);
    auto renderer=makeOpenCL(ctx.ctx,device);
    externalTextures(ctx,*renderer);
    streamedLevels(ctx,*renderer);
    mipmaps(ctx,*renderer);
    blends(ctx,*renderer);
    cachedFrame(*renderer,ctx,device);
    Plan empty(19,17);
    empty.bin();
    compare(*renderer,ctx,Source(fixture()),empty,1);
    if (!root.empty()) {
        size_t before=renderer->metrics().uploads;
        samples(ctx,*renderer,openSource(root/L"3.8/spineboy__export/spineboy-pro.skel"),
                openSource(root/L"4.2/spineboy__export/spineboy-pro.skel"));
        CHECK(renderer->metrics().uploads==before+2);
    }
    renderer->purge(ctx);
    CHECK(ctx.blocks.empty());
}
}

int wmain(int argc,wchar_t** argv) {
    std::unique_ptr<TestApi> api;
    try { api=std::make_unique<TestApi>(); }
    catch (const std::exception& e) { std::cerr<<e.what()<<'\n';return 77; }
    int tested=0;
    auto result=runTest([&]{
        cl_uint count=0;
        auto err=api->GetPlatformIDs(0,nullptr,&count);
        if (err==-1001) return; // CL_PLATFORM_NOT_FOUND_KHR
        SAE_CL_CHECK(err);
        if (!count) return;
        std::vector<cl_platform_id> platforms(count);
        SAE_CL_CHECK(api->GetPlatformIDs(count,platforms.data(),nullptr));
        for (auto platform:platforms) {
            err=api->GetDeviceIDs(platform,CL_DEVICE_TYPE_GPU,0,nullptr,&count);
            if (err==CL_DEVICE_NOT_FOUND) continue;
            SAE_CL_CHECK(err);
            std::vector<cl_device_id> devices(count);
            SAE_CL_CHECK(api->GetDeviceIDs(platform,CL_DEVICE_TYPE_GPU,count,devices.data(),nullptr));
            for (auto device:devices) {
                exercise(*api,device,argc>1?argv[1]:L"");
                ++tested;
            }
        }
    });
    return (result || tested)?result:77;
}
