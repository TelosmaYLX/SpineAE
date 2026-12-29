#include "project/actions.h"
#include "model/labels.h"
#include <cmath>
#include <future>
#include <objbase.h>

namespace sae::ae::project {
namespace {
void replaceLayerSource(const Session& h,AEGP_LayerH layer,AEGP_ItemH source) {
    AEGP_ItemH current=nullptr;
    SAE_CHECK(h.layers->AEGP_GetLayerSourceItem(layer,&current));
    if (current==source) return;
    A_long target=0;
    SAE_CHECK(h.items->AEGP_GetItemID(source,&target));
    // The frozen layer suite has no replaceSource. Use only numeric IDs,
    // preserving the original layer, expressions, animation and undo group.
    A_long id=h.compId(layer),index=0;
    SAE_CHECK(h.layers->AEGP_GetLayerIndex(layer,&index));
    auto code="(function(){var c=app.project.itemByID("+std::to_string(id)+"),l=c.layer("+
        std::to_string(index+1)+"),s=app.project.itemByID("+std::to_string(target)+");l.replaceSource(s,false);})()";
    auto result=runScript(h.basic,h.id,code.c_str(),false);
    if (!result) throw std::runtime_error(tr("更新 Spine 素材引用失败","Cannot update Spine asset links"));
    SAE_CHECK(h.layers->AEGP_GetLayerSourceItem(layer,&current));
    if (current!=source) throw std::runtime_error(tr("更新 Spine 素材引用失败","Cannot update Spine asset links"));
}
std::wstring nameOf(const Session& h,AEGP_ItemH item) {
    AEGP_MemHandle name=nullptr;
    SAE_CHECK(h.items->AEGP_GetItemName(h.id,item,&name));
    return takeText(h.basic,name);
}
struct PathLess {
    bool operator()(const fs::path& a,const fs::path& b) const {return _wcsicmp(a.c_str(),b.c_str())<0;}
};
struct Library {
    const Session& h;
    FootageSuite api{h.basic,kAEGPFootageSuite,kAEGPFootageSuiteVersion5};
    AEGP_ItemH root=nullptr,folder=nullptr;
    std::map<fs::path,AEGP_ItemH,PathLess> entries;
    std::map<fs::path,AEGP_FootageH,PathLess> pending;
    std::vector<AEGP_ItemH> folders;
    std::map<std::string,AEGP_ItemH> comps;
    explicit Library(const Session& host):h(host) {
        Suite<AEGP_ProjSuite6> projects(h.basic,kAEGPProjSuite,kAEGPProjSuiteVersion6);
        AEGP_ProjectH project=nullptr;
        SAE_CHECK(projects->AEGP_GetProjectByIndex(0,&project));
        AEGP_ItemH item=nullptr;
        SAE_CHECK(h.items->AEGP_GetFirstProjItem(project,&item));
        while (item) {
            AEGP_ItemH current=item;
            SAE_CHECK(h.items->AEGP_GetNextProjItem(project,current,&item));
            AEGP_ItemType type{};
            SAE_CHECK(h.items->AEGP_GetItemType(current,&type));
            if (type==AEGP_ItemType_FOOTAGE) {
                auto path=footagePath(h.basic,api,current);
                if (!path.empty()) entries.emplace(path,current);
            } else if (type==AEGP_ItemType_FOLDER) {
                folders.push_back(current);
                if (!root && nameOf(h,current)==L"SpineAE") {
                    AEGP_ItemH parent=nullptr,top=nullptr;
                    SAE_CHECK(projects->AEGP_GetProjectRootFolder(project,&top));
                    SAE_CHECK(h.items->AEGP_GetItemParentFolder(current,&parent));
                    if (!parent || parent==top) root=current;
                }
            } else if (type==AEGP_ItemType_COMP) {
                auto tag=mediaTag(h.basic,h.items,current);
                if (!tag.empty()) comps.emplace(tag,current);
            }
        }
    }
    ~Library() {
        for (auto& [path,foot]:pending) if (foot) api->AEGP_DisposeFootage(foot);
    }
    // Check all required importers before adding any folders or footage to AE.
    void prepare(const fs::path& file) {
        if (entries.count(file) || pending.count(file)) return;
        auto& foot=pending[file];
        if (api->AEGP_NewFootage(h.id,unicode(file.wstring()),nullptr,nullptr,
                AEGP_InterpretationStyle_NO_DIALOG_GUESS,nullptr,&foot) || !foot)
            throw std::runtime_error(tr("AE 无法导入 ","AE cannot import ")+file.filename().u8string()+tr("，请检查文件格式和内容",". Check the file format and contents."));
    }
    void group(const fs::path& file) {
        if (!root) SAE_CHECK(h.items->AEGP_CreateNewFolder(unicode(L"SpineAE"),nullptr,&root));
        auto found=entries.find(file);
        if (found!=entries.end()) {
            AEGP_ItemH parent=nullptr,grand=nullptr;
            SAE_CHECK(h.items->AEGP_GetItemParentFolder(found->second,&parent));
            if (parent && !h.items->AEGP_GetItemParentFolder(parent,&grand) && grand==root) folder=parent;
        }
        if (folder) return;
        std::set<std::wstring> names;
        for (auto item:folders) {
            AEGP_ItemH parent=nullptr;
            if (!h.items->AEGP_GetItemParentFolder(item,&parent) && parent==root) names.insert(nameOf(h,item));
        }
        auto name=file.stem().wstring();
        for (int n=2;names.count(name);++n) name=file.stem().wstring()+L" "+std::to_wstring(n);
        SAE_CHECK(h.items->AEGP_CreateNewFolder(unicode(name),root,&folder));
    }
    AEGP_ItemH add(const fs::path& file,bool proxy=false) {
        auto& item=entries[file];
        if (item) return item;
        auto& foot=pending.at(file);
        SAE_CHECK(api->AEGP_AddFootageToProject(foot,folder,&item));
        foot=nullptr;
        if (proxy) proxySkeleton(item);
        return item;
    }
    void proxySkeleton(AEGP_ItemH item) const {
        // AE expands native JSON into thousands of data properties on open,
        // even on a disabled layer. A solid has no external files. Collection,
        // relinking and the effect still use the original main footage.
        AEGP_FootageH proxy=nullptr;
        const AEGP_ColorVal color{1,0,0,0};
        if (api->AEGP_NewSolidFootage("SpineAE",1,1,&color,&proxy) || !proxy) return;
        if (api->AEGP_SetItemProxyFootage(proxy,item)) {
            api->AEGP_DisposeFootage(proxy);
            return;
        }
        SAE_CHECK(h.items->AEGP_SetItemUseProxy(item,true));
    }
};
}

std::map<fs::path,A_long> importSounds(const Session& h,const fs::path& skeleton,const std::set<fs::path>& files) {
    Library library(h);
    for (auto& file:files) library.prepare(file);
    if (!library.pending.empty()) library.group(skeleton);
    std::map<fs::path,A_long> ids;
    for (auto& file:files) {
        auto item=library.add(file);
        AEGP_ItemFlags flags{};
        SAE_CHECK(h.items->AEGP_GetItemFlags(item,&flags));
        if (!(flags&AEGP_ItemFlag_HAS_AUDIO)) throw std::runtime_error(tr("没有音轨 ","No audio track  ")+file.filename().u8string());
        SAE_CHECK(h.items->AEGP_GetItemID(item,&ids[file]));
    }
    return ids;
}

std::wstring assetTitle(const Binding& b) {
    auto title=b.file.stem().wstring();
    if (!b.skeleton.empty()) title+=L" ["+wide(b.skeleton)+L"]";
    return title;
}

static AEGP_ItemH importMedia(Library& library,const Comp& parent,Binding& b,const Asset& asset,int width,int height) {
    auto& h=parent.host;
    refreshColor(h.basic,h.id,parent.comp);
    asset.warmTextures(*workingSpace(),Alpha::automatic);
    const A_Time sourceDuration{10800,1}; // AE composition limit. Trim only the instance.
    Media media{asset.path};
    media.links.atlas=asset.atlas;
    for (auto& tex:asset.textures)
        if (!tex.path.empty() && fs::is_regular_file(tex.path)) media.links.images[tex.key]=tex.path;
    // A shared source comp is immutable. Replacing one instance must not affect its siblings.
    if (!library.comps.empty()) refreshMedia(h.basic,h.id,MediaScan::force);
    for (auto& [tag,item]:library.comps) {
        A_long w=0,heightInAE=0;
        A_Time duration{};
        SAE_CHECK(h.items->AEGP_GetItemDimensions(item,&w,&heightInAE));
        SAE_CHECK(h.items->AEGP_GetItemDuration(item,&duration));
        if (width!=w || height!=heightInAE || seconds(duration)+seconds(parent.frame)<seconds(sourceDuration)) continue;
        if (projectMedia(tag)==media) {
            b.media=tag;
            return item;
        }
    }
    library.prepare(asset.path);
    if (!asset.atlas.empty()) library.prepare(asset.atlas);
    for (auto& [key,path]:media.links.images) library.prepare(path);
    library.group(asset.path);
    std::vector<std::pair<std::wstring,AEGP_ItemH>> sources;
    // A dense skeleton can have a small atlas. AE's JSON property count
    // depends on the skeleton, independently of texture streaming.
    const bool json=!asset.header.binary && asset.projectVersion.empty();
    sources.emplace_back(wide(skeletonName),library.add(asset.path,json));
    if (!asset.atlas.empty()) sources.emplace_back(wide(atlasName),library.add(asset.atlas));
    for (auto& [key,path]:media.links.images) sources.emplace_back(wide(imagePrefix)+wide(key),library.add(path));

    AEGP_CompH comp=nullptr;
    A_Ratio aspect{1,1},rate{A_long(parent.frame.scale),A_u_long(parent.frame.value)};
    auto title=assetTitle(b);
    SAE_CHECK(h.comps->AEGP_CreateComp(library.folder,unicode(title),width,height,&aspect,&sourceDuration,&rate,&comp));
    AEGP_ItemH item=nullptr;
    SAE_CHECK(h.comps->AEGP_GetItemFromComp(comp,&item));
    for (auto it=sources.rbegin();it!=sources.rend();++it) {
        AEGP_LayerH layer=nullptr;
        // Adding JSON directly expands the entire skeleton into AE data
        // properties. Keep the same footage dependency on a plain AV layer.
        bool replace=json && it->second==sources.front().second;
        if (replace && sources.size()==1) {
            // Missing images can leave no ordinary footage to borrow.
            // Create a temporary AV source, then remove only that solid.
            AEGP_ColorVal color{1,0,0,0};
            SAE_CHECK(h.comps->AEGP_CreateSolidInComp(unicode(L"SpineAE"),1,1,&color,comp,&sourceDuration,&layer));
            AEGP_ItemH temporary=nullptr;
            SAE_CHECK(h.layers->AEGP_GetLayerSourceItem(layer,&temporary));
            replaceLayerSource(h,layer,it->second);
            SAE_CHECK(h.items->AEGP_DeleteItem(temporary));
        } else {
            SAE_CHECK(h.layers->AEGP_AddLayer(replace?sources[1].second:it->second,comp,&layer));
            if (replace) replaceLayerSource(h,layer,it->second);
        }
        SAE_CHECK(h.layers->AEGP_SetLayerName(layer,unicode(it->first)));
        // Disabled source layers do not invalidate AE's cached frames on Replace Footage.
        SAE_CHECK(h.layers->AEGP_SetLayerFlag(layer,AEGP_LayerFlag_VIDEO_ACTIVE,true));
    }
    GUID guid{};
    wchar_t buffer[40]{};
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid,buffer,40)) throw std::runtime_error(tr("生成素材标识失败","Cannot create asset ID"));
    b.media=mediaPrefix+utf8(buffer);
    SAE_CHECK(h.items->AEGP_SetItemComment(item,unicode(wide(b.media))));
    publishMedia(b.media,std::move(media));
    return item;
}

static AEGP_ItemH findSolid(const Session& h,int width,int height) {
    Suite<AEGP_ProjSuite6> projects(h.basic,kAEGPProjSuite,kAEGPProjSuiteVersion6);
    FootageSuite footage(h.basic,kAEGPFootageSuite,kAEGPFootageSuiteVersion5);
    AEGP_ProjectH project=nullptr;
    SAE_CHECK(projects->AEGP_GetProjectByIndex(0,&project));
    AEGP_ItemH item=nullptr;
    SAE_CHECK(h.items->AEGP_GetFirstProjItem(project,&item));
    while (item) {
        AEGP_ItemH current=item;
        SAE_CHECK(h.items->AEGP_GetNextProjItem(project,current,&item));
        AEGP_ItemType type{};
        if (h.items->AEGP_GetItemType(current,&type) || type!=AEGP_ItemType_FOOTAGE) continue;
        AEGP_FootageH foot=nullptr;
        AEGP_FootageSignature sig{};
        if (footage->AEGP_GetMainFootageFromItem(current,&foot) || !foot ||
            footage->AEGP_GetFootageSignature(foot,&sig) || sig!=AEGP_FootageSignature_SOLID) continue;
        A_long w=0,heightInAE=0;
        if (h.items->AEGP_GetItemDimensions(current,&w,&heightInAE) || w!=width || heightInAE!=height) continue;
        AEGP_MemHandle comment=nullptr;
        if (!h.items->AEGP_GetItemComment(current,&comment) && utf8(takeText(h.basic,comment))==solidTag)
            return current;
    }
    return nullptr;
}

int importAsset(const Comp& comp,const fs::path& file,std::vector<std::string>* missing,
                std::optional<bool> importToAE,const std::vector<std::string>& skeletons) {
    auto& h=comp.host;
    auto path=fs::absolute(file).lexically_normal();
    const bool link=importToAE.value_or(autoImportMedia());
    // Parse every selected rig before writing layers. AE can prepare JSON
    // footage on its main thread while the engine loads the source.
    struct Import {
        std::shared_ptr<Source> source;
        Binding binding;
    };
    auto loading=std::async(link?std::launch::async:std::launch::deferred,[&] {
        std::vector<Import> ready;
        for (auto& name:skeletons) {
            AssetLinks links;
            links.skeleton=name;
            auto source=openSource(path,1,links);
            ready.push_back({source,{}});
            ready.back().binding.attach(*source,true);
        }
        return ready;
    });
    std::optional<Library> library;
    if (link) {
        library.emplace(h);
        if (!_wcsicmp(path.extension().c_str(),L".json")) {
            try { library->prepare(path); }
            catch (const std::runtime_error&) {
                // Prefer the skeleton diagnostic if both importers reject this JSON.
                loading.get();
                throw;
            }
        }
    }
    auto ready=loading.get();
    if (missing) missing->clear();
    if (!link) refreshColor(h.basic,h.id,comp.comp);
    for (auto& [source,b]:ready) {
        if (!link) source->asset().warmTextures(*workingSpace(),Alpha::automatic);
        if (missing) for (auto& image:source->rig().missing)
            missing->push_back(b.skeleton.empty()?image:b.skeleton+" / "+image);
    }
    auto solid=link?nullptr:findSolid(h,comp.width,comp.height);
    Undo undo(h,labels::importAnimation());
    int id=0;
    for (auto& [source,b]:ready) {
        auto item=link?importMedia(*library,comp,b,source->asset(),comp.width,comp.height):solid;
        auto fx=Instance::create(comp,assetTitle(b),item);
        fx->write(b);
        if (!source->rig().physics.empty()) bindWorld(*fx);
        comp.select(fx->layer);
        id=h.layerId(fx->layer);
    }
    return id;
}

void bindMedia(Instance& fx,Binding& b,const Asset& asset) {
    auto& h=fx.host;
    Comp comp(h,fx.layer);
    Library library(h);
    auto source=importMedia(library,comp,b,asset,fx.width,fx.height);
    replaceSource(fx,source);
}

void detachMedia(Instance& fx) {
    auto& h=fx.host;
    AEGP_ItemH current=nullptr;
    SAE_CHECK(h.layers->AEGP_GetLayerSourceItem(fx.layer,&current));
    if (!current || mediaTag(h.basic,h.items,current).empty()) return;
    AEGP_MemHandle layerName=nullptr,sourceName=nullptr;
    SAE_CHECK(h.layers->AEGP_GetLayerName(h.id,fx.layer,&layerName,&sourceName));
    auto custom=takeText(h.basic,layerName),fallback=takeText(h.basic,sourceName);
    AEGP_ItemH solid=findSolid(h,fx.width,fx.height);
    if (!solid) {
        Comp comp(h,fx.layer);
        AEGP_LayerH temp=nullptr;
        const AEGP_ColorVal color{1,0,0,0};
        SAE_CHECK(h.comps->AEGP_CreateSolidInComp(unicode(L"SpineAE"),fx.width,fx.height,&color,comp.comp,&comp.duration,&temp));
        SAE_CHECK(h.layers->AEGP_GetLayerSourceItem(temp,&solid));
        SAE_CHECK(h.items->AEGP_SetItemComment(solid,unicode(wide(solidTag))));
        SAE_CHECK(h.layers->AEGP_DeleteLayer(temp));
    }
    replaceSource(fx,solid);
    if (custom.empty() && !fallback.empty())
        SAE_CHECK(h.layers->AEGP_SetLayerName(fx.layer,unicode(fallback)));
}

void replaceSource(Instance& fx,AEGP_ItemH source) {
    replaceLayerSource(fx.host,fx.layer,source);
}
}
