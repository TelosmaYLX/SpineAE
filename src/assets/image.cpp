#include "sae/language.h"
#include "internal.h"
#include <webp/decode.h>
#include <cstring>
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <atomic>
#include <exception>
#include <future>
#include <list>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace sae {
using Microsoft::WRL::ComPtr;
// A source and its color variants share one bounded cache. Renderers hold
// cropped pixels by shared ownership while other frames can evict them.
struct TextureStream {
    struct Entry {
        size_t page;
        int x,y,w,h;
        uint64_t profile;
        Alpha alpha;
        std::shared_ptr<const Texture> image;
    };
    struct Cache {
        std::mutex mutex;
        size_t bytes=0;
        std::atomic<size_t> resident{0};
        std::list<std::shared_ptr<const Texture>> decoded;
        std::list<Entry> regions;
        size_t budget=512ull<<20,share=3072ull<<20;
        size_t limit() const { return std::min(budget,share); }
        void trim() {
            while (bytes>limit() || regions.size()>2048) {
                bytes-=regions.back().image->rgba.capacity();
                regions.pop_back();
            }
            // Keep at most three recently decoded sheets within the shared
            // source budget. Region images take priority over whole pages.
            size_t used=bytes;
            size_t count=0;
            for (auto it=decoded.begin();it!=decoded.end();++it) {
                size_t size=(*it)->rgba.capacity();
                if (++count>3 || used+size>share || used+size>budget+(512ull<<20)) {
                    decoded.erase(it,decoded.end());break;
                }
                used+=size;
            }
            resident=used;
        }
    };
    std::shared_ptr<Cache> cache;
    size_t page;
    std::shared_ptr<std::vector<uint8_t>> encoded;
    bool pma;
    std::shared_ptr<const WorkingSpace> space;
    uint64_t profile=0;
    Alpha alpha=Alpha::automatic;
    struct Page {
        std::mutex gate;
        std::weak_ptr<Texture> decoded;
        bool bgra=false;
    };
    std::shared_ptr<Page> state=std::make_shared<Page>();
};
struct TextureWarmup {
    std::once_flag started;
    std::atomic<bool> stop{false};
    std::atomic<size_t> next{0};
    std::vector<std::future<void>> workers;
    ~TextureWarmup() {
        stop=true;
        for (auto& worker:workers) worker.wait();
    }
};
namespace {
struct Apartment {
    HRESULT code = CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ~Apartment() { if (SUCCEEDED(code)) CoUninitialize(); }
};
void checkWic(HRESULT hr,const fs::path& file) {
    if (FAILED(hr)) throw std::runtime_error(sae::tr("图片读写失败 ","Image I/O failed for ") + file.filename().u8string());
}
ComPtr<IWICImagingFactory> makeFactory(const fs::path& file) {
    ComPtr<IWICImagingFactory> factory;
    checkWic(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)),file);
    return factory;
}

// In a premultiplied texture no channel can exceed alpha. Ignore near-opaque rounding noise.
bool detectPma(const Texture& t) {
    auto& pixels=t.rgba;
    size_t edges=0, straight=0;
    for (size_t i=t.channelBytes-1;i<pixels.size();i+=4*t.channelBytes) {
        int a = pixels[i+3*t.channelBytes];
        if (a >= 250) continue;
        auto v = std::max({pixels[i],pixels[i+t.channelBytes],pixels[i+2*t.channelBytes]});
        if (v > a+2) {
            if (++straight>=8) return false;
        } else if (a>0 && a<128 && v>0) ++edges;
    }
    return edges>straight;
}
void webp(Texture& t,const std::vector<uint8_t>& bytes) {
    if (!WebPGetInfo(bytes.data(),bytes.size(),&t.width,&t.height))
        throw std::runtime_error(sae::tr("WebP 文件无效","Invalid WebP file"));
    t.rgba.resize(t.baseBytes());
    if (!WebPDecodeRGBAInto(bytes.data(),bytes.size(),t.rgba.data(),t.rgba.size(),4*t.width))
        throw std::runtime_error(sae::tr("WebP 解码失败","Cannot decode WebP"));
    for (size_t pos=12;pos+8<=bytes.size();) {
        uint32_t length;
        std::memcpy(&length,&bytes[pos+4],4);
        if (length>bytes.size()-pos-8) break;
        if (!std::memcmp(&bytes[pos],"ICCP",4)) {
            t.icc.assign(bytes.begin()+pos+8,bytes.begin()+pos+8+length);
            break;
        }
        pos+=8+size_t(length)+(length&1);
    }
}
void tga(Texture& t,const std::vector<uint8_t>& b) {
    if (b.size()<18 || b[1] || (b[2]!=2 && b[2]!=10) || (b[16]!=24 && b[16]!=32))
        throw std::runtime_error(sae::tr("需要 24 或 32 位真彩 TGA","A 24-bit or 32-bit true color TGA is required"));
    t.width=b[12]+256*b[13];t.height=b[14]+256*b[15];
    size_t pos=18+b[0],stride=b[16]/8,count=size_t(t.width)*t.height;
    auto bad=std::runtime_error(sae::tr("TGA 数据无效","Invalid TGA data"));
    if (!count || count>UINT_MAX/4 || pos>b.size() || count>(b.size()-pos)*128) throw bad;
    t.rgba.resize(t.baseBytes());
    for (size_t i=0;i<count;) {
        if (pos>=b.size()) throw bad;
        int packet=b[2]==10?b[pos++]:0;
        size_t n=(packet&127)+1;
        bool run=packet&128;
        if (n>count-i || (run?1:n)*stride>b.size()-pos) throw bad;
        for (size_t j=0;j<n;++j,++i) {
            size_t x=i%t.width,y=i/t.width;
            if (b[17]&16) x=t.width-1-x;
            if (!(b[17]&32)) y=t.height-1-y;
            auto dst=&t.rgba[4*(y*t.width+x)];
            dst[0]=b[pos+2];dst[1]=b[pos+1];dst[2]=b[pos];dst[3]=stride==4?b[pos+3]:255;
            if (!run) pos+=stride;
        }
        if (run) pos+=stride;
    }
}
void windowsImage(IWICImagingFactory& factory,Texture& tex,std::vector<uint8_t>* bytes,bool header,bool* bgra) {
    auto& path=tex.path;
    ComPtr<IWICStream> input;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    if (bytes) {
        checkWic(factory.CreateStream(&input),path);
        checkWic(input->InitializeFromMemory(bytes->data(),DWORD(bytes->size())),path);
        checkWic(factory.CreateDecoderFromStream(input.Get(),nullptr,WICDecodeMetadataCacheOnDemand,&decoder),path);
    } else checkWic(factory.CreateDecoderFromFilename(path.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&decoder),path);
    checkWic(decoder->GetFrame(0,&frame),path);
    UINT width=0,height=0;
    checkWic(frame->GetSize(&width,&height),path);
    WICPixelFormatGUID format{};
    checkWic(frame->GetPixelFormat(&format),path);
    bool deep=format==GUID_WICPixelFormat64bppRGBA || format==GUID_WICPixelFormat64bppPRGBA ||
              format==GUID_WICPixelFormat48bppRGB || format==GUID_WICPixelFormat16bppGray ||
              format==GUID_WICPixelFormat64bppBGRA || format==GUID_WICPixelFormat48bppBGR;
    tex.channelBytes=deep?2:1;
    if (!width || !height || uint64_t(width)*height>UINT_MAX/(4*tex.channelBytes))
        throw std::runtime_error(sae::tr("贴图尺寸无效","Invalid texture dimensions"));
    tex.width=int(width);tex.height=int(height);
    if (header) return;
    IWICBitmapSource* pixels=frame.Get();
    if (bgra && format==GUID_WICPixelFormat32bppBGRA) {
        // A streamed PNG is mostly empty. Swizzle the occupied crop below.
        *bgra=true;
    } else {
        checkWic(factory.CreateFormatConverter(&converter),path);
        auto dest=deep?GUID_WICPixelFormat64bppRGBA:GUID_WICPixelFormat32bppRGBA;
        checkWic(converter->Initialize(frame.Get(),dest,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom),path);
        pixels=converter.Get();
    }
    tex.rgba.resize(tex.baseBytes());
    checkWic(pixels->CopyPixels(nullptr,width*4*tex.channelBytes,UINT(tex.rgba.size()),tex.rgba.data()),path);
    UINT count=0;
    if (SUCCEEDED(frame->GetColorContexts(0,nullptr,&count)) && count) {
        std::vector<ComPtr<IWICColorContext>> contexts(count);
        std::vector<IWICColorContext*> raw(count);
        for (UINT i=0;i<count;++i) {
            checkWic(factory.CreateColorContext(&contexts[i]),path);
            raw[i]=contexts[i].Get();
        }
        if (FAILED(frame->GetColorContexts(count,raw.data(),&count))) return;
        for (auto ctx:raw) {
            UINT size=0;
            if (FAILED(ctx->GetProfileBytes(0,nullptr,&size)) || !size) continue;
            tex.icc.resize(size);
            checkWic(ctx->GetProfileBytes(size,tex.icc.data(),&size),path);
            break;
        }
    }
}
Texture decodeOne(ComPtr<IWICImagingFactory>& factory,const fs::path& path,std::optional<bool> declared,
                  std::vector<uint8_t>* bytes=nullptr,bool header=false,bool* bgra=nullptr,
                  std::vector<uint8_t>* scratch=nullptr) {
    Texture tex{path};
    if (scratch) tex.rgba.swap(*scratch);
    auto ext=assets::lower(path.extension().u8string());
    if (ext==".tga" || ext==".webp") {
        auto data=bytes?std::vector<uint8_t>{}:assets::read(path);
        if (ext==".tga") tga(tex,bytes?*bytes:data);
        else webp(tex,bytes?*bytes:data);
    } else {
        if (!factory) factory=makeFactory(path);
        windowsImage(*factory.Get(),tex,bytes,header && declared.has_value(),bgra);
    }
    tex.pma=declared?*declared:detectPma(tex);
    return tex;
}

// Scan the crop directly on the decoded page. Never allocate or copy a
// full-size intermediate for a sparse attachment. Runs may cross rows.
bool packSparse(Texture& t,const uint8_t* pixels,size_t pitch) {
    constexpr unsigned shift=5;
    const size_t texel=4*t.channelBytes,block=texel<<shift,stride=t.width*texel;
    size_t size=t.baseBytes();
    if (size<16384) return false;
    static constexpr unsigned char zeros[16<<shift]{};
    size_t count=(size+block-1)/block;
    t.blockShift=shift;
    size_t indexBytes=assets::indexBytes(t);
    std::vector<uint8_t> packed(indexBytes);
    auto index=reinterpret_cast<uint32_t*>(packed.data());
    size_t end=indexBytes;
    for (int y=0;y<t.height;++y) {
        size_t pos=y*stride;
        size_t i=pos/block;
        for (size_t x=0;x<stride;++i) {
            size_t n=std::min(block-((pos+x)&(block-1)),stride-x);
            if (!index[i] && std::memcmp(pixels+y*pitch+x,zeros,n)) {
                if (end+block>size*3/4) { t.blockShift=0;return false; }
                index[i]=uint32_t(end/texel);
                end+=block;
            }
            x+=n;
        }
    }
    packed.resize(end);
    index=reinterpret_cast<uint32_t*>(packed.data());
    for (size_t i=0;i<count;++i) {
        if (!index[i]) continue;
        auto dst=packed.data()+index[i]*texel;
        size_t pos=i*block,n=std::min(block,size-pos);
        while (n) {
            size_t x=pos%stride,span=std::min(n,stride-x);
            std::memcpy(dst,pixels+(pos/stride)*pitch+x,span);
            dst+=span;pos+=span;n-=span;
        }
    }
    t.rgba.swap(packed);
    return true;
}
}

namespace assets {
std::vector<Texture> decodeBatch(const std::vector<std::pair<fs::path,std::optional<bool>>>& jobs,bool stream) {
    std::vector<Texture> out(jobs.size());
    if (jobs.empty()) return out;
    // Keep one MTA reference alive across the batch so Windows does not tear down COM between files.
    Apartment apartment;
    if (stream) {
        auto cache=std::make_shared<TextureStream::Cache>();
        ComPtr<IWICImagingFactory> factory;
        for (size_t i=0;i<jobs.size();++i) {
            auto& [path,pma]=jobs[i];
            auto bytes=std::make_shared<std::vector<uint8_t>>(read(path));
            auto t=decodeOne(factory,path,pma,bytes.get(),true);
            // Some formats and automatic PMA detection require a full decode.
            std::vector<uint8_t>().swap(t.rgba);
            t.stream=std::make_shared<TextureStream>(TextureStream{cache,i,bytes,t.pma});
            out[i]=std::move(t);
        }
        return out;
    }
    if (jobs.size()==1) {
        ComPtr<IWICImagingFactory> factory;
        out[0]=decodeOne(factory,jobs[0].first,jobs[0].second);
        return out;
    }
    const size_t cores=std::max<size_t>(1,std::thread::hardware_concurrency());
    const size_t workers=std::min<size_t>({jobs.size(),cores,4});
    std::atomic<size_t> next{0};
    std::atomic<bool> failed{false};
    std::mutex errorMutex;
    std::exception_ptr error;
    auto run=[&] {
        try {
            Apartment workerApartment;
            ComPtr<IWICImagingFactory> factory;
            for (;;) {
                if (failed.load(std::memory_order_relaxed)) break;
                size_t i=next.fetch_add(1,std::memory_order_relaxed);
                if (i>=jobs.size()) break;
                out[i]=decodeOne(factory,jobs[i].first,jobs[i].second);
            }
        } catch (...) {
            failed.store(true,std::memory_order_relaxed);
            std::lock_guard lock(errorMutex);
            if (!error) error=std::current_exception();
        }
    };
    std::vector<std::future<void>> threads;
    threads.reserve(workers-1);
    for (size_t w=1;w<workers;++w) threads.push_back(std::async(std::launch::async,run));
    run();
    for (auto& t : threads) t.get();
    if (error) std::rethrow_exception(error);
    return out;
}
size_t streamBytes(const Texture& t,bool includeRegions) {
    if (!t.stream) return 0;
    // All pages in the batch share the same decoded page and region cache.
    return t.stream->encoded->capacity()+(includeRegions && t.stream->page==0?t.stream->cache->resident.load():0);
}
std::shared_ptr<const TextureStream> workingStream(const Texture& t,std::shared_ptr<const WorkingSpace> space,
                                                   uint64_t profile,Alpha alpha) {
    auto stream=std::make_shared<TextureStream>(*t.stream);
    stream->space=std::move(space);
    // OCIO may select the input color space by the full file path.
    stream->profile=stream->space->ocio.empty()?profile:profile^fs::hash_value(t.path);
    stream->alpha=alpha;
    return stream;
}
}

namespace {
using Rect=std::array<int,4>;
std::shared_ptr<const Texture> readRegion(const Texture& page,Rect rect,std::shared_ptr<Texture>& decoded,
                                          std::vector<uint8_t>* scratch=nullptr) {
    bool preload=scratch!=nullptr;
    auto [x,y,w,h]=rect;
    auto& stream=page.stream;
    auto& path=page.path;
    auto width=page.width,height=page.height;
    if (!stream || x<0 || y<0 || w<=0 || h<=0 || w>width-x || h>height-y)
        throw std::runtime_error(sae::tr("图集区域越界 ","Atlas region out of bounds in ")+path.filename().u8string());
    auto& s=*stream;
    auto& cache=*s.cache;
    std::unique_lock lock(cache.mutex);
    auto& entries=cache.regions;
    auto find=[&]() -> std::shared_ptr<const Texture> {
        auto it=std::find_if(entries.begin(),entries.end(),[&](auto& e) {
            return e.page==s.page && e.x==x && e.y==y && e.w==w && e.h==h && e.profile==s.profile && e.alpha==s.alpha;
        });
        if (it==entries.end()) return {};
        if (!preload) entries.splice(entries.begin(),entries,it);
        return it->image;
    };
    if (auto hit=find()) return hit;
    lock.unlock();
    // Decode only once per page, without holding up any other sheet or hit.
    std::lock_guard gate(s.state->gate);
    lock.lock();
    if (auto hit=find()) return hit;
    lock.unlock();
    if (!decoded) decoded=s.state->decoded.lock();
    if (!decoded) {
        Apartment apartment;
        ComPtr<IWICImagingFactory> factory;
        decoded=std::make_shared<Texture>(decodeOne(factory,path,s.pma,s.encoded.get(),false,&s.state->bgra,scratch));
        s.state->decoded=decoded;
    }
    auto& raw=*decoded;
    Asset tile;
    tile.regions.push_back({{},0,0,0,w,h,w,h});
    auto& t=tile.textures.emplace_back();
    t.path=path;t.width=w;t.height=h;t.pma=raw.pma;t.sampling=page.sampling;t.channelBytes=raw.channelBytes;t.icc=raw.icc;
    size_t pitch=size_t(width)*4*raw.channelBytes;
    auto src=raw.rgba.data()+y*pitch+size_t(x)*4*raw.channelBytes;
    // OCIO receives a full image descriptor. For other color pipelines
    // convert only occupied blocks, before generating the mip pyramid.
    if ((s.space && !s.space->ocio.empty()) || !packSparse(t,src,pitch)) {
        size_t stride=size_t(w)*4*raw.channelBytes;
        t.rgba.resize(stride*h);
        for (int j=0;j<h;++j) std::memcpy(t.rgba.data()+j*stride,src+j*pitch,stride);
    }
    if (s.state->bgra)
        for (size_t i=assets::indexBytes(t);i<t.rgba.size();i+=4) std::swap(t.rgba[i],t.rgba[i+2]);
    if (s.space) tile=workingTextures(tile,*s.space,s.alpha,0);
    else buildMipmaps(tile);
    auto image=std::make_shared<Texture>(std::move(tile.textures.front()));
    lock.lock();
    if (!preload) {
        cache.decoded.remove(decoded);
        cache.decoded.push_front(decoded);
    }
    if (preload && cache.bytes+image->rgba.capacity()>cache.limit()) return {};
    entries.push_front({s.page,x,y,w,h,s.profile,s.alpha,image});
    cache.bytes+=image->rgba.capacity();
    cache.trim();
    return image;
}
}

std::shared_ptr<const Texture> Texture::region(int x,int y,int w,int h) const {
    std::shared_ptr<Texture> decoded;
    return readRegion(*this,{x,y,w,h},decoded);
}

bool Texture::sharesPixels(const std::weak_ptr<const TextureStream>& other) const {
    if (!stream) return false;
    auto prior=other.lock();
    return prior && stream->state==prior->state && stream->profile==prior->profile && stream->alpha==prior->alpha;
}

// Different skeletons can come with copies of the same packed atlas. Only
// intern immutable snapshots, after comparing every encoded byte. Paths,
// revisions, file watching and animation state remain local to each rig.
bool Asset::reuseAtlas(const Asset& other) {
    if (!warmup || !other.warmup || textures.size()!=other.textures.size() ||
        regions.size()!=other.regions.size() || !missing.empty() || !other.missing.empty()) return false;
    for (size_t i=0;i<textures.size();++i) {
        auto& a=textures[i];auto& b=other.textures[i];
        auto& x=a.sampling;auto& y=b.sampling;
        if (!a.stream || !b.stream || a.stream->page!=b.stream->page ||
            a.width!=b.width || a.height!=b.height || a.pma!=b.pma || a.channelBytes!=b.channelBytes ||
            a.path.extension()!=b.path.extension() || x.mip!=y.mip || x.mipNearest!=y.mipNearest ||
            x.minNearest!=y.minNearest || x.magNearest!=y.magNearest || x.repeat!=y.repeat || x.scale!=y.scale ||
            *a.stream->encoded!=*b.stream->encoded) return false;
    }
    for (size_t i=0;i<regions.size();++i) {
        auto& a=regions[i];auto& b=other.regions[i];
        if (a.page!=b.page || a.x!=b.x || a.y!=b.y || a.width!=b.width || a.height!=b.height || a.degrees!=b.degrees)
            return false;
    }
    for (size_t i=0;i<textures.size();++i) textures[i].stream=other.textures[i].stream;
    warmup=other.warmup;
    return true;
}

void Asset::shareRegionCache(size_t sources) const {
    if (!warmup || !sources) return;
    static const size_t pool=[] {
        MEMORYSTATUSEX memory{sizeof(memory)};
        return GlobalMemoryStatusEx(&memory)?std::min<size_t>(memory.ullTotalPhys/8,8ull<<30):size_t(512ull<<20);
    }();
    for (auto& page:textures) if (page.stream) {
        auto& cache=*page.stream->cache;
        std::lock_guard lock(cache.mutex);
        cache.share=pool/sources;
        cache.trim();
        return;
    }
}

void Asset::warmTextures(const WorkingSpace& space,Alpha alpha) const {
    if (!warmup) return;
    std::call_once(warmup->started,[&] {
        struct Job {
            Texture page;
            std::vector<std::pair<int,Rect>> areas;
        };
        auto jobs=std::make_shared<std::vector<Job>>();
        auto profile=space.revision();
        auto shared=std::make_shared<WorkingSpace>(space);
        size_t largest=0;
        for (size_t i=0;i<textures.size();++i) {
            auto& t=textures[i];
            if (!t.stream || t.stream->encoded->size()>t.baseBytes()/8) continue;
            Job job{t};
            if (profile || alpha!=Alpha::automatic) job.page.stream=assets::workingStream(t,shared,profile,alpha);
            for (auto& r:regions) if (size_t(r.page)==i) {
                bool turn=r.degrees==90 || r.degrees==270;
                // Spine sequences can use either an atlas index or a padded
                // numeric suffix. Prefer static parts and early frames first.
                int order=r.index;
                auto first=r.name.find_last_not_of("0123456789")+1;
                if (order<0 && first+1<r.name.size())
                    std::from_chars(r.name.data()+first,r.name.data()+r.name.size(),order);
                job.areas.emplace_back(order,Rect{r.x,r.y,turn?r.height:r.width,turn?r.width:r.height});
            }
            if (job.areas.empty()) continue;
            std::stable_sort(job.areas.begin(),job.areas.end(),[](auto& a,auto& b){return a.first<b.first;});
            largest=std::max(largest,t.baseBytes());
            jobs->push_back(std::move(job));
        }
        if (jobs->empty()) return;
        std::stable_sort(jobs->begin(),jobs->end(),[](auto& a,auto& b){return a.areas.front().first<b.areas.front().first;});
        MEMORYSTATUSEX memory{sizeof(memory)};
        if (!GlobalMemoryStatusEx(&memory)) return;
        size_t free=std::min(memory.ullAvailPhys,memory.ullAvailPageFile);
        size_t workers=std::min<size_t>({jobs->size(),8,std::thread::hardware_concurrency()/3,free/(largest*6)});
        if (!workers) return;
        auto& cache=*jobs->front().page.stream->cache;
        {
            std::lock_guard lock(cache.mutex);
            cache.budget=std::clamp<size_t>(free/8,512ull<<20,3072ull<<20);
        }
        // The source owns the workers and joins them on retirement. Keep
        // only page snapshots in the jobs so they cannot retain the source.
        auto* task=warmup.get();
        auto run=[jobs,task] {
            std::vector<uint8_t> scratch;
            while (!task->stop) {
                size_t j=task->next++;
                if (j>=jobs->size()) return;
                const auto& job=(*jobs)[j];
                std::shared_ptr<Texture> decoded;
                for (auto& [order,rect]:job.areas) {
                    if (task->stop || !readRegion(job.page,rect,decoded,&scratch)) return;
                }
                // Retain the large allocation only if no foreground reader
                // holds the page. The gate excludes new weak references.
                auto& state=*job.page.stream->state;
                std::lock_guard lock(state.gate);
                if (decoded && decoded.use_count()==1) {
                    state.decoded.reset();
                    scratch.swap(decoded->rgba);
                }
            }
        };
        try {
            task->workers.reserve(workers);
            for (size_t i=0;i<workers;++i)
                task->workers.push_back(std::async(std::launch::async,run));
        } catch (const std::system_error&) {
            // Thread creation is optional. Rendering also fetches on demand.
        }
    });
}

namespace assets {
void enableWarmup(Asset& asset) {
    asset.warmup=std::make_shared<TextureWarmup>();
}
}

Texture decode(const fs::path& path, std::optional<bool> declared) {
    Apartment apartment;
    ComPtr<IWICImagingFactory> factory;
    return decodeOne(factory,path,declared);
}

void writePng(const fs::path& path, int width, int height, const uint8_t* rgba) {
    Apartment apartment;
    auto factory=makeFactory(path);
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    checkWic(factory->CreateStream(&stream),path);
    checkWic(stream->InitializeFromFilename(path.c_str(),GENERIC_WRITE),path);
    checkWic(factory->CreateEncoder(GUID_ContainerFormatPng,nullptr,&encoder),path);
    checkWic(encoder->Initialize(stream.Get(),WICBitmapEncoderNoCache),path);
    checkWic(encoder->CreateNewFrame(&frame,nullptr),path);
    checkWic(frame->Initialize(nullptr),path);
    checkWic(frame->SetSize(width,height),path);
    auto format=GUID_WICPixelFormat32bppBGRA;
    checkWic(frame->SetPixelFormat(&format),path);
    if (format!=GUID_WICPixelFormat32bppBGRA) throw std::runtime_error(sae::tr("PNG 编码格式无效","Invalid PNG encoding"));
    std::vector<BYTE> row(width*4);
    for (int y=0;y<height;++y) {
        std::copy_n(rgba+size_t(y)*row.size(),row.size(),row.data());
        for (int x=0;x<width;++x) std::swap(row[4*x],row[4*x+2]);
        checkWic(frame->WritePixels(1,UINT(row.size()),UINT(row.size()),row.data()),path);
    }
    checkWic(frame->Commit(),path);
    checkWic(encoder->Commit(),path);
}
}
