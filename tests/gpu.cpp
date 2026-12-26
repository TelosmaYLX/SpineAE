#include "sae/engine.h"
#include "sae/gpu.h"
#include "driver.h"
#include "check.h"
#include "fixture.h"
#include "stream_fixture.h"
#include "blend_fixture.h"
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
void compare(Cuda& renderer,Context& context,const Source& source,const Plan& plan,int repeat) {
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
void streamedLevels(Context& ctx) {
    auto input=streamFixture(true,true);
    WorkingSpace linear;
    linear.linear=true;
    input.textures=workingTextures(input,linear,Alpha::automatic,7).textures;
    auto source=std::make_shared<Source>(std::move(input));
    auto player=source->checkout();
    Playback p;
    p.tracks[0].actions={{0,"move"}};
    auto frame=player.sample(Timeline(source->rig(),p),.25);
    Plan plan(64,64);
    plan.add(frame,{.8f,0,0,-.8f,32,32});
    plan.bin();
    CHECK(plan.materials.size()==1 && plan.triangles.size()>=2);
    auto image=source->asset().textures[0].region(17,20,257,129);
    CHECK(image->blockShift && image->rgba.size()>65536);
    Cuda device;
    for (auto& t:plan.triangles) t.footprint=2.5f;
    compare(device,ctx,*source,plan,1);
    CHECK(device.metrics().textureBytes<image->rgba.size()/2);
    // A level already covered by the previous upload can be reused.
    for (auto& t:plan.triangles) t.footprint=3;
    compare(device,ctx,*source,plan,1);
    CHECK(device.metrics().uploads==1);
    // Zoom back to base, then sample the entire chain in one draw.
    for (auto& t:plan.triangles) t.footprint=0;
    compare(device,ctx,*source,plan,1);
    CHECK(device.metrics().uploads==2);
    plan.triangles.back().footprint=20;
    compare(device,ctx,*source,plan,1);
    CHECK(device.metrics().uploads==3);
    for (auto& t:plan.triangles) t.footprint=4.25f;
    compare(device,ctx,*source,plan,1);
    CHECK(device.metrics().uploads==3);
    device.purge(ctx);
    CHECK(ctx.blocks.empty());
}
void mipmaps(Context& ctx) {
    auto a=mipFixture();
    for (int step:{0,1,2}) {
        auto input=a;
        if (step==2) {
            auto& page=input.textures[0];
            auto base=std::move(page.rgba);
            page.channelBytes=2;
            page.rgba.resize(page.baseBytes());
            auto pixels=reinterpret_cast<uint16_t*>(page.rgba.data());
            for (size_t i=0;i<page.baseBytes()/2;++i) pixels[i]=base[i]?60003:9;
            buildMipmaps(input);
        } else if (step==1) {
            WorkingSpace linear;linear.linear=true;
            auto result=workingTextures(a,linear,Alpha::automatic,1234);
            input.textures=std::move(result.textures);
        }
        auto source=std::make_shared<Source>(std::move(input));
        auto player=source->checkout();
        auto frame=player.sample(Timeline(source->rig(),{}),0);
        Cuda device;
        Plan plan(32,32,{Filter::linear,Alpha::automatic,4});
        plan.add(frame,{.32f,.1f,.1f,.4f,16,16});
        plan.bin();
        compare(device,ctx,*source,plan,1);
        device.purge(ctx);
    }
}
void blends(Context& ctx) {
    auto source=std::make_shared<Source>(blendFixture());
    auto player=source->checkout();
    auto frame=player.sample(Timeline(source->rig(),{}),0);
    Cuda device;
    for (size_t band=0;band<=4;++band) {
        Plan plan(blendWidth,4,{Filter::nearest,Alpha::straight,4,{1,11,29,51},band});
        plan.settings.straightOutput=band%2!=0;
        plan.add(frame,{});
        plan.bin();
        compare(device,ctx,*source,plan,1);
    }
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
            CUDA_CHECK(ctx.api.sync(queue));
            CUDA_CHECK(ctx.api.download(actual.data(),CUdeviceptr(dst),actual.size()));
            if (!j) expected=actual;
            else CHECK(expected==actual);
        }
        CHECK(device.restore(key,dst,stride,queue));
        CUDA_CHECK(ctx.api.sync(queue));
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
    for (auto& source:{boy38,boy42}) {
        auto player=source->checkout();
        Playback p;
        p.tracks[0].actions={{0,source==boy38?"shoot":"run"}};
        Timeline timeline(source->rig(),p);
        for (int i=0;i<6;++i) {
            Options options{i%2?Filter::nearest:Filter::linear,Alpha(i%3),1<<(i%3),i<2?std::vector<int>{}:std::vector<int>{15},size_t(i>=4)};
            Plan plan(497,297,options);
            auto frame=player.sample(timeline,.2);
            plan.add(frame,fit(measure(frame),plan.width,plan.height));
            plan.bin();
            compare(renderer,ctx,*source,plan,2);
        }
        if (bench) for (int height:{1080,2160}) {
            Plan plan(height*16/9,height,{Filter::linear,Alpha::automatic,2});
            auto frame=player.sample(timeline,.25);
            plan.add(frame,fit(measure(frame),plan.width,plan.height));
            plan.bin();
            compare(renderer,ctx,*source,plan,12);
        }
    }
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
void externalTextures(Context& ctx) {
    Asset asset;
    asset.header={Version::v42,"4.2.43",false};
    asset.path="gpu-replace.json";
    asset.revision=1;
    auto& tex=asset.textures.emplace_back();
    tex.width=32; tex.height=32; tex.pma=false;
    tex.rgba.resize(tex.baseBytes(),0);
    for (int i=0;i<32*32;++i) { tex.rgba[4*i+1]=255; tex.rgba[4*i+3]=255; }
    asset.regions.push_back({"tile",0,0,0,16,16,32,32,8,8,90});
    std::string json=R"({"skeleton":{"spine":"4.2.43"},"bones":[{"name":"root"}],)"
        R"("slots":[{"name":"s","bone":"root","attachment":"tile"}],)"
        R"("skins":[{"name":"default","attachments":{"s":{"tile":{"width":32,"height":32}}}}]})";
    asset.bytes.assign(json.begin(),json.end());
    asset.bytes.push_back(0);
    auto source=std::make_shared<Source>(std::move(asset));
    auto player=source->checkout();
    Timeline tl(source->rig(),{});
    SaTexturePlacement uncropped{0,SA_INHERIT,32,32,0,0,1,1,0,.5f,.5f};
    auto frame=player.sample(tl,0,SA_DRAW,{},{uncropped});

    // External GPU_BGRA128 cropped sub-window (12x10 at origin (6,8) in 32x32 ref), padded rowBytes.
    int w=12,h=10,rowBytes=(w+2)*16;
    std::vector<unsigned char> hostBgra(size_t(rowBytes)*h,0);
    for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
        auto* p=reinterpret_cast<float*>(hostBgra.data()+size_t(y)*rowBytes+size_t(x)*16);
        p[0]=0.2f; p[1]=0.8f; p[2]=1.5f; p[3]=0.75f; // BGRA straight HDR
    }
    void* devExt=ctx.allocate(hostBgra.size());
    CUDA_CHECK(ctx.api.upload(CUdeviceptr(devExt),hostBgra.data(),hostBgra.size()));

    PageView cpuExt{};
    cpuExt.rgba=hostBgra.data(); cpuExt.width=w; cpuExt.height=h; cpuExt.rowBytes=rowBytes;
    cpuExt.format=SA_PIXEL_AE_BGRA32F; cpuExt.pma=0; cpuExt.lockAlpha=true; cpuExt.windowed=true;
    cpuExt.originX=6; cpuExt.originY=8; cpuExt.refWidth=32; cpuExt.refHeight=32;
    PageView gpuExt=cpuExt;
    gpuExt.rgba=static_cast<const unsigned char*>(devExt);

    Plan plan(32,32,{Filter::linear,Alpha::premultiplied,2});
    plan.add(frame,{1,0,0,-1,16,16},0,0,{{0,0,32,32}});
    plan.bin();
    std::vector<SaColor> cpu(32*32),gpu(32*32);
    renderCpu(plan,source->asset().textures,{cpu.data(),32,32,32*16,Format::rgba32f},false,{cpuExt});

    Cuda device;
    void* dst=ctx.allocate(32*32*16);
    device.render(ctx,plan,source->asset(),dst,32*16,nullptr,nullptr,{gpuExt});
    CUDA_CHECK(ctx.api.download(gpu.data(),CUdeviceptr(dst),32*32*16));
    // Zero static atlas uploads should occur when the only visible slot uses an external GPU texture.
    CHECK(device.metrics().uploads==0);
    for (size_t i=0;i<cpu.size();++i) {
        CHECK_NEAR(gpu[i].b,cpu[i].r,2e-5f); CHECK_NEAR(gpu[i].g,cpu[i].g,2e-5f);
        CHECK_NEAR(gpu[i].r,cpu[i].b,2e-5f); CHECK_NEAR(gpu[i].a,cpu[i].a,2e-5f);
    }
    // Also verify DeviceFull CPU fallback downloads external GPU_BGRA128 texture cleanly.
    struct OutOfVram : Memory {
        void* allocate(size_t) override { return nullptr; }
        void release(void*) noexcept override {}
    } noVram;
    std::vector<SaColor> fallback(32*32);
    device.render(noVram,plan,source->asset(),dst,32*16,nullptr,nullptr,{gpuExt});
    CUDA_CHECK(ctx.api.download(fallback.data(),CUdeviceptr(dst),32*32*16));
    for (size_t i=0;i<cpu.size();++i) {
        CHECK_NEAR(fallback[i].b,cpu[i].r,2e-5f); CHECK_NEAR(fallback[i].g,cpu[i].g,2e-5f);
        CHECK_NEAR(fallback[i].r,cpu[i].b,2e-5f); CHECK_NEAR(fallback[i].a,cpu[i].a,2e-5f);
    }
    ctx.release(dst);
    ctx.release(devExt);
    device.purge(ctx);
}

int wmain(int argc,wchar_t** argv) {
    std::unique_ptr<Context> ctx;
    try { ctx=std::make_unique<Context>(); }
    catch (const std::exception& e) {std::cerr<<e.what()<<'\n';return 77;}
    return runTest([&]{streamed(*ctx);streamedLevels(*ctx);mipmaps(*ctx);cachedFrame(*ctx);concurrent(*ctx);blends(*ctx);externalTextures(*ctx);if (argc>1) exercise(argv[1],*ctx,argc>2);});
}
