#pragma once
#include "sae/render.h"
#include <memory>
#include <array>

namespace sae::gpu {
// The owner supplies memory for its current device, including opaque GPU buffers.
struct Memory {
    virtual ~Memory()=default;
    virtual void* allocate(size_t bytes)=0;
    virtual void release(void* address) noexcept=0;
    // Metal wraps page-aligned spans of host storage for private-buffer transfers.
    virtual void* allocateHost(size_t bytes) { return ::operator new(bytes); }
    virtual void releaseHost(void* address) noexcept { ::operator delete(address); }
};
// The caller identifies all samples and render settings. The region is
// independent of destination pitch, which can change between AE checkouts.
struct FrameKey {
    std::array<uint32_t,4> state;
    int x,y,width,height;
    bool operator==(const FrameKey& k) const {
        return state==k.state && x==k.x && y==k.y && width==k.width && height==k.height;
    }
};
struct Metrics {
    size_t frameBytes=0,hits=0;
    size_t textureBytes=0,scratchBytes=0,entries=0,uploads=0,evictions=0;
};
struct Renderer {
    static constexpr size_t defaultBudget=384ull<<20;
    virtual ~Renderer()=default;
    // A cache hit or successful render completes the GPU output before
    // returning it to the host. On a miss the caller must redraw the frame.
    virtual bool restore(const FrameKey&,void* deviceBgra,int stride,void* queue)=0;
    virtual void render(Memory&,const Plan&,const Asset&,void* deviceBgra,int stride,void* queue,
                        const FrameKey* key=nullptr,const std::vector<PageView>& external={})=0;
    virtual Metrics metrics() const=0;
    virtual void purge(Memory&) noexcept=0;
};
std::unique_ptr<Renderer> makeOpenCL(void* context,void* device,size_t budget=Renderer::defaultBudget);
std::unique_ptr<Renderer> makeMetal(void* device,size_t budget=Renderer::defaultBudget);

class Cuda final : public Renderer {
public:
    // AE supplies its device context explicitly. Standalone callers can keep one current.
    explicit Cuda(size_t budget=defaultBudget,void* context=nullptr);
    ~Cuda() override;
    Cuda(const Cuda&)=delete;
    Cuda& operator=(const Cuda&)=delete;
    bool restore(const FrameKey&,void* deviceBgra,int stride,void* stream) override;
    void render(Memory&,const Plan&,const Asset&,void* deviceBgra,int stride,void* stream,
                const FrameKey* key=nullptr,const std::vector<PageView>& external={}) override;
    Metrics metrics() const override;
    void purge(Memory&) noexcept override;
private:
    struct State;
    std::unique_ptr<State> state;
};
}
