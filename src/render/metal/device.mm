#import <Metal/Metal.h>
#include "../packed.h"
#include <unistd.h>

namespace sae::gpu {
namespace {
#include "raster.metallib.inc"

id<MTLBuffer> buffer(const void* p) {
    return (__bridge id<MTLBuffer>)const_cast<void*>(p);
}

// Private GPU buffers cannot be mapped. Wrap a page-aligned span of the
// caller's host allocation for the duration of a synchronous transfer.
struct Staging {
    Memory& memory;
    void* allocation=nullptr;
    id<MTLBuffer> shared=nil;
    explicit Staging(Memory& mem):memory(mem) {}
    void prepare(id<MTLDevice> device,size_t bytes) {
        const size_t page=getpagesize(),length=(bytes+page-1)&~(page-1);
        allocation=memory.allocateHost(length+page-1);
        if (!allocation) throw DeviceFull();
        auto aligned=(reinterpret_cast<uintptr_t>(allocation)+page-1)&~(page-1);
        shared=[device newBufferWithBytesNoCopy:reinterpret_cast<void*>(aligned)
                                          length:length options:MTLResourceStorageModeShared deallocator:nil];
        if (!shared) throw DeviceFull();
    }
    ~Staging() {
        shared=nil;
        if (allocation) memory.releaseHost(allocation);
    }
};

void complete(id<MTLCommandBuffer> commands,std::unique_lock<std::mutex>* parallel=nullptr) {
    [commands commit];
    if (parallel) parallel->unlock();
    [commands waitUntilCompleted];
    if (commands.status!=MTLCommandBufferStatusCompleted) throw DeviceFull();
}
id<MTLBlitCommandEncoder> blit(id<MTLCommandBuffer> commands) {
    auto encoder=[commands blitCommandEncoder];
    if (!encoder) throw DeviceFull();
    return encoder;
}
void copyRows(id<MTLCommandBuffer> commands,int width,int height,
              id<MTLBuffer> src,size_t from,id<MTLBuffer> dst,size_t to,
              size_t srcOffset=0,size_t dstOffset=0) {
    size_t row=size_t(width)*sizeof(SaColor);
    auto copy=blit(commands);
    if (row==from && row==to) {
        [copy copyFromBuffer:src sourceOffset:srcOffset toBuffer:dst destinationOffset:dstOffset size:row*height];
    } else {
        for (int y=0;y<height;++y)
            [copy copyFromBuffer:src sourceOffset:srcOffset+from*y toBuffer:dst destinationOffset:dstOffset+to*y size:row];
    }
    [copy endEncoding];
}

class Metal final : public PackedRenderer {
    id<MTLDevice> device;
    id<MTLComputePipelineState> plain,grouped;

    id<MTLCommandBuffer> begin(void* queue) const {
        auto q=(__bridge id<MTLCommandQueue>)queue;
        if (q.device!=device) throw std::invalid_argument("Metal queue does not belong to the render device");
        auto commands=[q commandBuffer];
        if (!commands) throw DeviceFull();
        return commands;
    }
    void checkWorld(const void* ptr,int width,int height,int stride) const {
        auto world=buffer(ptr);
        size_t row=size_t(width)*sizeof(SaColor);
        if (width<=0 || height<=0 || stride<0 || stride%4 || size_t(stride)<row ||
            world.device!=device || world.length<size_t(height-1)*stride+row)
            throw std::invalid_argument("Invalid Metal BGRA world");
    }

    // CPU fallback may follow a failed host allocation. Retry only the staging
    // allocation, then reuse that buffer after each synchronous transfer.
    template<class Copy>
    void stagedRows(Memory& mem,size_t row,int height,Copy copy) {
        for (int rows=height;;rows/=2) {
            Staging stage(mem);
            try { stage.prepare(device,row*rows); }
            catch (const std::bad_alloc&) {
                if (rows==1) throw;
                continue;
            }
            for (int y=0;y<height;y+=rows) {
                @autoreleasepool { copy(stage.shared,y,std::min(rows,height-y)); }
            }
            return;
        }
    }

    // Shared and managed buffers can receive CPU writes in place. For private
    // storage, keep the upload in the same command buffer as its first use.
    template<class Write>
    void write(Staging& stage,id<MTLBuffer> target,size_t bytes,Write fill) {
        if (target.device!=device || bytes>target.length) throw DeviceFull();
        if (target.storageMode==MTLStorageModePrivate) {
            stage.prepare(device,bytes);
            fill(static_cast<unsigned char*>(stage.shared.contents));
        } else {
            fill(static_cast<unsigned char*>(target.contents));
            if (target.storageMode==MTLStorageModeManaged) [target didModifyRange:NSMakeRange(0,bytes)];
        }
    }
    void upload(Memory& mem,void* queue,Buffer atlas,const std::vector<Transfer>& writes) override {
        Staging stage(mem);
        auto target=buffer(atlas.data);
        write(stage,target,atlas.size,[&](unsigned char* pixels) {
            for (auto& w:writes) std::memcpy(pixels+w.offset,w.src,w.bytes);
        });
        if (stage.shared) {
            auto commands=begin(queue);
            auto copy=blit(commands);
            [copy copyFromBuffer:stage.shared sourceOffset:0 toBuffer:target destinationOffset:0 size:atlas.size];
            [copy endEncoding];
            complete(commands);
        }
    }
    bool execute(Memory& mem,void* queue,const Batch& batch,std::unique_lock<std::mutex>* parallel) override {
        auto& d=batch.d;
        auto packet=buffer(batch.scratch);
        auto& bytes=batch.packet.bytes;
        Staging stage(mem);
        write(stage,packet,bytes.size(),[&](unsigned char* dst) {
            std::memcpy(dst,bytes.data(),bytes.size());
        });
        auto commands=begin(queue);
        if (stage.shared || !batch.worlds.empty()) {
            auto copy=blit(commands);
            if (stage.shared)
                [copy copyFromBuffer:stage.shared sourceOffset:0 toBuffer:packet destinationOffset:0 size:bytes.size()];
            for (auto& w:batch.worlds)
                [copy copyFromBuffer:buffer(w.src) sourceOffset:0 toBuffer:packet destinationOffset:w.offset size:w.bytes];
            [copy endEncoding];
        }
        auto kernel=d.grouped?grouped:plain;
        auto encoder=[commands computeCommandEncoder];
        if (!encoder) throw DeviceFull();
        [encoder setComputePipelineState:kernel];
        [encoder setBuffer:packet offset:0 atIndex:0];
        // A replacement-only or empty frame has no resident atlas.
        [encoder setBuffer:(batch.atlas?buffer(batch.atlas):packet) offset:0 atIndex:1];
        [encoder setBuffer:buffer(batch.dst) offset:0 atIndex:2];
        [encoder setBytes:&d length:sizeof(d) atIndex:3];
        size_t tx=std::min<size_t>(d.tileSize,kernel.threadExecutionWidth);
        size_t ty=std::min<size_t>(d.tileSize,kernel.maxTotalThreadsPerThreadgroup/tx);
        [encoder dispatchThreadgroups:MTLSizeMake((d.width+tx-1)/tx,(d.height+ty-1)/ty,1)
                threadsPerThreadgroup:MTLSizeMake(tx,ty,1)];
        [encoder endEncoding];
        if (batch.cache)
            copyRows(commands,d.width,d.height,buffer(batch.dst),d.stride,buffer(batch.cache),d.width*16);
        complete(commands,parallel);
        return batch.cache!=nullptr;
    }
    bool read(void* queue,const CachedImage& image,void* dst,int stride) override {
        @autoreleasepool {
            auto& key=image.key;
            checkWorld(dst,key.width,key.height,stride);
            try {
                auto commands=begin(queue);
                copyRows(commands,key.width,key.height,buffer(image.pixels.data),key.width*16,buffer(dst),stride);
                complete(commands);
                return true;
            } catch (const DeviceFull&) { return false; }
        }
    }

public:
    Metal(id<MTLDevice> gpu,size_t budget):PackedRenderer(budget),device(gpu) {
        if (!device) throw std::runtime_error("Missing Metal device");
        auto data=dispatch_data_create(sae_metallib,sizeof(sae_metallib),nullptr,DISPATCH_DATA_DESTRUCTOR_DEFAULT);
        NSError* error=nil;
        auto library=[device newLibraryWithData:data error:&error];
        if (!library) throw std::runtime_error(error.localizedDescription.UTF8String ?: "Cannot load Metal library");
        auto pipeline=[&](NSString* name) {
            auto fn=[library newFunctionWithName:name];
            if (!fn) throw std::runtime_error("Missing Metal raster kernel");
            NSError* failure=nil;
            auto state=[device newComputePipelineStateWithFunction:fn error:&failure];
            if (!state) throw std::runtime_error(failure.localizedDescription.UTF8String ?: "Cannot create Metal pipeline");
            return state;
        };
        plain=pipeline(@"spineRasterPlain");
        grouped=pipeline(@"spineRasterGrouped");
    }
    void render(Memory& mem,const Plan& plan,const Asset& asset,void* dst,int stride,void* queue,
                const FrameKey* key,const std::vector<PageView>& external) override {
        @autoreleasepool {
            if (!queue) throw std::invalid_argument("Missing Metal command queue");
            checkWorld(dst,plan.width,plan.height,stride);
            for (auto& p:external) if (p.rgba && p.width>0 && p.height>0)
                checkWorld(p.rgba,p.width,p.height,p.rowBytes?p.rowBytes:p.width*16);
            try {
                draw(mem,plan,asset,dst,stride,queue,key,external);
                return;
            } catch (const std::bad_alloc&) {
                purge(mem);
            }
            // The host has already checked out GPU worlds. Cross the device
            // boundary only on a failed allocation or command buffer.
            cpuFallback(plan,asset,external,[&](const PageView& page,unsigned char* pixels,size_t row) {
                size_t pitch=page.rowBytes?page.rowBytes:row;
                stagedRows(mem,row,page.height,[&](id<MTLBuffer> stage,int y,int n) {
                    auto commands=begin(queue);
                    copyRows(commands,page.width,n,buffer(page.rgba),pitch,stage,row,y*pitch);
                    complete(commands);
                    std::memcpy(pixels+y*row,stage.contents,n*row);
                });
            },[&](const SaColor* pixels,int row) {
                stagedRows(mem,row,plan.height,[&](id<MTLBuffer> stage,int y,int n) {
                    std::memcpy(stage.contents,pixels+size_t(y)*plan.width,size_t(n)*row);
                    auto commands=begin(queue);
                    copyRows(commands,plan.width,n,stage,row,buffer(dst),stride,0,size_t(y)*stride);
                    complete(commands);
                });
            });
        }
    }
};
}

std::unique_ptr<Renderer> makeMetal(void* device,size_t budget) {
    @autoreleasepool {
        return std::make_unique<Metal>((__bridge id<MTLDevice>)device,budget);
    }
}
}
