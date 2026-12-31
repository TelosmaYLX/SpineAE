#pragma once
#include "sae/gpu.h"
#include "check.h"
#include "stream_fixture.h"
#include "blend_fixture.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <future>

namespace {
using namespace sae;
using namespace sae::gpu;

// AE can change the row pitch between checkouts. Check every component of
// every padding pixel too, including after a CPU fallback or a cache hit.
template<class Context,class Draw>
void comparePadded(Context& ctx,const Plan& plan,const Asset& asset,Draw draw,
                   const std::vector<PageView>& external={}) {
    const int w=plan.width,h=plan.height,pitch=w+3;
    std::vector<SaColor> cpu(size_t(w)*h),gpu(size_t(pitch)*h,{-9,-9,-9,-9});
    size_t bytes=gpu.size()*sizeof(SaColor);
    auto dst=ctx.allocate(bytes);
    ctx.upload(dst,gpu.data(),bytes);
    draw(dst,pitch*16);
    ctx.download(gpu.data(),dst,bytes);
    ctx.release(dst);
    renderCpu(plan,asset.textures,{cpu.data(),w,h,w*16,Format::rgba32f},false,external);
    float peak=0;
    int worstX=0,worstY=0;
    for (int y=0;y<h;++y) {
        for (int x=0;x<w;++x) {
            auto a=cpu[y*w+x],b=gpu[y*pitch+x];
            for (float e:{a.r-b.b,a.g-b.g,a.b-b.r,a.a-b.a}) {
                CHECK(std::isfinite(e));
                if (std::abs(e)>peak) {peak=std::abs(e);worstX=x;worstY=y;}
            }
        }
        for (int x=w;x<pitch;++x) {
            auto p=gpu[y*pitch+x];
            CHECK(p.r==-9 && p.g==-9 && p.b==-9 && p.a==-9);
        }
    }
    std::cout<<w<<"x"<<h<<" AA"<<plan.settings.samples<<" peak="<<peak;
    if (peak>0) std::cout<<" at "<<worstX<<","<<worstY;
    std::cout<<std::endl;
    CHECK(peak<=2e-5f);
}

// Run the same sampling and GPU world cases on each available backend.
template<class Context>
void streamedLevels(Context& ctx,Renderer& device) {
    size_t before=device.metrics().uploads;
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
    for (auto& t:plan.triangles) t.footprint=2.5f;
    compare(device,ctx,*source,plan,1);
    CHECK(device.metrics().textureBytes<image->rgba.size()/2);
    // A level already covered by the previous upload can be reused.
    for (auto& t:plan.triangles) t.footprint=3;
    compare(device,ctx,*source,plan,1);
    CHECK(device.metrics().uploads==before+1);
    // Zoom back to base, then sample the entire chain in one draw.
    for (auto& t:plan.triangles) t.footprint=0;
    compare(device,ctx,*source,plan,1);
    CHECK(device.metrics().uploads==before+2);
    plan.triangles.back().footprint=20;
    compare(device,ctx,*source,plan,1);
    CHECK(device.metrics().uploads==before+3);
    for (auto& t:plan.triangles) t.footprint=4.25f;
    compare(device,ctx,*source,plan,1);
    CHECK(device.metrics().uploads==before+3);
    // A packed atlas places the second region at a nonzero byte offset.
    Plan both(64,32,{Filter::linear,Alpha::automatic,2});
    Timeline timeline(source->rig(),p);
    both.add(player.sample(timeline,.25),{.65f,0,0,-.65f,14,16});
    both.add(player.sample(timeline,.75),{.65f,0,0,-.65f,42,16});
    both.bin();
    CHECK(both.materials.size()==2 && both.materials[0].page!=both.materials[1].page);
    compare(device,ctx,*source,both,1);
    device.purge(ctx);
    CHECK(ctx.blocks.empty());
}
template<class Context>
void mipmaps(Context& ctx,Renderer& device) {
    auto a=mipFixture();
    auto before=device.metrics().uploads;
    for (int step:{0,1,2}) {
        auto input=a;
        // Reload the same path and file stamp with different pixel formats.
        input.generation=step;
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
        Plan plan(32,32,{Filter::linear,Alpha::automatic,4});
        plan.add(frame,{.32f,.1f,.1f,.4f,16,16});
        plan.bin();
        compare(device,ctx,*source,plan,2);
        CHECK(device.metrics().uploads==before+step+1);
    }
    device.purge(ctx);
    CHECK(ctx.blocks.empty());
}
template<class Context>
void blends(Context& ctx,Renderer& device) {
    auto source=std::make_shared<Source>(blendFixture());
    auto player=source->checkout();
    auto frame=player.sample(Timeline(source->rig(),{}),0);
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
template<class Context>
void samples(Context& ctx,Renderer& renderer,const std::shared_ptr<Source>& boy38,const std::shared_ptr<Source>& boy42,bool bench=false) {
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
}
template<class Context>
void externalTextures(Context& ctx,Renderer& device) {
    size_t before=device.metrics().uploads;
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
    // The last row need not include trailing padding in the host buffer.
    std::vector<unsigned char> hostBgra(size_t(rowBytes)*(h-1)+w*16,0);
    for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
        auto* p=reinterpret_cast<float*>(hostBgra.data()+size_t(y)*rowBytes+size_t(x)*16);
        p[0]=0.2f; p[1]=0.8f; p[2]=1.5f; p[3]=0.75f; // BGRA straight HDR
    }
    void* devExt=ctx.allocate(hostBgra.size());
    ctx.upload(devExt,hostBgra.data(),hostBgra.size());

    PageView cpuExt{};
    cpuExt.rgba=hostBgra.data(); cpuExt.width=w; cpuExt.height=h; cpuExt.rowBytes=rowBytes;
    cpuExt.format=SA_PIXEL_AE_BGRA32F; cpuExt.pma=0; cpuExt.lockAlpha=true; cpuExt.windowed=true;
    cpuExt.originX=6; cpuExt.originY=8; cpuExt.refWidth=32; cpuExt.refHeight=32;
    PageView gpuExt=cpuExt;
    gpuExt.rgba=static_cast<const unsigned char*>(devExt);

    Plan plan(32,32,{Filter::linear,Alpha::premultiplied,2});
    plan.add(frame,{1,0,0,-1,16,16},0,0,{{0,0,32,32}});
    plan.bin();
    auto compareExternal=[&](Memory& memory) {
        comparePadded(ctx,plan,source->asset(),[&](void* dst,int stride) {
            device.render(memory,plan,source->asset(),dst,stride,ctx.queue,nullptr,{gpuExt});
        },{cpuExt});
    };
    compareExternal(ctx);
    // Zero static atlas uploads should occur when the only visible slot uses an external GPU texture.
    CHECK(device.metrics().uploads==before && device.metrics().scratchBytes>0);
    device.purge(ctx); // Force the next render to request scratch space again.
    // Also verify DeviceFull CPU fallback downloads external GPU_BGRA128 texture cleanly.
    struct OutOfVram : Memory {
        bool denied=false;
        void* allocate(size_t) override { denied=true;return nullptr; }
        void release(void*) noexcept override {}
    } noVram;
    compareExternal(noVram);
    CHECK(noVram.denied && !device.metrics().scratchBytes);
    ctx.release(devExt);
    device.purge(ctx);
    CHECK(ctx.blocks.empty());
}

template<class Context,class Factory>
void allocationPressure(Context& ctx,Factory make) {
    auto source=std::make_shared<Source>(fixture());
    auto player=source->checkout();
    auto frame=player.sample(Timeline(source->rig(),{}),0);
    Plan plan(37,19);
    plan.add(frame,fit(measure(frame),plan.width,plan.height));
    plan.bin();
    FrameKey key{{42},0,0,plan.width,plan.height};
    auto draw=[&](Renderer& renderer,Memory& memory) {
        comparePadded(ctx,plan,source->asset(),[&](void* dst,int stride) {
            renderer.render(memory,plan,source->asset(),dst,stride,ctx.queue,&key);
            CHECK(!renderer.restore(key,dst,stride,ctx.queue));
        });
    };
    // Neither the atlas nor a frame fits the cache budget.
    auto tiny=make(1);
    draw(*tiny,ctx);
    auto stats=tiny->metrics();
    CHECK(!stats.entries && !stats.textureBytes && !stats.frameBytes);
    tiny->purge(ctx);
    CHECK(ctx.blocks.empty());

    // Deny scratch after a successful atlas upload. The same draw should
    // finish on the CPU, release the atlas and leave no cache entry behind.
    struct Pressure : Memory {
        Context& ctx;
        size_t requests=0;
        explicit Pressure(Context& ctx):ctx(ctx) {}
        void* allocate(size_t n) override { return ++requests==1?ctx.allocate(n):nullptr; }
        void release(void* p) noexcept override { ctx.release(p); }
    } pressure(ctx);
    auto renderer=make(Renderer::defaultBudget);
    draw(*renderer,pressure);
    stats=renderer->metrics();
    CHECK(pressure.requests>=2 && !stats.scratchBytes && !stats.textureBytes && !stats.frameBytes);
    CHECK(ctx.blocks.empty());
    // The next checkout can use hardware and cache the frame again.
    comparePadded(ctx,plan,source->asset(),[&](void* dst,int stride) {
        renderer->render(ctx,plan,source->asset(),dst,stride,ctx.queue,&key);
        CHECK(renderer->metrics().scratchBytes>0);
    });
    comparePadded(ctx,plan,source->asset(),[&](void* dst,int stride) {
        CHECK(renderer->restore(key,dst,stride,ctx.queue));
    });
    renderer->purge(ctx);
    CHECK(ctx.blocks.empty());
}

// Keep the destructor out of the generic lambda. Apple Clang 16 can omit
// the definition of a local guard there in Objective-C++ builds.
template<class Release>
struct QueueGuard {
    Release release;
    ~QueueGuard() { release(); }
};

template<class Context,class Factory,class Block>
void cachedFrame(Context& ctx,void* second,Factory make,Block block) {
    auto source=std::make_shared<Source>(fixture());
    auto player=source->checkout();
    auto frame=player.sample(Timeline(source->rig(),{}),0);
    constexpr int w=39,h=27;
    // Fit exactly one cached frame.
    auto owner=make(w*h*16);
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
    auto other=ctx.allocate(w*h*16);
    Plan empty(w,h);
    empty.bin();
    auto allocations=ctx.allocations;
    // The caller must wait for its own output, without blocking another
    // AE render thread submitting work on an independent queue.
    auto stalled=[&](void* q,void* free,auto work) {
        std::future<void> frame,parallel;
        std::promise<void> entered;
        auto started=entered.get_future();
        std::future_status pending,ready;
        {
            // Release the queue even if starting the second thread fails.
            // Both futures must outlive the barrier or their destructors can deadlock.
            QueueGuard<decltype(block(q))> guard{block(q)};
            frame=std::async(std::launch::async,[&]{entered.set_value();work();});
            started.wait();
            pending=frame.wait_for(std::chrono::milliseconds(150));
            parallel=std::async(std::launch::async,[&] {
                // A busy cache entry must not stall another queue, even for
                // the same key. AE can redraw on a cache miss.
                CHECK(!renderer.restore(key,other,w*16,free));
                renderer.render(ctx,empty,source->asset(),other,w*16,free);
            });
            ready=parallel.wait_for(std::chrono::seconds(15));
        }
        frame.get();
        parallel.get();
        CHECK(pending==std::future_status::timeout);
        CHECK(ready==std::future_status::ready);
    };
    stalled(ctx.queue,second,[&] {renderer.render(ctx,plan,source->asset(),a,(w+2)*16,ctx.queue,&key);});
    stalled(second,ctx.queue,[&] {CHECK(renderer.restore(key,b,w*16,second));});
    renderer.render(ctx,empty,source->asset(),a,(w+2)*16,ctx.queue,&next);
    ctx.release(other);
    CHECK(ctx.allocations==allocations+2); // One cached frame and a second scratch buffer.
    CHECK(!renderer.restore(next,b,w*16-1,ctx.queue));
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

template<class Context,class Factory>
void concurrentAtlas(Context& ctx,void* second,Factory make) {
    auto source=std::make_shared<Source>(fixture());
    auto player=source->checkout();
    auto frame=player.sample(Timeline(source->rig(),{}),0);
    constexpr int w=97,h=53,count=32;
    Plan filled(w,h),empty(w,h);
    filled.add(frame,fit(measure(frame),w,h));
    filled.bin();
    empty.bin();
    auto& asset=source->asset();
    auto renderer=make(asset.textures[0].rgba.size());
    std::array<void*,count> outputs;
    for (auto& dst:outputs) dst=ctx.allocate(w*h*16);
    auto submit=[&](int thread,void* queue) {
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
    std::vector<SaColor> pixels(w*h);
    for (int i=0;i<count;++i) {
        ctx.download(pixels.data(),outputs[i],w*h*16);
        CHECK((pixels[h/2*w+w/2].a>0)==(i==0 || i%4>=2));
        ctx.release(outputs[i]);
    }
    CHECK(ctx.blocks.empty());
}
}
