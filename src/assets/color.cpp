#include "sae/language.h"
#include "internal.h"
#include <lcms2.h>
#include <OpenColorIO/OpenColorIO.h>
#include <sstream>
#include <mutex>
#include <map>
#include <list>
#include <algorithm>
#include <memory>
#include <stdexcept>

namespace sae {
uint64_t WorkingSpace::revision() const {
    uint64_t id=linear;
    for (uint8_t v:icc) id=(id^v)*1099511628211ull;
    for (uint8_t v:ocio) id=(id^v)*1099511628211ull;
    for (uint8_t v:config) id=(id^v)*1099511628211ull;
    for (uint8_t v:configText) id=(id^v)*1099511628211ull;
    return id^configStamp;
}
namespace {
using Profile=std::unique_ptr<void,decltype(&cmsCloseProfile)>;
Profile profile(const std::vector<uint8_t>& bytes,bool allowGray=false) {
    Profile p(bytes.empty()?cmsCreate_sRGBProfile():cmsOpenProfileFromMem(bytes.data(),cmsUInt32Number(bytes.size())),cmsCloseProfile);
    if (!p || (cmsGetColorSpace(p.get())!=cmsSigRgbData && !(allowGray && cmsGetColorSpace(p.get())==cmsSigGrayData)))
        throw std::runtime_error(allowGray?sae::tr("需要 RGB 或灰度颜色配置","An RGB or grayscale color profile is required"):sae::tr("需要 RGB 颜色配置","An RGB color profile is required"));
    return p;
}
Profile outputProfile(const WorkingSpace& space) {
    auto p=profile(space.icc);
    if (space.linear) {
        auto curve=cmsBuildGamma(nullptr,1);
        for (auto tag:{cmsSigRedTRCTag,cmsSigGreenTRCTag,cmsSigBlueTRCTag})
            cmsWriteTag(p.get(),tag,curve);
        cmsFreeToneCurve(curve);
    }
    return p;
}
namespace OCIO=OCIO_NAMESPACE;
OCIO::ConstConfigRcPtr configuration(const WorkingSpace& space) {
    if (space.ocio.empty()) return {};
    if (!space.config.empty()) return OCIO::Config::CreateFromFile(space.config.c_str());
    if (!space.configText.empty()) {
        std::istringstream input(space.configText);
        return OCIO::Config::CreateFromStream(input);
    }
    return OCIO::Config::CreateFromFile("ocio://default");
}
std::string inputSpace(const OCIO::Config& config,const Texture& t) {
    auto path=t.path.u8string();
    if (t.icc.empty() && !config.filepathOnlyMatchesDefaultRule(path.c_str()))
        return config.getColorSpaceFromFilepath(path.c_str());
    for (auto name:{"sRGB - Texture","Utility - sRGB - Texture","srgb_texture","sRGB",OCIO::ROLE_TEXTURE_PAINT})
        if (auto cs=config.getColorSpace(name)) return cs->getName();
    if (!t.icc.empty()) throw std::runtime_error(sae::tr("OCIO 配置缺少 sRGB 贴图空间","OCIO configuration lacks an sRGB texture space"));
    return config.getColorSpaceFromFilepath(path.c_str());
}
struct TransformSet {
    std::string file,text;
    uint64_t stamp;
    OCIO::ConstConfigRcPtr config;
    std::mutex mutex;
    std::map<std::pair<std::string,std::string>,OCIO::ConstCPUProcessorRcPtr> processors;
    explicit TransformSet(const WorkingSpace& s)
        :file(s.config),text(s.configText),stamp(s.configStamp),config(configuration(s)) {}
    OCIO::ConstCPUProcessorRcPtr processor(const Texture& t,const std::string& output) {
        std::lock_guard lock(mutex);
        auto key=std::make_pair(inputSpace(*config,t),output);
        auto it=processors.find(key);
        if (it!=processors.end()) return it->second;
        auto p=config->getProcessor(key.first.c_str(),output.c_str())->getDefaultCPUProcessor();
        if (processors.size()>=64) processors.erase(processors.begin());
        processors.emplace(key,p);
        return p;
    }
};
std::shared_ptr<TransformSet> transforms(const WorkingSpace& s) {
    if (s.ocio.empty()) return {};
    static std::mutex mutex;
    static std::list<std::shared_ptr<TransformSet>> cache;
    std::lock_guard lock(mutex);
    auto it=std::find_if(cache.begin(),cache.end(),[&](const auto& item) {
        return item->stamp==s.configStamp && item->file==s.config && item->text==s.configText;
    });
    if (it==cache.end()) {
        cache.push_front(std::make_shared<TransformSet>(s));
        if (cache.size()>4) cache.pop_back();
    } else cache.splice(cache.begin(),cache,it);
    return cache.front();
}
void convert(const Texture& t,Texture& result,cmsHPROFILE dest,bool pma,
             const std::shared_ptr<TransformSet>& config,const std::string& working) {
    result.channelBytes=4;
    result.pma=pma;
    size_t table=assets::indexBytes(t);
    size_t count=table?(t.rgba.size()-table)/(4*t.channelBytes):size_t(t.width)*t.height;
    result.rgba.resize(table+count*16);
    if (table) {
        auto src=reinterpret_cast<const uint32_t*>(t.rgba.data());
        auto out=reinterpret_cast<uint32_t*>(result.rgba.data());
        for (size_t i=0;i<table/4;++i)
            if (src[i]) out[i]=uint32_t(src[i]-table/(4*t.channelBytes)+table/16);
    }
    if (!count) return;
    auto dst=reinterpret_cast<float*>(result.rgba.data()+table);
    auto bytes=t.rgba.data()+table;
    auto words=reinterpret_cast<const uint16_t*>(bytes);
    for (size_t i=0;i<count*4;i+=4) {
        for (int k=0;k<4;++k) dst[i+k]=t.channelBytes==2?words[i+k]/65535.f:bytes[i+k]/255.f;
        if (pma && dst[i+3]>0) for (int k=0;k<3;++k) dst[i+k]/=dst[i+3];
    }
    if (!config || !t.icc.empty()) {
        auto src=profile(t.icc,true);
        bool gray=cmsGetColorSpace(src.get())==cmsSigGrayData;
        std::unique_ptr<void,decltype(&cmsDeleteTransform)> transform(
            cmsCreateTransform(src.get(),gray?TYPE_GRAYA_FLT:TYPE_RGBA_FLT,dest,TYPE_RGBA_FLT,INTENT_RELATIVE_COLORIMETRIC,
                               cmsFLAGS_COPY_ALPHA|cmsFLAGS_NOCACHE),cmsDeleteTransform);
        if (!transform) throw std::runtime_error(sae::tr("无法转换贴图颜色 ","Cannot convert texture colors for ")+t.path.filename().u8string());
        if (gray) {
            // Decoders expand gray to RGB. Pack one channel and alpha in bounded batches.
            float samples[2048];
            for (size_t start=0;start<count;) {
                auto n=std::min<size_t>(count-start,std::size(samples)/2);
                auto out=dst+start*4;
                for (size_t i=0;i<n;++i) {
                    samples[2*i]=out[4*i];
                    samples[2*i+1]=out[4*i+3];
                }
                cmsDoTransform(transform.get(),samples,out,cmsUInt32Number(n));
                start+=n;
            }
        } else cmsDoTransform(transform.get(),dst,dst,cmsUInt32Number(count));
    }
    if (config) {
        auto processor=config->processor(t,working);
        OCIO::PackedImageDesc pixels(dst,t.width,t.height,4);
        processor->apply(pixels);
    }
    // Restore association before filtering. At zero coverage only authored
    // additive RGB survives, even when the transform lifts black.
    if (pma) for (size_t i=0;i<count*4;i+=4) {
        float a=dst[i+3];
        if (!a && (t.channelBytes==2?(words[i]|words[i+1]|words[i+2]):(bytes[i]|bytes[i+1]|bytes[i+2]))) continue;
        for (int k=0;k<3;++k) dst[i+k]*=a;
    }
}
}
Asset workingTextures(const Asset& source,const WorkingSpace& space,Alpha alpha,uint64_t revision) {
    Asset result;
    result.path=source.path;
    result.revision=revision;
    result.regions=source.regions;
    auto profile=space.revision();
    std::shared_ptr<const WorkingSpace> shared;
    auto config=transforms(space);
    auto dest=profile?outputProfile(space):Profile(nullptr,cmsCloseProfile);
    for (auto& t:source.textures) {
        bool pma=alpha==Alpha::automatic?t.pma:alpha==Alpha::premultiplied;
        auto& page=result.textures.emplace_back();
        page.path=t.path;page.width=t.width;page.height=t.height;page.sampling=t.sampling;
        if (t.stream) {
            if (!shared) shared=std::make_shared<WorkingSpace>(space);
            page.stream=assets::workingStream(t,shared,profile,alpha);
            page.pma=pma;
            page.channelBytes=profile?4:t.channelBytes;
            continue;
        }
        if (t.rgba.empty()) continue;
        page.blockShift=t.blockShift;
        if (profile) convert(t,page,dest.get(),pma,config,space.ocio);
        else {
            page.channelBytes=t.channelBytes;page.pma=pma;
            page.rgba.assign(t.rgba.begin(),t.rgba.begin()+(t.blockShift?t.rgba.size():t.baseBytes()));
        }
    }
    buildMipmaps(result);
    return result;
}
}
