#include "gpu_cases.h"
#include "api.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <future>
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
    TEST_CL_FN(CreateUserEvent);
    TEST_CL_FN(SetUserEventStatus);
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
    size_t allocations=0;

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
        ++allocations;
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
    comparePadded(ctx,plan,source.asset(),[&](void* dst,int stride) {
        auto draw=[&] {renderer.render(ctx,plan,source.asset(),dst,stride,ctx.queue);};
        if (repeat>2) {
            draw();
            SAE_CL_CHECK(ctx.api.Finish(ctx.queue));
            auto start=std::chrono::steady_clock::now();
            for (int i=0;i<repeat;++i) draw();
            SAE_CL_CHECK(ctx.api.Finish(ctx.queue));
            auto elapsed=std::chrono::steady_clock::now()-start;
            std::cout<<"OpenCL_ms="<<std::chrono::duration<double,std::milli>(elapsed).count()/repeat<<" ";
        } else for (int i=0;i<repeat;++i) draw();
        CHECK(renderer.metrics().scratchBytes>0); // A fallback must not pass as an OpenCL draw.
    });
}

void multipleQueues(Context& ctx,cl_device_id device) {
    cl_int status;
    auto second=ctx.api.CreateCommandQueue(ctx.ctx,device,0,&status);
    SAE_CL_CHECK(status);
    auto make=[&](size_t budget){return makeOpenCL(ctx.ctx,device,budget);};
    allocationPressure(ctx,make);
    cachedFrame(ctx,second,make,[&](void* queue) {
        auto gate=ctx.api.CreateUserEvent(ctx.ctx,&status);
        SAE_CL_CHECK(status);
        SAE_CL_CHECK(ctx.api.EnqueueBarrierWithWaitList(static_cast<cl_command_queue>(queue),1,&gate,nullptr));
        return [&,gate] {
            if (ctx.api.SetUserEventStatus(gate,CL_COMPLETE)!=CL_SUCCESS ||
                ctx.api.ReleaseEvent(gate)!=CL_SUCCESS) std::terminate();
        };
    });
    concurrentAtlas(ctx,second,make);
    SAE_CL_CHECK(ctx.api.ReleaseCommandQueue(second));
}

void unorderedAccess(Context& ctx,cl_device_id device) {
    // A driver can execute an out-of-order queue in order. Check the ordering
    // at submission too, so the regression doesn't depend on a race.
    static const cl::Api driver;
    static bool ordered;
    cl::Api api;
    api.EnqueueBarrierWithWaitList=[](auto q,auto count,auto events,auto out) {
        ordered=!count && !events;
        return driver.EnqueueBarrierWithWaitList(q,count,events,out);
    };
    api.Finish=[](auto... args) {
        ordered=true;
        return driver.Finish(args...);
    };
    api.EnqueueCopyBuffer=[](auto... args) {
        CHECK(ordered);
        ordered=false;
        return driver.EnqueueCopyBuffer(args...);
    };
    api.EnqueueNDRangeKernel=[](auto q,auto k,auto n,auto offset,auto global,auto local,auto count,auto deps,auto done) {
        CHECK(count && deps && (ordered || count==2));
        ordered=false;
        return driver.EnqueueNDRangeKernel(q,k,n,offset,global,local,count,deps,done);
    };
    api.EnqueueCopyBufferRect=[](auto q,auto a,auto b,auto src,auto dst,auto region,
                                 auto s,auto x,auto d,auto y,auto count,auto deps,auto done) {
        CHECK(ordered || (count==1 && deps));
        return driver.EnqueueCopyBufferRect(q,a,b,src,dst,region,s,x,d,y,count,deps,done);
    };
    api.EnqueueReadBufferRect=[](auto... args) {
        CHECK(ordered);
        return driver.EnqueueReadBufferRect(args...);
    };
    auto renderer=cl::makeRenderer(std::move(api),ctx.ctx,device);
    ordered=false;
    externalTextures(ctx,*renderer); // Both the GPU copy and DeviceFull readback.
    Plan plan(1,1);
    plan.bin();
    FrameKey key{{1},0,0,1,1};
    auto dst=ctx.allocate(16);
    renderer->render(ctx,plan,{},dst,16,ctx.queue,&key);
    ordered=false;
    CHECK(renderer->restore(key,dst,16,ctx.queue));
    renderer->purge(ctx);
    ctx.release(dst);
    CHECK(ctx.blocks.empty());
}

void recovery(Context& ctx,cl_device_id device) {
    // Report failures on completed commands without exhausting the real GPU.
    static const cl::Api driver;
    static bool fail;
    static int waits,finishes,writebacks;
    cl::Api api;
    api.WaitForEvents=[](auto... args) {
        ++waits;
        auto status=driver.WaitForEvents(args...);
        if (!fail || status!=CL_SUCCESS) return status;
        fail=false;
        return CL_EXEC_STATUS_ERROR_FOR_EVENTS_IN_WAIT_LIST;
    };
    api.Finish=[](auto q) {
        ++finishes;
        return driver.Finish(q);
    };
    api.EnqueueWriteBufferRect=[](auto... args) {
        ++writebacks;
        return driver.EnqueueWriteBufferRect(args...);
    };
    auto renderer=cl::makeRenderer(std::move(api),ctx.ctx,device,16);
    Plan plan(1,1);
    plan.bin();
    FrameKey key{{1},0,0,1,1};
    auto dst=ctx.allocate(16);
    auto render=[&] { renderer->render(ctx,plan,{},dst,16,ctx.queue,&key); };
    auto restore=[&] { return renderer->restore(key,dst,16,ctx.queue); };
    waits=finishes=writebacks=0;
    render();
    CHECK(waits==1 && finishes==0);
    fail=true;
    CHECK(!restore() && !fail);
    CHECK(renderer->metrics().hits==0);
    CHECK(!restore());
    render();
    CHECK(restore() && renderer->metrics().frameBytes==16);
    CHECK(waits==4 && finishes==0 && writebacks==0);

    // The same call must handle the failure, even without a subsequent draw.
    renderer->purge(ctx);
    SaColor pixel{1,1,1,1};
    ctx.upload(dst,&pixel,16);
    fail=true;
    render();
    ctx.download(&pixel,dst,16);
    CHECK(!fail && writebacks==1 && pixel.a==0 && ctx.blocks.size()==1);
    CHECK(!restore() && renderer->metrics().scratchBytes==0);
    fail=true;
    renderer->render(ctx,plan,{},dst,16,ctx.queue);
    CHECK(!fail && writebacks==2 && ctx.blocks.size()==1);
    render();
    CHECK(restore());
    renderer->purge(ctx);

    // An oversized atlas is retired during this draw. Its wait must also
    // report kernel failure before returning the output to the host.
    auto source=std::make_shared<Source>(mipFixture());
    auto player=source->checkout();
    Plan filled(1,1);
    filled.add(player.sample(Timeline(source->rig(),{}),0),{1,0,0,-1,.5f,.5f});
    filled.bin();
    fail=true;
    renderer->render(ctx,filled,source->asset(),dst,16,ctx.queue);
    ctx.download(&pixel,dst,16);
    CHECK(!fail);
    CHECK(ctx.blocks.size()==1);
    CHECK(pixel.a>0);
    ctx.release(dst);
    CHECK(ctx.blocks.empty());
}

void exercise(const TestApi& api,cl_device_id device,const fs::path& root,bool bench) {
    char name[512]{};
    SAE_CL_CHECK(api.GetDeviceInfo(device,CL_DEVICE_NAME,sizeof(name),name,nullptr));
    std::cout<<"OpenCL "<<name<<std::endl;
    Context ctx(api,device);
    auto renderer=makeOpenCL(ctx.ctx,device);
    externalTextures(ctx,*renderer);
    streamedLevels(ctx,*renderer);
    mipmaps(ctx,*renderer);
    blends(ctx,*renderer);
    multipleQueues(ctx,device);
    recovery(ctx,device);
    cl_command_queue_properties flags=0;
    SAE_CL_CHECK(api.GetDeviceInfo(device,CL_DEVICE_QUEUE_PROPERTIES,sizeof(flags),&flags,nullptr));
    if (flags&CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE) {
        cl_int status;
        auto queue=api.CreateCommandQueue(ctx.ctx,device,CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE,&status);
        SAE_CL_CHECK(status);
        std::swap(ctx.queue,queue);
        unorderedAccess(ctx,device);
        recovery(ctx,device);
        std::swap(ctx.queue,queue);
        SAE_CL_CHECK(api.ReleaseCommandQueue(queue));
    }
    Plan empty(19,17);
    empty.bin();
    compare(*renderer,ctx,Source(fixture()),empty,1);
    if (!root.empty()) {
        size_t before=renderer->metrics().uploads;
        auto boy=openSource(root/L"4.2/spineboy__export/spineboy-pro.skel");
        samples(ctx,*renderer,openSource(root/L"3.8/spineboy__export/spineboy-pro.skel"),boy,bench);
        if (bench) {
            auto player=boy->checkout();
            auto frame=player.sample(Timeline(boy->rig(),initialPlayback(*boy)),.2);
            for (int height:{73,297}) {
                Plan plan(height*5/3,height,{Filter::linear,Alpha::automatic,2});
                plan.add(frame,fit(measure(frame),plan.width,plan.height));
                plan.bin();
                compare(*renderer,ctx,*boy,plan,240);
            }
        }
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
                exercise(*api,device,argc>1?argv[1]:L"",argc>2);
                ++tested;
            }
        }
    });
    return (result || tested)?result:77;
}
