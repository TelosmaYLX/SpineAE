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
    const int w=plan.width,h=plan.height,pitch=w+3;
    std::vector<SaColor> cpu(size_t(w)*h),gpu(size_t(pitch)*h,{-9,-9,-9,-9});
    size_t bytes=gpu.size()*sizeof(SaColor);
    auto dst=ctx.allocate(bytes);
    ctx.upload(dst,gpu.data(),bytes);
    auto draw=[&] {renderer.render(ctx,plan,source.asset(),dst,pitch*16,ctx.queue);};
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

void cachedFrame(Context& ctx,cl_device_id device) {
    auto source=std::make_shared<Source>(fixture());
    auto player=source->checkout();
    auto frame=player.sample(Timeline(source->rig(),{}),0);
    constexpr int w=39,h=27;
    // Fit exactly one cached frame.
    auto owner=makeOpenCL(ctx.ctx,device,w*h*16);
    auto& renderer=*owner;
    Plan plan(w,h);
    plan.add(frame,fit(measure(frame),w,h));
    plan.bin();
    FrameKey key{{1,2,3,4},-1,8,w,h};
    auto next=key;
    ++next.x;
    auto a=ctx.allocate((w+2)*h*16),b=ctx.allocate(w*h*16);
    CHECK(!renderer.restore(key,a,(w+2)*16,ctx.queue));
    // Upload the atlas before deliberately stalling this queue.
    renderer.render(ctx,plan,source->asset(),a,(w+2)*16,ctx.queue);
    SAE_CL_CHECK(ctx.api.Finish(ctx.queue));
    cl_int status;
    auto second=ctx.api.CreateCommandQueue(ctx.ctx,device,0,&status);
    SAE_CL_CHECK(status);
    auto other=ctx.allocate(w*h*16);
    Plan empty(w,h);
    empty.bin();
    auto allocations=ctx.allocations;
    // The caller must wait for its own output, without blocking another
    // AE render thread submitting work on an independent queue.
    auto stalled=[&](cl_command_queue q,cl_command_queue free,auto work) {
        auto gate=ctx.api.CreateUserEvent(ctx.ctx,&status);
        SAE_CL_CHECK(status);
        SAE_CL_CHECK(ctx.api.EnqueueBarrierWithWaitList(q,1,&gate,nullptr));
        auto frame=std::async(std::launch::async,work);
        auto pending=frame.wait_for(std::chrono::milliseconds(100));
        auto parallel=std::async(std::launch::async,[&] {
            renderer.render(ctx,empty,source->asset(),other,w*16,free);
        });
        auto ready=parallel.wait_for(std::chrono::seconds(5));
        SAE_CL_CHECK(ctx.api.SetUserEventStatus(gate,CL_COMPLETE));
        SAE_CL_CHECK(ctx.api.ReleaseEvent(gate));
        frame.get();
        parallel.get();
        CHECK(pending==std::future_status::timeout);
        CHECK(ready==std::future_status::ready);
    };
    stalled(ctx.queue,second,[&] {renderer.render(ctx,plan,source->asset(),a,(w+2)*16,ctx.queue,&key);});
    stalled(second,ctx.queue,[&] {CHECK(renderer.restore(key,b,w*16,second));});
    renderer.render(ctx,empty,source->asset(),a,(w+2)*16,ctx.queue,&next);
    SAE_CL_CHECK(ctx.api.ReleaseCommandQueue(second));
    ctx.release(other);
    CHECK(ctx.allocations==allocations+2); // One cached frame and a second scratch buffer.
    CHECK(!renderer.restore(key,b,w*16,ctx.queue));
    CHECK(renderer.metrics().hits==1 && renderer.metrics().frameBytes==w*h*16);
    std::vector<SaColor> original((w+2)*h),restored(w*h);
    ctx.download(original.data(),a,original.size()*16);
    CHECK(original[h/2*(w+2)+w/2].a==0);
    ctx.download(restored.data(),b,restored.size()*16);
    renderer.render(ctx,plan,source->asset(),a,(w+2)*16,ctx.queue);
    ctx.download(original.data(),a,original.size()*16);
    for (int y=0;y<h;++y) CHECK(!std::memcmp(&original[y*(w+2)],&restored[y*w],w*16));
    CHECK(restored[h/2*w+w/2].a>0);
    CHECK(renderer.restore(next,b,w*16,ctx.queue));
    ctx.download(restored.data(),b,restored.size()*16);
    CHECK(restored[h/2*w+w/2].a==0);
    ctx.release(a);
    ctx.release(b);
    renderer.purge(ctx);
    CHECK(ctx.blocks.empty());
}

void concurrent(Context& ctx,cl_device_id device) {
    auto source=std::make_shared<Source>(fixture());
    auto player=source->checkout();
    auto frame=player.sample(Timeline(source->rig(),{}),0);
    constexpr int w=97,h=53,count=32;
    Plan filled(w,h),empty(w,h);
    filled.add(frame,fit(measure(frame),w,h));
    filled.bin();
    empty.bin();
    auto& asset=source->asset();
    auto renderer=makeOpenCL(ctx.ctx,device,asset.textures[0].rgba.size());
    cl_int status;
    auto second=ctx.api.CreateCommandQueue(ctx.ctx,device,0,&status);
    SAE_CL_CHECK(status);
    std::array<void*,count> outputs;
    for (auto& dst:outputs) dst=ctx.allocate(w*h*16);
    auto submit=[&](int thread,cl_command_queue queue) {
        for (int i=thread;i<count;i+=2)
            renderer->render(ctx,i%4<2?empty:filled,asset,outputs[i],w*16,queue);
    };
    auto job=std::async(std::launch::async,submit,1,second);
    submit(0,ctx.queue);
    job.get();
    // Retire the atlas and purge without first synchronizing either queue.
    auto changed=asset;
    ++changed.revision;
    renderer->render(ctx,filled,changed,outputs[0],w*16,ctx.queue);
    CHECK(renderer->metrics().uploads==2 && renderer->metrics().evictions==1);
    renderer->purge(ctx);
    SAE_CL_CHECK(ctx.api.ReleaseCommandQueue(second));
    std::vector<SaColor> pixels(w*h);
    for (int i=0;i<count;++i) {
        ctx.download(pixels.data(),outputs[i],w*h*16);
        CHECK((pixels[h/2*w+w/2].a>0)==(i==0 || i%4>=2));
        ctx.release(outputs[i]);
    }
    CHECK(ctx.blocks.empty());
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
    cachedFrame(ctx,device);
    concurrent(ctx,device);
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
