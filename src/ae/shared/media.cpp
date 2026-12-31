#include "shared/media.h"
#include <cstring>
#include <mutex>

namespace sae::ae {
namespace {
std::mutex mutex;
std::map<std::string,Media> catalog;
uint64_t nextScan=0;
AEGP_ProjectH lastProject=nullptr;
bool hasMedia=false;
std::shared_ptr<const WorkingSpace> color=std::make_shared<WorkingSpace>();
std::vector<uint8_t> takeBytes(SPBasicSuite* basic,AEGP_MemHandle handle) {
    std::vector<uint8_t> result;
    if (!handle) return result;
    Suite<AEGP_MemorySuite1> mem(basic,kAEGPMemorySuite,kAEGPMemorySuiteVersion1);
    AEGP_MemSize size=0;
    void* bytes=nullptr;
    if (!mem->AEGP_GetMemHandleSize(handle,&size) && size && !mem->AEGP_LockMemHandle(handle,&bytes)) {
        auto* p=static_cast<const uint8_t*>(bytes);
        result.assign(p,p+size);
        mem->AEGP_UnlockMemHandle(handle);
    }
    mem->AEGP_FreeMemHandle(handle);
    return result;
}
std::string colorText(SPBasicSuite* basic,AEGP_MemHandle handle) {
    auto bytes=takeBytes(basic,handle);
    if (bytes.empty()) return {};
    if (bytes.size()>=2 && !bytes[1]) {
        auto ptr=reinterpret_cast<const A_UTF16Char*>(bytes.data());
        return utf8(fromUnicode(ptr,bytes.size()/sizeof(A_UTF16Char)));
    }
    auto ptr=reinterpret_cast<const char*>(bytes.data());
    return {ptr,strnlen(ptr,bytes.size())};
}
}
fs::path footagePath(SPBasicSuite* basic,const FootageSuite& api,AEGP_ItemH item) {
    AEGP_FootageH footage=nullptr;
    AEGP_MemHandle handle=nullptr;
    AEGP_FootageSignature sig{};
    if (!item || api->AEGP_GetMainFootageFromItem(item,&footage) || !footage ||
        api->AEGP_GetFootageSignature(footage,&sig) || sig==AEGP_FootageSignature_SOLID ||
        api->AEGP_GetFootagePath(footage,0,AEGP_FOOTAGE_MAIN_FILE_INDEX,&handle)) return {};
    return fs::u8path(utf8(takeText(basic,handle)));
}
int compareFootagePaths(const fs::path& a,const fs::path& b) {
#ifdef _WIN32
    return _wcsicmp(a.c_str(),b.c_str());
#else
    // Distinct assets can differ only by case on a case-sensitive APFS volume.
    return a.compare(b);
#endif
}
std::string mediaTag(SPBasicSuite* basic,const Suite<AEGP_ItemSuite9>& items,AEGP_ItemH item) {
    AEGP_MemHandle comment=nullptr;
    if (items->AEGP_GetItemComment(item,&comment)) return {};
    auto tag=utf8(takeText(basic,comment));
    return tag.rfind(mediaPrefix,0)==0?tag:std::string{};
}
std::shared_ptr<const WorkingSpace> workingSpace() {
    return std::atomic_load(&color);
}
// AE can return the project's fallback gamma profile even when Working Space is None.
// Read the actual project setting during the main-thread media scan, never in render.
static std::optional<bool> unmanagedProject(SPBasicSuite* basic,AEGP_PluginID id) {
    Suite<AEGP_UtilitySuite6> util(basic,kAEGPUtilitySuite,kAEGPUtilitySuiteVersion6);
    // Sequence setup can run inside AE's modal Open Project progress dialog.
    A_Boolean available=false;
    if (modalDialogOpen(basic) || util->AEGP_IsScriptingAvailable(&available) || !available)
        return std::nullopt;
    auto result=runScript(basic,id,"app.project.workingSpace");
    if (!result || !result.hasValue) return std::nullopt;
    return result.value.empty() || result.value=="None";
}
bool refreshColor(SPBasicSuite* basic,AEGP_PluginID id,AEGP_CompH comp) {
#ifdef kAEGPColorSettingsSuiteVersion5
    Suite<AEGP_ColorSettingsSuite5> settings(basic,kAEGPColorSettingsSuite,kAEGPColorSettingsSuiteVersion5,true);
    if (!settings) return true;
    auto next=std::make_shared<WorkingSpace>();
    A_Boolean ocio=false;
    AEGP_MemHandle handle=nullptr;
    if (!settings->AEGP_IsOCIOColorManagementUsed(id,&ocio) && ocio) {
        if (!settings->AEGPD_GetOCIOWorkingColorSpace(id,&handle))
            next->ocio=colorText(basic,handle);
        if (!settings->AEGP_GetOCIOConfigurationFilePath(id,&handle))
            next->config=colorText(basic,handle);
        if (!next->config.empty()) next->configStamp=fileStamp(fs::u8path(next->config));
        else if (!settings->AEGP_GetOCIOConfigurationFile(id,&handle)) {
            auto text=colorText(basic,handle);
            if (text.find("ocio_profile_version")!=text.npos) next->configText=std::move(text);
        }
    } else if (auto unmanaged=unmanagedProject(basic,id); !unmanaged) {
        return false;
    } else if (!*unmanaged) {
        AEGP_ColorProfileP profile=nullptr;
        if (!settings->AEGP_GetNewWorkingSpaceColorProfile(id,comp,&profile) && profile) {
            A_FpShort gamma=0;
            next->linear=!settings->AEGP_GetColorProfileApproximateGamma(profile,&gamma) && std::abs(gamma-1)<.001;
            auto err=settings->AEGP_GetNewICCProfileFromColorProfile(id,profile,&handle);
            settings->AEGP_DisposeColorProfile(profile);
            if (!err) next->icc=takeBytes(basic,handle);
        }
    }
    std::atomic_store(&color,std::shared_ptr<const WorkingSpace>(std::move(next)));
#else
    (void)basic;(void)id;(void)comp;
#endif
    return true;
}
void publishMedia(const std::string& tag,Media media) {
    std::lock_guard lock(mutex);
    catalog[tag]=std::move(media);
}

// Item and layer handles live only for this main-thread scan. Render workers
// see a coherent set of file paths, including replacements made in AE.
void refreshMedia(SPBasicSuite* basic,AEGP_PluginID id,MediaScan scan) {
    Suite<AEGP_ProjSuite6> projects(basic,kAEGPProjSuite,kAEGPProjSuiteVersion6);
    AEGP_ProjectH project=nullptr;
    if (projects->AEGP_GetProjectByIndex(0,&project) || !project) return;
    auto now=milliseconds();
    bool sameProject=project==lastProject;
    static bool colorPending=false;
    static std::optional<AEGP_TimeStamp> scanned;
    Suite<AEGP_RenderSuite5> render(basic,kAEGPRenderSuite,kAEGPRenderSuiteVersion5);
    AEGP_TimeStamp stamp{};
    SAE_CHECK(render->AEGP_GetCurrentTimestamp(&stamp));
    bool sameStamp=sameProject && scanned && !std::memcmp(&stamp,&*scanned,sizeof(stamp));
    if (scan!=MediaScan::force && sameStamp && (!colorPending || scan==MediaScan::sequence || now<nextScan))
        return;
    Suite<AEGP_ItemSuite9> items(basic,kAEGPItemSuite,kAEGPItemSuiteVersion9);
    Suite<AEGP_CompSuite10> comps(basic,kAEGPCompSuite,kAEGPCompSuiteVersion10);
    Suite<AEGP_LayerSuite8> layers(basic,kAEGPLayerSuite,kAEGPLayerSuiteVersion8);
    FootageSuite footage(basic,kAEGPFootageSuite,kAEGPFootageSuiteVersion5);
    std::map<std::string,Media> next;
    bool deferred=false;
    AEGP_CompH colorComp=nullptr;
    AEGP_ItemH item=nullptr;
    SAE_CHECK(items->AEGP_GetFirstProjItem(project,&item));
    while (item) {
        AEGP_ItemH current=item;
        SAE_CHECK(items->AEGP_GetNextProjItem(project,current,&item));
        AEGP_ItemType type{};
        SAE_CHECK(items->AEGP_GetItemType(current,&type));
        if (type!=AEGP_ItemType_COMP) continue;
        AEGP_CompH comp=nullptr;
        if (!colorComp) {
            SAE_CHECK(comps->AEGP_GetCompFromItem(current,&comp));
            colorComp=comp;
        }
        auto tag=mediaTag(basic,items,current);
        if (tag.empty()) continue;
        if (!comp) SAE_CHECK(comps->AEGP_GetCompFromItem(current,&comp));
        A_long count=0;
        SAE_CHECK(layers->AEGP_GetCompNumLayers(comp,&count));
        auto& media=next[tag];
        for (A_long i=0;i<count;++i) {
            AEGP_LayerH layer=nullptr;
            AEGP_ItemH src=nullptr;
            AEGP_MemHandle name=nullptr;
            SAE_CHECK(layers->AEGP_GetCompLayerByIndex(comp,i,&layer));
            SAE_CHECK(layers->AEGP_GetLayerSourceItem(layer,&src));
            if (!src || items->AEGP_GetItemType(src,&type) || type!=AEGP_ItemType_FOOTAGE) continue;
            SAE_CHECK(layers->AEGP_GetLayerName(id,layer,&name,nullptr));
            auto key=utf8(takeText(basic,name));
            auto path=footagePath(basic,footage,src);
            if (key==skeletonName) media.file=path;
            else if (key==atlasName) media.links.atlas=path;
            else if (key.rfind(imagePrefix,0)==0) media.links.images[key.substr(imagePrefix.size())]=path;
        }
    }
    if (colorComp) deferred=!refreshColor(basic,id,colorComp);
    hasMedia=!next.empty();
    // Keep the paths for subsequent layers. Retry color on the first idle after
    // loading and at the normal scan interval if scripting stays unavailable.
    colorPending=deferred;
    nextScan=deferred && scan!=MediaScan::idle ? 0 : now+(hasMedia?1500:2500);
    std::lock_guard lock(mutex);
    catalog.swap(next);
    lastProject=project;
    scanned=stamp;
}
std::optional<Media> projectMedia(const std::string& tag) {
    if (tag.empty()) return {};
    std::lock_guard lock(mutex);
    auto it=catalog.find(tag);
    if (it==catalog.end()) return {};
    return it->second;
}
std::optional<Media> resolveMedia(const Binding& b) {
    if (b.file.empty()) return {};
    auto media=b.media.empty()?std::optional<Media>{Media{b.file}}:projectMedia(b.media);
    if (!media || media->file.empty()) return {};
    // Different layers can share an AE footage source but select different rigs.
    media->links.skeleton=b.skeleton;
    return media;
}
static Media requireMedia(const Binding& b) {
    auto media=resolveMedia(b);
    if (!media || media->file.empty()) throw std::runtime_error(tr("找不到骨架文件","Skeleton file not found."));
    return std::move(*media);
}
std::shared_ptr<Source> boundSource(const Binding& b,bool reload) {
    auto media=requireMedia(b);
    return openSource(media.file,b.generation+reload,media.links);
}

std::shared_ptr<Source> frameSource(const Binding& b,double time) {
    if (b.parts.empty()) return boundSource(b);
    // AE can release one band before collecting its siblings. Remember
    // the source weakly, not the transient pre-render object. Bound reuse
    // even on a stopped playhead so external edits remain detectable.
    struct Batch {
        Media media;
        uint64_t generation;
        double time;
        uint64_t expires;
        std::weak_ptr<Source> source;
    };
    static thread_local std::optional<Batch> pending;
    auto media=requireMedia(b);
    auto now=milliseconds();
    if (pending && pending->time==time && pending->generation==b.generation &&
        now<pending->expires && pending->media==media)
        if (auto source=pending->source.lock()) return source;
    auto source=openSource(media.file,b.generation,media.links);
    pending=Batch{std::move(media),b.generation,time,now+100,source};
    return source;
}
}
