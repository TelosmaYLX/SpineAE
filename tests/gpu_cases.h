#pragma once
#include "sae/gpu.h"
#include "check.h"
#include "stream_fixture.h"
#include "blend_fixture.h"

namespace {
using namespace sae;
using namespace sae::gpu;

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
    // The second region starts at a nonzero offset in the OpenCL atlas.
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
        Plan plan(32,32,{Filter::linear,Alpha::automatic,4});
        plan.add(frame,{.32f,.1f,.1f,.4f,16,16});
        plan.bin();
        compare(device,ctx,*source,plan,1);
        device.purge(ctx);
    }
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
    std::vector<unsigned char> hostBgra(size_t(rowBytes)*h,0);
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
    std::vector<SaColor> cpu(32*32),gpu(32*32);
    renderCpu(plan,source->asset().textures,{cpu.data(),32,32,32*16,Format::rgba32f},false,{cpuExt});

    void* dst=ctx.allocate(32*32*16);
    device.render(ctx,plan,source->asset(),dst,32*16,ctx.queue,nullptr,{gpuExt});
    ctx.download(gpu.data(),dst,32*32*16);
    // Zero static atlas uploads should occur when the only visible slot uses an external GPU texture.
    CHECK(device.metrics().uploads==before && device.metrics().scratchBytes>0);
    for (size_t i=0;i<cpu.size();++i) {
        CHECK_NEAR(gpu[i].b,cpu[i].r,2e-5f); CHECK_NEAR(gpu[i].g,cpu[i].g,2e-5f);
        CHECK_NEAR(gpu[i].r,cpu[i].b,2e-5f); CHECK_NEAR(gpu[i].a,cpu[i].a,2e-5f);
    }
    device.purge(ctx); // Force the next render to request scratch space again.
    // Also verify DeviceFull CPU fallback downloads external GPU_BGRA128 texture cleanly.
    struct OutOfVram : Memory {
        void* allocate(size_t) override { return nullptr; }
        void release(void*) noexcept override {}
    } noVram;
    std::vector<SaColor> fallback(32*32);
    ctx.upload(dst,fallback.data(),32*32*16);
    device.render(noVram,plan,source->asset(),dst,32*16,ctx.queue,nullptr,{gpuExt});
    ctx.download(fallback.data(),dst,32*32*16);
    for (size_t i=0;i<cpu.size();++i) {
        CHECK_NEAR(fallback[i].b,cpu[i].r,2e-5f); CHECK_NEAR(fallback[i].g,cpu[i].g,2e-5f);
        CHECK_NEAR(fallback[i].r,cpu[i].b,2e-5f); CHECK_NEAR(fallback[i].a,cpu[i].a,2e-5f);
    }
    ctx.release(dst);
    ctx.release(devExt);
    device.purge(ctx);
}
}
