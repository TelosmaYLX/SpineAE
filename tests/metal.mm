// Import MacTypes before the GPU test helpers bring sae::Point and sae::Marker into scope.
#import <Metal/Metal.h>
#include "gpu_cases.h"
#include <map>
#include <mutex>
#include <unistd.h>

namespace {
// Keep all Objective-C ownership here. The renderer only borrows the device,
// queues and worlds, just as it does inside After Effects.
struct Context : Memory {
    id<MTLDevice> device;
    id<MTLCommandQueue> commands,second;
    void* queue;
    MTLResourceOptions options;
    struct Block { id<MTLBuffer> buffer; };
    std::mutex mutex;
    std::map<void*,Block> blocks;
    size_t allocations=0;

    Context(id<MTLDevice> device,MTLResourceOptions storage)
        :device(device),commands([device newCommandQueue]),second([device newCommandQueue]),
         queue((__bridge void*)commands),options(storage) {
        CHECK(commands && second);
    }
    void* allocate(size_t bytes) override {
        auto buffer=[device newBufferWithLength:bytes options:options];
        CHECK(buffer);
        auto address=(__bridge void*)buffer;
        std::lock_guard guard(mutex);
        CHECK(blocks.emplace(address,Block{buffer}).second);
        ++allocations;
        return address;
    }
    void release(void* address) noexcept override {
        std::lock_guard guard(mutex);
        if (!blocks.erase(address)) std::terminate();
    }
    void copy(id<MTLBuffer> dst,id<MTLBuffer> src,size_t bytes) {
        @autoreleasepool {
            auto command=[commands commandBuffer];
            auto encoder=[command blitCommandEncoder];
            CHECK(encoder && src.length>=bytes && dst.length>=bytes);
            [encoder copyFromBuffer:src sourceOffset:0 toBuffer:dst destinationOffset:0 size:bytes];
            [encoder endEncoding];
            [command commit];
            [command waitUntilCompleted];
            CHECK(command.status==MTLCommandBufferStatusCompleted);
        }
    }
    void upload(void* dst,const void* src,size_t bytes) {
        auto buffer=(__bridge id<MTLBuffer>)dst;
        if (buffer.storageMode==MTLStorageModePrivate) {
            auto staging=[device newBufferWithBytes:src length:bytes options:MTLResourceStorageModeShared];
            copy(buffer,staging,bytes);
        } else std::memcpy(buffer.contents,src,bytes);
    }
    void download(void* dst,void* src,size_t bytes) {
        auto buffer=(__bridge id<MTLBuffer>)src;
        if (buffer.storageMode==MTLStorageModePrivate) {
            auto staging=[device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
            copy(staging,buffer,bytes);
            buffer=staging;
        }
        std::memcpy(dst,buffer.contents,bytes);
    }
};

void compare(Renderer& renderer,Context& ctx,const Source& source,const Plan& plan,int repeat) {
    comparePadded(ctx,plan,source.asset(),[&](void* dst,int stride) {
        for (int i=0;i<repeat;++i) renderer.render(ctx,plan,source.asset(),dst,stride,ctx.queue);
        CHECK(renderer.metrics().scratchBytes>0); // A CPU fallback cannot pass as a Metal draw.
    });
}

void stagingPressure(id<MTLDevice> device,Renderer& renderer) {
    struct Limited : Context {
        using Context::Context;
        int denied=0,acquired=0,released=0;
        void* allocateHost(size_t bytes) override {
            // Reject the original private packet upload, then allow one aligned
            // page at a time. Exercise both host allocation failure conventions.
            if (!denied || bytes>2*size_t(getpagesize())) {
                if (++denied%2) throw std::bad_alloc();
                return nullptr;
            }
            ++acquired;
            return Memory::allocateHost(bytes);
        }
        void releaseHost(void* address) noexcept override {
            ++released;
            Memory::releaseHost(address);
        }
    } ctx(device,MTLResourceStorageModePrivate);

    constexpr int w=67,h=41,pitch=w+2;
    std::vector<SaColor> pixels(pitch*(h-1)+w);
    for (int y=0;y<h;++y) for (int x=0;x<w;++x)
        pixels[y*pitch+x]={x/float(w),y/float(h),.5f,1};
    auto src=ctx.allocate(pixels.size()*16);
    ctx.upload(src,pixels.data(),pixels.size()*16);
    PageView cpu{};
    cpu.width=w;cpu.height=h;cpu.rowBytes=pitch*16;
    cpu.windowed=true;cpu.format=SA_PIXEL_AE_BGRA32F;
    cpu.rgba=reinterpret_cast<const unsigned char*>(pixels.data());
    auto gpu=cpu;
    gpu.rgba=static_cast<const unsigned char*>(src);
    auto source=std::make_shared<Source>(fixture());
    auto player=source->checkout();
    auto frame=player.sample(Timeline(source->rig(),{}),0);
    Plan plan(w,h);
    plan.add(frame,fit(measure(frame),w,h),0,0,{{0,0,w,h}});
    plan.bin();
    CHECK(plan.materials.size()==1 && plan.materials.front().page==-1);
    FrameKey key{{42},0,0,w,h};
    comparePadded(ctx,plan,source->asset(),[&](void* dst,int stride) {
        renderer.render(ctx,plan,source->asset(),dst,stride,ctx.queue,&key,{gpu});
        CHECK(!renderer.metrics().scratchBytes && !renderer.restore(key,dst,stride,ctx.queue));
    },{cpu});
    ctx.release(src);
    CHECK(ctx.denied>=3 && ctx.acquired==2 && ctx.released==ctx.acquired);
    CHECK(ctx.blocks.empty());
}

void exercise(id<MTLDevice> device,MTLResourceOptions storage,const fs::path& root) {
    Context ctx(device,storage);
    auto make=[&](size_t budget){return makeMetal((__bridge void*)device,budget);};
    auto renderer=make(Renderer::defaultBudget);
    if (storage==MTLResourceStorageModePrivate) stagingPressure(device,*renderer);
    externalTextures(ctx,*renderer);
    streamedLevels(ctx,*renderer);
    mipmaps(ctx,*renderer);
    blends(ctx,*renderer);
    allocationPressure(ctx,make);
    auto second=(__bridge void*)ctx.second;
    cachedFrame(ctx,second,make,[](void* queue) {
        auto commands=(__bridge id<MTLCommandQueue>)queue;
        auto gate=[commands commandBuffer];
        CHECK(gate);
        [gate enqueue]; // Reserve an earlier position on this queue until the guard commits it.
        return [gate]{[gate commit];};
    });
    concurrentAtlas(ctx,second,make);
    Plan empty(19,17);
    empty.bin();
    compare(*renderer,ctx,Source(fixture()),empty,1);
    if (!root.empty()) {
        size_t before=renderer->metrics().uploads;
        samples(ctx,*renderer,openSource(root/"3.8/spineboy__export/spineboy-pro.skel"),
                              openSource(root/"4.2/spineboy__export/spineboy-pro.skel"));
        CHECK(renderer->metrics().uploads==before+2);
    }
    renderer->purge(ctx);
    CHECK(ctx.blocks.empty());
}
}

int main(int argc,char** argv) {
    @autoreleasepool {
        auto device=MTLCreateSystemDefaultDevice();
        if (!device) {
            std::cout<<"No Metal device available\n";
            return 77;
        }
        return runTest([&] {
            std::cout<<"Metal "<<device.name.UTF8String<<std::endl;
            exercise(device,MTLResourceStorageModePrivate,argc>1?argv[1]:"");
            exercise(device,MTLResourceStorageModeShared,{});
        });
    }
}
