#include "project/actions.h"
#include "model/files.h"
#include <sstream>

namespace sae::ae::project {
namespace {
void checkUnlocked(const Session& h,Instance& fx,const Binding& b) {
    if (h.flags(fx.layer)&AEGP_LayerFlag_LOCKED)
        throw std::runtime_error(tr("请先解锁要更新的 Spine 图层","Unlock Spine layers first"));
    if (b.parts.empty()) return;
    Comp comp(h,fx.layer);
    for (const auto& part:b.parts)
        if (auto child=comp.find(part.layer); child && (h.flags(child)&AEGP_LayerFlag_LOCKED))
            throw std::runtime_error(tr("请先解锁要更新的 Spine 图层","Unlock Spine layers first"));
}
template<class Visit> void visitInstances(const Session& h,Visit visit) {
    Suite<AEGP_ProjSuite6> api(h.basic,kAEGPProjSuite,kAEGPProjSuiteVersion6);
    AEGP_ProjectH project=nullptr;
    SAE_CHECK(api->AEGP_GetProjectByIndex(0,&project));
    if (!project) return;
    AEGP_ItemH item=nullptr;
    SAE_CHECK(h.items->AEGP_GetFirstProjItem(project,&item));
    while (item) {
        AEGP_ItemType type{};
        SAE_CHECK(h.items->AEGP_GetItemType(item,&type));
        if (type==AEGP_ItemType_COMP) {
            AEGP_CompH comp=nullptr;
            SAE_CHECK(h.comps->AEGP_GetCompFromItem(item,&comp));
            A_long count=0;
            SAE_CHECK(h.layers->AEGP_GetCompNumLayers(comp,&count));
            for (A_long i=0;i<count;++i) {
                AEGP_LayerH layer=nullptr;
                SAE_CHECK(h.layers->AEGP_GetCompLayerByIndex(comp,i,&layer));
                if (auto fx=Instance::find(h,layer)) visit(std::move(fx));
            }
        }
        AEGP_ItemH next=nullptr;
        SAE_CHECK(h.items->AEGP_GetNextProjItem(project,item,&next));
        item=next;
    }
}
}

void migrateWarmups(const Session& h) {
    std::optional<Undo> undo;
    visitInstances(h,[&](auto fx){fx->migrateWarmup(undo);});
}
int manageFiles(const Session& h,Command command,const fs::path& folder,
                const std::function<bool(const std::wstring&,bool)>& review,
                std::optional<bool> importToAE) {
    refreshMedia(h.basic,h.id,MediaScan::force);
    FilePlan plan;
    std::map<FileKey,std::vector<std::unique_ptr<Instance>>> layers;
    std::map<FileKey,std::vector<std::pair<std::unique_ptr<Instance>,Binding>>> refLayers;
    visitInstances(h,[&](auto fx) {
        auto b=fx->read();
        if (b.owner || b.file.empty()) return;
        auto media=b.media.empty()?Media{}:projectMedia(b.media).value_or(Media{});
        if (!b.refRegion.empty()) {
            FileKey key{media.file.empty()?b.file:media.file,b.skeleton};
            refLayers[key].emplace_back(std::move(fx),std::move(b));
            return;
        }
        auto file=plan.add(b,media.file,std::move(media.links));
        if (!file.path.empty()) layers[file].push_back(std::move(fx));
    });
    if (plan.groups.empty()) {review(tr(L"工程中没有 Spine 素材",L"No Spine assets in this project"),false);return 0;}
    bool relink=command==Command::relinkFiles;
    bool collect=command==Command::collectFiles;
    if (collect) {
        for (auto& [file,g]:plan.groups) {
            if (auto it=refLayers.find(file); it!=refLayers.end()) {
                for (auto& [rfx,rb]:it->second) {
                    auto media=rb.media.empty()?std::optional<Media>{}:projectMedia(rb.media);
                    if (!media || media->file.empty()) { g.needsImport=true; break; }
                }
            }
        }
    }
    plan.inspect(command,folder);
    size_t ready=0,pending=0,inAE=0;
    std::wostringstream rows;
    for (auto& [file,g]:plan.groups) {
        if (g.ready) {
            ++ready;
            if (g.needsImport) ++pending;
            else ++inAE;
        }
        rows<<L"\n\n"<<wide(file.path.u8string());
        if (!file.skeleton.empty()) rows<<L" · "<<wide(file.skeleton);
        rows<<L"\n"<<g.references.size()<<tr(L" 个主图层 · ",L" main layers · ")<<wide(g.status);
        if (!g.target.empty()) rows<<L"\n→ "<<wide(g.target.u8string());
    }
    std::wostringstream title;
    if (collect) {
        size_t issues=plan.groups.size()-ready;
        if (pending) {
            title<<plan.groups.size()<<tr(L" 组素材，待导入 ",L" sets, ")<<pending<<tr(L" 组，已导入 ",L" to import, ")
                 <<inAE<<tr(L" 组，异常 ",L" in AE, ")<<issues<<tr(L" 组",L" issues")
                 <<tr(L"\n将待导入的 Spine 骨架、图集和贴图导入 AE 项目面板并建立引用。",
                      L"\nImport pending Spine skeletons, atlases and textures into AE and link layers.");
        } else if (!issues) {
            title<<plan.groups.size()<<tr(L" 组素材，已全部导入 AE。",L" sets, all already in AE.");
        } else {
            title<<plan.groups.size()<<tr(L" 组素材，已导入 ",L" sets, ")<<inAE<<tr(L" 组，异常 ",L" in AE, ")
                 <<issues<<tr(L" 组",L" issues");
        }
    } else {
        title<<plan.groups.size()<<tr(L" 组素材，完整 ",L" sets, ")<<ready<<tr(L" 组，异常 ",L" ready, ")<<plan.groups.size()-ready<<tr(L" 组",L" issues");
        if (relink && ready)
            title<<tr(L"\n更新匹配的工程引用。请核对路径。",L"\nCheck paths before updating links.");
    }
    bool canAct=collect?pending>0:(relink && ready>0);
    if (!review(title.str()+rows.str(),canAct) || !canAct) return 0;

    if (collect) {
        auto needsLayerImport=[&](const Binding& b,const Asset& diskAsset,std::optional<Asset>& linked)->const Asset* {
            if (b.media.empty()) return &diskAsset;
            auto media=resolveMedia(b);
            if (!media || media->file.empty()) return &diskAsset;
            linked.emplace(loadAsset(media->file,media->links));
            return assetNeedsLinks(*linked,media->links)?&*linked:nullptr;
        };
        std::map<FileKey,Asset> loaded;
        for (auto& [file,g]:plan.groups) if (g.ready && g.needsImport) {
            auto& diskAsset=loaded.emplace(file,loadAsset(file.path,file.diskLinks())).first->second;
            auto& instances=layers.at(file);
            for (size_t i=0;i<instances.size();++i) {
                std::optional<Asset> linked;
                if (needsLayerImport(g.references[i],diskAsset,linked)) checkUnlocked(h,*instances[i],g.references[i]);
            }
            if (auto it=refLayers.find(file); it!=refLayers.end())
                for (auto& [rfx,rb]:it->second) {
                    std::optional<Asset> linked;
                    if (needsLayerImport(rb,diskAsset,linked)) checkUnlocked(h,*rfx,rb);
                }
        }
        Undo undo(h,tr("导入 Spine 素材到 AE","Import Spine Assets to AE"));
        int count=0;
        for (auto& [file,g]:plan.groups) if (g.ready && g.needsImport) {
            auto& instances=layers.at(file);
            const auto& diskAsset=loaded.at(file);
            for (size_t i=0;i<instances.size();++i) {
                auto& b=g.references[i];
                std::optional<Asset> linked;
                auto* target=needsLayerImport(b,diskAsset,linked);
                if (!target) continue;
                b.file=target->path;
                auto& fx=*instances[i];
                bindMedia(fx,b,*target);
                syncViews(fx,b);
                fx.write(b);
                ++count;
            }
            if (auto it=refLayers.find(file); it!=refLayers.end()) {
                for (auto& [rfx,rb]:it->second) {
                    std::optional<Asset> linked;
                    auto* target=needsLayerImport(rb,diskAsset,linked);
                    if (!target) continue;
                    rb.file=target->path;
                    bindMedia(*rfx,rb,*target);
                    rfx->write(rb);
                    ++count;
                }
            }
        }
        return count;
    }

    for (auto& [file,g]:plan.groups) if (g.ready) {
        auto& instances=layers.at(file);
        for (size_t i=0;i<instances.size();++i) checkUnlocked(h,*instances[i],g.references[i]);
        if (auto it=refLayers.find(file); it!=refLayers.end())
            for (auto& [rfx,rb]:it->second) checkUnlocked(h,*rfx,rb);
    }
    const bool link=importToAE.value_or(autoImportMedia());
    Undo undo(h,tr("重定位 Spine 素材","Relink Spine Assets"));
    int count=0;
    for (auto& [file,g]:plan.groups) if (g.ready) {
        auto& instances=layers.at(file);
        auto asset=loadAsset(g.target,file.diskLinks());
        for (size_t i=0;i<instances.size();++i) {
            auto& b=g.references[i];
            b.locate(g.target);
            auto& fx=*instances[i];
            if (link) bindMedia(fx,b,asset);
            else {
                Comp comp(h,fx.layer);
                refreshColor(h.basic,h.id,comp.comp);
                asset.warmTextures(*workingSpace(),Alpha::automatic);
                detachMedia(fx);
            }
            syncViews(fx,b);
            fx.write(b);
            ++count;
        }
        if (auto it=refLayers.find(file); it!=refLayers.end()) {
            for (auto& [rfx,rb]:it->second) {
                rb.locate(g.target);
                if (link) bindMedia(*rfx,rb,asset);
                else detachMedia(*rfx);
                rfx->write(rb);
            }
        }
    }
    return count;
}
}
