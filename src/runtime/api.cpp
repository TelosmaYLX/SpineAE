#include "sae/language.h"
#if SAE_VERSION < 37
#include "legacy.h"
#else
#include "private.h"
#endif
#ifdef _WIN32
#include <windows.h>
#else
#include <malloc/malloc.h>
#endif
#include <cstdio>

namespace {
// The upstream parsers allocate a graph of raw objects before returning SkeletonData.
// A per-import heap reclaims partial graphs too, e.g. when a bounded binary read fails.
struct Arena {
    size_t bytes=0,importBytes=0;
#ifdef _WIN32
    HANDLE heap=HeapCreate(0,0,0);
    ~Arena() { if (heap) HeapDestroy(heap); }
    static HANDLE native(Arena* a) { return a?a->heap:GetProcessHeap(); }
#else
    malloc_zone_t* heap=malloc_create_zone(0,0);
    ~Arena() { if (heap) malloc_destroy_zone(heap); }
    static malloc_zone_t* native(Arena* a) { return a?a->heap:malloc_default_zone(); }
#endif
};
thread_local Arena* importing=nullptr;
struct ImportScope {
    Arena* previous=importing;
    explicit ImportScope(Arena* arena) { importing=arena; }
    ~ImportScope() { importing=previous; }
};
struct Instance : Arena, adapter::Runtime {};

// The existing aligned header also has room for the allocation size.
// Each runtime has one exclusive lease, including during load and teardown.
struct alignas(16) Block { Arena* arena;size_t bytes; };
static void* allocate(void* p,size_t size,bool clear=false) {
    auto* old=p?static_cast<Block*>(p)-1:nullptr;
    auto* arena=old?old->arena:importing;
    size_t previous=old?old->bytes:0;
    auto heap=Arena::native(arena);
    if (!size) {
        if (arena) arena->bytes-=previous;
#ifdef _WIN32
        if (old) HeapFree(heap,0,old);
#else
        if (old) malloc_zone_free(heap,old);
#endif
        return nullptr;
    }
    if (size>INT32_MAX) throw std::bad_alloc();
    auto bytes=size+sizeof(Block);
#ifdef _WIN32
    auto* result=static_cast<Block*>(old?HeapReAlloc(heap,0,old,bytes):HeapAlloc(heap,clear?HEAP_ZERO_MEMORY:0,bytes));
#else
    auto* result=static_cast<Block*>(old?malloc_zone_realloc(heap,old,bytes):
                                     clear?malloc_zone_calloc(heap,1,bytes):malloc_zone_malloc(heap,bytes));
#endif
    if (!result) throw std::bad_alloc();
    result->arena=arena;result->bytes=bytes;
    if (arena) arena->bytes=arena->bytes-previous+bytes;
    return result+1;
}

#if SAE_VERSION >= 37
class Extension final : public spine::DefaultSpineExtension {
    void* _alloc(size_t n,const char*,int) override { return allocate(nullptr,n); }
    void* _calloc(size_t n,const char*,int) override { return allocate(nullptr,n,true); }
    void* _realloc(void* p,size_t n,const char*,int) override { return allocate(p,n); }
    void _free(void* p,const char*,int) override { allocate(p,0); }
};

// Outlive the engine's lazily constructed source cache, including at AEX unload.
Extension extensionInstance;
#endif

template<class Function>
int32_t protect(SaError* error,Function f) noexcept {
    try { f(); return 1; }
    catch (const std::exception& e) {
        if (error) std::snprintf(error->text,sizeof(error->text),"%s",e.what());
    } catch (...) {
        if (error) std::snprintf(error->text,sizeof(error->text),"%s",sae::tr("Spine 运行时错误","Spine runtime error"));
    }
    return 0;
}

SaRuntime* create(const SaInput* input,SaError* error) {
    SaRuntime* result=nullptr;
    protect(error,[&]{
        if (!input || !input->bytes || input->size<=0) throw std::runtime_error(sae::tr("骨架为空","Empty skeleton"));
        auto runtime=std::make_unique<Instance>();
        if (!runtime->heap) throw std::bad_alloc();
        ImportScope scope(runtime.get());
        runtime->load(*input);
        runtime->importBytes=runtime->bytes+sizeof(Instance)+runtime->items.capacity()*sizeof(SaItem);
        result=runtime.release();
    });
    return result;
}
void destroy(SaRuntime* runtime) { delete static_cast<Instance*>(runtime); }
SaInfo info(const SaRuntime* runtime) {
    auto* instance=static_cast<const Instance*>(runtime);
    auto& d=*instance->data;
    return {instance->items.data(),uint32_t(instance->items.size()),
#if SAE_VERSION < 37
            0,0,d.width,d.height,instance->importBytes};
#elif SAE_VERSION == 37
            0,0,d.getWidth(),d.getHeight(),instance->importBytes};
#else
            d.getX(),d.getY(),d.getWidth(),d.getHeight(),instance->importBytes};
#endif
}
int32_t sample(SaRuntime* runtime,const SaSample* request,SaFrame* frame,SaError* error) {
    return protect(error,[&]{
        if (!request || !runtime || !frame || !request->resolve || !std::isfinite(request->seconds) ||
            std::abs(request->seconds)>1e7 || !(request->warmup>=0 && request->cycle_warmup>=0 &&
                request->warmup+request->cycle_warmup<=SA_MAX_WARMUP_SECONDS))
            throw std::runtime_error(sae::tr("时间范围无效","Invalid time range"));
        *frame={};
        auto* instance=static_cast<Instance*>(runtime);
#if SAE_VERSION < 37
        ImportScope scope(instance);
#endif
        instance->sample(*request,*frame);
    });
}
}

#if SAE_VERSION < 37
extern "C" void* saMalloc(size_t n) { return allocate(nullptr,n); }
extern "C" void* saRealloc(void* p,size_t n) { return allocate(p,n); }
extern "C" void saFree(void* p) { allocate(p,0); }
extern "C" void saInvalid() { throw std::runtime_error(sae::tr("二进制骨架不完整","Incomplete binary skeleton")); }
#else
spine::SpineExtension* spine::getDefaultExtension() {
    return &extensionInstance;
}
#endif

extern "C" const SaApi* SAE_GET_API(uint32_t abi) {
#if SAE_VERSION < 37
    constexpr bool extension=true;
#else
    // Initialize the upstream global once, before worker calls can race on it.
    static const auto* extension=[] {
        // World matrices are Y-up. Placement converts to AE's Y-down space once.
        spine::Bone::setYDown(false);
        return spine::SpineExtension::getInstance();
    }();
#endif
    static const SaApi api{SAE_ABI,sizeof(SaApi),SAE_VERSION,create,destroy,info,sample};
    return extension && abi==api.abi?&api:nullptr;
}
