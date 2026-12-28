#include "sae/engine.h"
#include "sae/gpu.h"
#include "driver.h"
#include "check.h"
#include "fixture.h"
#include "gpu_cases.h"
#include <algorithm>
#include <chrono>
#include <map>
#include <future>
#include <mutex>
#include <iomanip>

using namespace sae;
using namespace sae::gpu;
namespace {
struct Context : Memory {
    const Driver& api=Driver::get();
    CUdevice device{};
    CUcontext ctx{};
    std::mutex mutex;
    std::map<void*,size_t> blocks;
    size_t allocations=0;
    void* queue=nullptr;
    void upload(void* dst,const void* src,size_t n) { CUDA_CHECK(api.upload(CUdeviceptr(dst),src,n)); }
    void download(void* dst,void* src,size_t n) { CUDA_CHECK(api.download(dst,CUdeviceptr(src),n)); }
    Context() {
        CUDA_CHECK(api.deviceGet(&device,0));
        CUDA_CHECK(api.contextRetain(&ctx,device));
        CUDA_CHECK(api.push(ctx));
    }
    ~Context() {
        for (auto& [p,bytes]:blocks) api.free(CUdeviceptr(p));
        api.pop(&ctx);api.contextRelease(device);
    }
    void* allocate(size_t n) override {
        CUdeviceptr p=0;
        CUDA_CHECK(api.alloc(&p,n));
        std::lock_guard guard(mutex);
        blocks[(void*)p]=n;
        ++allocations;
        return (void*)p;
    }
    void release(void* p) noexcept override {
        std::lock_guard guard(mutex);
        api.free(CUdeviceptr(p));blocks.erase(p);
    }
};
template<class Work>
double timed(Work work,int repeats) {
    auto start=std::chrono::steady_clock::now();
    for (int i=0;i<repeats;++i) work();
    return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()/repeats;
}
void compare(Renderer& renderer,Context& context,const Source& source,const Plan& plan,int repeat) {
    auto& a=source.asset();
    size_t n=size_t(plan.width)*plan.height;
    int stride=plan.width*16;
    std::vector<SaColor> cpu(n),gpu(n);
    auto mem=context.allocate(n*16);
    auto render=[&]{renderer.render(context,plan,a,mem,stride,nullptr);};
    auto copy=[&]{CUDA_CHECK(context.api.download(gpu.data(),CUdeviceptr(mem),n*16));};
    auto baseline=[&]{renderCpu(plan,a.textures,{cpu.data(),plan.width,plan.height,stride,Format::rgba32f});};
    render();
    double kernel=timed(render,repeat),readback=timed(copy,repeat);
    context.release(mem);
    double cpuTime=timed(baseline,std::max(1,repeat/2));
    float peak=0;
    size_t bad=0;
    for (size_t i=0;i<n;++i) {
        auto x=cpu[i],y=gpu[i];
        float e=std::max({std::abs(x.r-y.b),std::abs(x.g-y.g),std::abs(x.b-y.r),std::abs(x.a-y.a)});
        if (!std::isfinite(e) || e>2.e-5f) ++bad;
        peak=std::max(peak,e);
    }
    std::cout << plan.width << "x" << plan.height << " AA" << plan.settings.samples
              << " CPU_ms=" << cpuTime << " CUDA_ms=" << kernel << " DtoH_ms=" << readback
              << " peak=" << peak << " bad=" << bad << std::endl;
    CHECK(!bad);
}
void streamed(Context& ctx) {
    auto source=std::make_shared<Source>(streamFixture(false,true));
    auto player=source->checkout();
    Playback p;
    p.tracks[0].actions={{0,"move"}};
    Timeline tl(source->rig(),p);
    Cuda device;
    // Same path, revision and page, but changing sequence rectangles.
    for (double time:{.25,.75,.25}) {
        Plan plan(32,32);
        plan.add(player.sample(tl,time),{.4f,0,0,-.4f,16,16});
        plan.bin();
        compare(device,ctx,*source,plan,1);
    }
    Plan both(32,32);
    // Include both texture regions side by side in the same draw list.
    both.add(player.sample(tl,.25),{.4f,0,0,-.4f,8,16});
    both.add(player.sample(tl,.75),{.4f,0,0,-.4f,24,16});
    both.bin();
    compare(device,ctx,*source,both,1);
    auto stats=device.metrics();
    CHECK(stats.uploads==2 && stats.textureBytes>0 && stats.textureBytes<257*129*4);
    // Reopen an identical snapshot with an empty host cache. GPU hits must
    // not decode it, including when the two rectangles share one page.
    auto cold=streamFixture(false,true);
    cold.path=source->asset().path;
    cold.revision=source->asset().revision;
    size_t before=cold.memory();
    auto output=ctx.allocate(32*32*16);
    device.render(ctx,both,cold,output,32*16,nullptr);
    CUDA_CHECK(ctx.api.sync(nullptr));
    ctx.release(output);
    CHECK(cold.memory()==before && device.metrics().uploads==stats.uploads);
    // Independent exports can carry identical pages under different paths.
    // Reuse their pixels without merging the two sources or their revisions.
    auto twin=streamFixture(false,true);
    CHECK(twin.path!=source->asset().path && twin.revision!=source->asset().revision);
    CHECK(twin.reuseAtlas(source->asset()));
    auto copy=std::make_shared<Source>(std::move(twin));
    compare(device,ctx,*copy,both,1);
    CHECK(device.metrics().uploads==stats.uploads);
    auto changed=streamFixture(false,true,77);
    CHECK(!changed.reuseAtlas(source->asset()));
    auto different=std::make_shared<Source>(std::move(changed));
    compare(device,ctx,*different,both,1);
    CHECK(device.metrics().uploads==stats.uploads+2);
    // The host denies the first allocation for a replacement region. Keep
    // the other rectangle pinned even though it is later in the draw list.
    struct Pressure : Memory {
        Context& ctx;
        bool refused=false;
        explicit Pressure(Context& ctx):ctx(ctx) {}
        void* allocate(size_t n) override {
            if (!refused) { refused=true;return nullptr; }
            return ctx.allocate(n);
        }
        void release(void* p) noexcept override { ctx.release(p); }
    } pressure(ctx);
    Cuda retry;
    Plan second(32,32);
    second.add(player.sample(tl,.75),{.4f,0,0,-.4f,16,16});
    second.bin();
    output=ctx.allocate(32*32*16);
    retry.render(ctx,second,source->asset(),output,32*16,nullptr);
    ++cold.revision;
    retry.render(ctx,second,cold,output,32*16,nullptr);
    retry.render(pressure,both,source->asset(),output,32*16,nullptr);
    CUDA_CHECK(ctx.api.sync(nullptr));
    ctx.release(output);
    auto recovered=retry.metrics();
    CHECK(pressure.refused && recovered.evictions==1 && recovered.uploads==3 && recovered.entries==2);
    compare(retry,ctx,*source,both,1);
    CHECK(retry.metrics().uploads==3);
    retry.purge(ctx);
    Cuda tiny(1);
    compare(tiny,ctx,*source,both,1);
    CHECK(tiny.metrics().textureBytes==0);
    tiny.purge(ctx);
    device.purge(ctx);
    CHECK(ctx.blocks.empty());
    struct Denied : Memory {
        void* allocate(size_t) override {return nullptr;}
        void release(void*) noexcept override {}
    } denied;
    Plan plan(32,32);
    plan.add(player.sample(tl,.25),{.4f,0,0,-.4f,16,16});
    plan.bin();
    constexpr int stride=33*16;
    auto dst=ctx.allocate(stride*32);
    device.render(denied,plan,source->asset(),dst,stride,nullptr);
    std::vector<SaColor> result(33*32);
    CUDA_CHECK(ctx.api.download(result.data(),CUdeviceptr(dst),stride*32));
    auto center=result[16*33+16];
    CHECK(center.b>.4f && center.r==0 && center.a>.7f);
    ctx.release(dst);
    device.purge(ctx);
    CHECK(ctx.blocks.empty());
}
void cachedFrame(Context& ctx) {
    auto source=std::make_shared<Source>(fixture());
    auto player=source->checkout();
    auto sample=player.sample(Timeline(source->rig(),{}),.25);
    constexpr int w=64,h=32,stride=w*16;
    Plan plan(w,h);
    plan.add(sample,fit(measure(sample),w,h));
    plan.bin();
    FrameKey key{{1,2,3,4},-1,8,w,h};
    Cuda device(stride*h);
    auto dst=ctx.allocate(stride*h);
    auto padded=ctx.allocate((stride+64)*h);
    CHECK(!device.restore(key,dst,stride,nullptr));
    device.render(ctx,plan,source->asset(),dst,stride,nullptr,&key);
    CHECK(device.restore(key,padded,stride+64,nullptr));
    std::vector<uint8_t> a(stride*h),b((stride+64)*h);
    CUDA_CHECK(ctx.api.download(a.data(),CUdeviceptr(dst),a.size()));
    CUDA_CHECK(ctx.api.download(b.data(),CUdeviceptr(padded),b.size()));
    CHECK(std::any_of(a.begin(),a.end(),[](auto v){return v!=0;}));
    for (int i=0;i<h;++i)
        CHECK(std::equal(a.begin()+stride*i,a.begin()+stride*(i+1),b.begin()+(stride+64)*i));
    auto next=key;
    ++next.x;
    CHECK(!device.restore(next,dst,stride,nullptr));
    auto allocations=ctx.allocations;
    device.render(ctx,plan,source->asset(),dst,stride,nullptr,&next);
    CHECK(allocations==ctx.allocations);
    CHECK(!device.restore(key,dst,stride,nullptr));
    CHECK(device.metrics().hits==1 && device.metrics().frameBytes==stride*h);
    device.purge(ctx);

    // The cache fits two of three split images. A sequential scan through
    // all three should retain two hits per pass, then adapt to a new scene.
    Options options;
    options.cuts={0};
    options.band=1;
    Plan split(w,h,options);
    split.add(sample,fit(measure(sample),w,h));
    split.bin();
    Cuda small(2*stride*h);
    auto third=next;
    ++third.x;
    auto draw=[&](const FrameKey& k) {
        if (!small.restore(k,dst,stride,nullptr))
            small.render(ctx,split,source->asset(),dst,stride,nullptr,&k);
    };
    for (int pass=0;pass<6;++pass) for (auto& k:{key,next,third}) draw(k);
    CHECK(small.metrics().hits==10 && small.metrics().frameBytes==2*stride*h);
    draw(third);
    draw(third);
    CHECK(small.restore(third,dst,stride,nullptr));
    small.purge(ctx);

    // An unsplit loop slightly larger than the VRAM frame cache must retain its
    // resident subset instead of LRU-thrashing to 0% hits, yet still adapt to new scenes.
    Cuda loopDev(4*stride*h);
    std::vector<FrameKey> loopKeys;
    for (int i=0;i<6;++i) loopKeys.push_back(FrameKey{{10,20,30,uint32_t(i)},0,0,w,h});
    auto drawLoop=[&](const FrameKey& k) {
        if (!loopDev.restore(k,dst,stride,nullptr))
            loopDev.render(ctx,plan,source->asset(),dst,stride,nullptr,&k);
    };
    for (int pass=0;pass<4;++pass) for (auto& k:loopKeys) drawLoop(k);
    CHECK(loopDev.metrics().hits==12 && loopDev.metrics().frameBytes==4*stride*h);
    FrameKey fresh{{99,99,99,1},0,0,w,h};
    drawLoop(fresh);
    drawLoop(fresh);
    CHECK(loopDev.restore(fresh,dst,stride,nullptr));
    loopDev.purge(ctx);
    ctx.release(dst);
    ctx.release(padded);
    CHECK(ctx.blocks.empty());
}
void completion(Context& ctx) {
    auto enqueue=reinterpret_cast<decltype(&cuLaunchHostFunc)>(
        GetProcAddress(GetModuleHandleW(L"nvcuda.dll"),"cuLaunchHostFunc"));
    CHECK(enqueue);
    CUstream stream;
    CUDA_CHECK(ctx.api.streamCreate(&stream,CU_STREAM_NON_BLOCKING));
    Cuda renderer(16,ctx.ctx);
    Plan plan(1,1);
    plan.bin();
    FrameKey key{{1},0,0,1,1};
    auto dst=ctx.allocate(16);
    // Warm up the allocations before holding the stream behind a host task.
    renderer.render(ctx,plan,{},dst,16,stream,&key);
    CUDA_CHECK(ctx.api.sync(stream));
    auto stalled=[&](auto work) {
        std::promise<void> release;
        auto gate=release.get_future();
        CUDA_CHECK(enqueue(stream,[](void* p) {static_cast<std::future<void>*>(p)->wait();},&gate));
        auto job=std::async(std::launch::async,work);
        auto pending=job.wait_for(std::chrono::milliseconds(100));
        release.set_value();
        job.get();
        CUDA_CHECK(ctx.api.sync(stream));
        CHECK(pending==std::future_status::timeout);
    };
    stalled([&] {renderer.render(ctx,plan,{},dst,16,stream);});
    stalled([&] {CHECK(renderer.restore(key,dst,16,stream));});
    auto next=key;
    ++next.x;
    stalled([&] {renderer.render(ctx,plan,{},dst,16,stream,&next);});
    CHECK(!renderer.restore(key,dst,16,stream));
    CHECK(renderer.restore(next,dst,16,stream));
    renderer.purge(ctx);
    ctx.release(dst);
    CUDA_CHECK(ctx.api.streamDestroy(stream));
    CHECK(ctx.blocks.empty());
}
void concurrent(Context& ctx) {
    auto source=std::make_shared<Source>(fixture());
    auto player=source->checkout();
    auto frame=player.sample(Timeline(source->rig(),{}),.25);
    constexpr int w=512,h=256,stride=w*16;
    Cuda device(Cuda::defaultBudget,ctx.ctx);
    std::vector<std::future<void>> jobs;
    for (int i=0;i<12;++i) jobs.push_back(std::async(std::launch::async,[&,i]{
        CUDA_CHECK(ctx.api.push(ctx.ctx));
        CUstream queue=nullptr;
        CUDA_CHECK(ctx.api.streamCreate(&queue,CU_STREAM_NON_BLOCKING));
        auto dst=ctx.allocate(h*stride);
        Plan plan(w,h);
        auto m=fit(measure(frame),w,h);
        m.x+=float(i*4);
        plan.add(frame,m);
        plan.bin();
        std::vector<uint8_t> expected(h*stride),actual(h*stride);
        FrameKey key{{uint32_t(i)},0,0,w,h};
        for (int j=0;j<6;++j) {
            device.render(ctx,plan,source->asset(),dst,stride,queue,&key);
            CUDA_CHECK(ctx.api.download(actual.data(),CUdeviceptr(dst),actual.size()));
            if (!j) expected=actual;
            else CHECK(expected==actual);
        }
        CHECK(device.restore(key,dst,stride,queue));
        CUDA_CHECK(ctx.api.download(actual.data(),CUdeviceptr(dst),actual.size()));
        CHECK(expected==actual);
        ctx.release(dst);
        CUDA_CHECK(ctx.api.streamDestroy(queue));
        CUcontext current;
        CUDA_CHECK(ctx.api.pop(&current));
    }));
    for (auto& job:jobs) job.get();
    CHECK(device.metrics().hits==12 && device.metrics().uploads==1);
    device.purge(ctx);
    CHECK(ctx.blocks.empty());
}
void exercise(const fs::path& root,Context& ctx,bool bench) {
    Cuda renderer;
    auto boy38=openSource(root/L"3.8/spineboy__export/spineboy-pro.skel");
    auto boy42=openSource(root/L"4.2/spineboy__export/spineboy-pro.skel");
    samples(ctx,renderer,boy38,boy42,bench);
    auto stats=renderer.metrics();
    CHECK(stats.uploads==2 && stats.entries==2);
    std::cout << "resident=" << stats.textureBytes << " scratch=" << stats.scratchBytes << std::endl;
    renderer.purge(ctx);
    CHECK(ctx.blocks.empty());
    Cuda small(stats.textureBytes-1);
    for (int i=0;i<6;++i) {
        auto source=i%2?boy42:boy38;
        auto player=source->checkout();
        auto frame=player.sample(Timeline(source->rig(),initialPlayback(*source)),.2);
        Plan plan(134,113);
        plan.add(frame,fit(measure(frame),plan.width,plan.height));
        plan.bin();
        compare(small,ctx,*source,plan,1);
        CHECK(small.metrics().entries==1 && small.metrics().evictions==size_t(i));
    }
    small.purge(ctx);
    CHECK(ctx.blocks.empty());
}
}
int wmain(int argc,wchar_t** argv) {
    std::unique_ptr<Context> ctx;
    try { ctx=std::make_unique<Context>(); }
    catch (const std::exception& e) {std::cerr<<e.what()<<'\n';return 77;}
    return runTest([&]{
        Cuda device;
        externalTextures(*ctx,device);
        streamedLevels(*ctx,device);
        mipmaps(*ctx,device);
        blends(*ctx,device);
        streamed(*ctx);
        cachedFrame(*ctx);
        completion(*ctx);
        concurrent(*ctx);
        if (argc>1) exercise(argv[1],*ctx,argc>2);
    });
}
