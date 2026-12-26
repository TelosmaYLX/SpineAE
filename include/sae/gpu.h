#pragma once
#include "sae/render.h"
#include <memory>
#include <array>

namespace sae::gpu {
// The owner supplies memory for its current device. AE allocations never use cuMemAlloc.
struct Memory {
    virtual ~Memory()=default;
    virtual void* allocate(size_t bytes)=0;
    virtual void release(void* address) noexcept=0;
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
class Cuda {
public:
    static constexpr size_t defaultBudget=384ull<<20;
    // AE supplies its device context explicitly. Standalone callers can keep one current.
    explicit Cuda(size_t budget=defaultBudget,void* context=nullptr);
    ~Cuda();
    Cuda(const Cuda&)=delete;
    Cuda& operator=(const Cuda&)=delete;
    bool restore(const FrameKey&,void* deviceBgra,int stride,void* stream);
    void render(Memory&,const Plan&,const Asset&,void* deviceBgra,int stride,void* stream,
                const FrameKey* key=nullptr,const std::vector<PageView>& external={});
    Metrics metrics() const;
    void purge(Memory&) noexcept;
private:
    struct State;
    std::unique_ptr<State> state;
};
}
