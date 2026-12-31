#include "project/actions.h"
#include <algorithm>
#include <cmath>
#include <set>

namespace sae::ae::project {
namespace {
std::wstring textureLayerName(const Session& h,AEGP_LayerH layer) {
    // Unrenamed layers inherit the source name in the AE timeline.
    AEGP_MemHandle layerName=nullptr,sourceName=nullptr;
    SAE_CHECK(h.layers->AEGP_GetLayerName(h.id,layer,&layerName,&sourceName));
    auto name=takeText(h.basic,layerName);
    auto source=takeText(h.basic,sourceName);
    return name.empty()?source:name;
}
#ifndef kAEGPStreamSuiteVersion7
enum AEGP_LayerParamStage {
    AEGP_LayerParamStage_SOURCE = 0,
    AEGP_LayerParamStage_MASKS = 1,
    AEGP_LayerParamStage_ALL_EFFECTS = 2,
};
#endif
void getLayerParamAndStage(const Session& h,const Stream& s,int& layerId,AEGP_LayerParamStage& stage) {
    stage=AEGP_LayerParamStage_SOURCE;
#ifdef kAEGPStreamSuiteVersion7
    Suite<AEGP_StreamSuite7> s7(h.basic,kAEGPStreamSuite,kAEGPStreamSuiteVersion7,true);
    if (s7) {
        AEGP_StreamValue2 val{};
        if (!s7->AEGP_GetStreamLayerParamAndStageValue(h.id,s.ref,&val,&stage)) {
            layerId=int(val.val.layer_id);
            h.streams->AEGP_DisposeStreamValue(&val);
            return;
        }
    }
#endif
    layerId=int(Value(h,s,ticks(0)).data.val.layer_id);
}
void setLayerParamAndStage(const Session& h,const Stream& s,int layerId,AEGP_LayerParamStage stage) {
    if (!layerId) stage=AEGP_LayerParamStage_SOURCE;
#ifdef kAEGPStreamSuiteVersion7
    Suite<AEGP_StreamSuite7> s7(h.basic,kAEGPStreamSuite,kAEGPStreamSuiteVersion7,true);
    if (s7) {
        AEGP_StreamValue2 val{};
        val.streamH=s.ref;
        val.val.layer_id=layerId;
        auto err=s7->AEGP_SetStreamLayerParamAndStageValue(h.id,s.ref,&val,stage);
        if (err && stage!=AEGP_LayerParamStage_SOURCE)
            err=s7->AEGP_SetStreamLayerParamAndStageValue(h.id,s.ref,&val,AEGP_LayerParamStage_SOURCE);
        SAE_CHECK(err);
        return;
    }
#else
    (void)stage;
#endif
    AEGP_StreamVal2 val{};
    val.layer_id=layerId;
    s.set(val);
}
bool isOwnSplitOrMaster(const Session& h,const Instance& fx,const Binding& b,int layerId) {
    if (!layerId) return false;
    if (layerId==h.layerId(fx.layer)) return true;
    for (const auto& p:b.parts) if (p.layer==layerId) return true;
    return false;
}
int freeTextureSlot(const std::vector<SlotReplace>& list) {
    for (int s=0;s<int(textureReplaceSlots);++s)
        if (std::none_of(list.begin(),list.end(),[&](auto& d){return d.slot==s;})) return s;
    return -1;
}
std::wstring uniqueItemName(const Session& h,AEGP_ItemH folder,const std::wstring& base) {
    Suite<AEGP_ProjSuite6> projects(h.basic,kAEGPProjSuite,kAEGPProjSuiteVersion6);
    AEGP_ProjectH project=nullptr;
    SAE_CHECK(projects->AEGP_GetProjectByIndex(0,&project));
    AEGP_ItemH root=nullptr;
    SAE_CHECK(projects->AEGP_GetProjectRootFolder(project,&root));
    AEGP_ItemH target=folder?folder:root;
    std::set<std::wstring> used;
    AEGP_ItemH item=nullptr;
    SAE_CHECK(h.items->AEGP_GetFirstProjItem(project,&item));
    while (item) {
        AEGP_ItemH parent=nullptr;
        if (!h.items->AEGP_GetItemParentFolder(item,&parent) && (parent==target || (!parent && target==root))) {
            AEGP_MemHandle name=nullptr;
            if (!h.items->AEGP_GetItemName(h.id,item,&name)) used.insert(takeText(h.basic,name));
        }
        AEGP_ItemH next=nullptr;
        SAE_CHECK(h.items->AEGP_GetNextProjItem(project,item,&next));
        item=next;
    }
    if (!used.count(base)) return base;
    for (int k=2;;++k) {
        auto candidate=base+L" "+std::to_wstring(k);
        if (!used.count(candidate)) return candidate;
    }
}
void resetTransforms(Instance& fx,size_t slot) {
    for (auto p:textureTransforms(slot)) {
        auto& s=fx.stream(p);
        s.clearKeys();
        s.set(scalar(parameters[p-1].value));
    }
}
AEGP_ItemH findFootageByPath(const Session& h,const FootageSuite& api,const fs::path& file) {
    Suite<AEGP_ProjSuite6> projects(h.basic,kAEGPProjSuite,kAEGPProjSuiteVersion6);
    AEGP_ProjectH project=nullptr;
    SAE_CHECK(projects->AEGP_GetProjectByIndex(0,&project));
    AEGP_ItemH item=nullptr;
    SAE_CHECK(h.items->AEGP_GetFirstProjItem(project,&item));
    while (item) {
        AEGP_ItemType type{};
        if (!h.items->AEGP_GetItemType(item,&type) && type==AEGP_ItemType_FOOTAGE) {
            auto existing=footagePath(h.basic,api,item);
            if (!existing.empty() && compareFootagePaths(existing,file)==0) return item;
        }
        AEGP_ItemH next=nullptr;
        SAE_CHECK(h.items->AEGP_GetNextProjItem(project,item,&next));
        item=next;
    }
    return nullptr;
}
}

void resetTextureSlot(Instance& fx,size_t slot) {
    if (slot>=textureReplaceSlots) return;
    setLayerParamAndStage(fx.host,fx.stream(textureLayerParam(slot)),0,AEGP_LayerParamStage_SOURCE);
    auto& mode=fx.stream(textureModeParam(slot));
    mode.clearKeys();
    mode.set(scalar(parameters[textureModeParam(slot)-1].value));
    resetTransforms(fx,slot);
}

void linkTextureLayer(Instance& master,Instance& child,Param p,bool active) {
    if (!active) {
        setLayerParamAndStage(child.host,child.stream(p),0,AEGP_LayerParamStage_SOURCE);
        return;
    }
    int layerId=0;
    AEGP_LayerParamStage stage=AEGP_LayerParamStage_SOURCE;
    getLayerParamAndStage(master.host,master.stream(p),layerId,stage);
    int childId=0;
    AEGP_LayerParamStage childStage=AEGP_LayerParamStage_SOURCE;
    getLayerParamAndStage(child.host,child.stream(p),childId,childStage);
    if (childId!=layerId || childStage!=stage)
        setLayerParamAndStage(child.host,child.stream(p),layerId,stage);
}
void linkTextureMode(Instance& master,Instance& child,Param p,bool active) {
    double target=active?master.value(p,0):parameters[p-1].value;
    if (std::abs(child.value(p,0)-target)>1e-6) child.stream(p).set(scalar(target));
}

void syncTextures(Instance& fx) {
    auto& h=fx.host;
    auto b=fx.read();
    if (b.owner || b.textureReplaces.empty()) return;
    int masterId=h.layerId(fx.layer);
    struct Desired {
        Param layerParam;
        Param modeParam;
        int layerId=0;
        AEGP_LayerParamStage stage=AEGP_LayerParamStage_SOURCE;
        double mode=SA_INHERIT;
        bool invalid=false;
    };
    std::vector<Desired> desired;
    desired.reserve(b.textureReplaces.size());
    bool rejected=false;
    for (const auto& d:b.textureReplaces) {
        if (size_t(d.slot)>=textureReplaceSlots) continue;
        Desired item{textureLayerParam(d.slot),textureModeParam(d.slot)};
        getLayerParamAndStage(h,fx.stream(item.layerParam),item.layerId,item.stage);
        item.mode=fx.value(item.modeParam,0);
        if (isOwnSplitOrMaster(h,fx,b,item.layerId)) {
            item.layerId=0;
            item.stage=AEGP_LayerParamStage_SOURCE;
            item.invalid=true;
            rejected=true;
        }
        desired.push_back(item);
    }
    std::vector<std::unique_ptr<Instance>> children;
    bool anyDiff=false;
    if (!b.parts.empty()) {
        Comp comp(h,fx.layer);
        for (const auto& part:b.parts) {
            auto layer=comp.find(part.layer);
            if (!layer || h.parent(layer)!=fx.layer) continue;
            auto child=Instance::find(h,layer);
            if (!child || child->read().owner!=masterId) continue;
            if (!anyDiff) {
                for (const auto& item:desired) {
                    int cid=0;
                    AEGP_LayerParamStage cstage=AEGP_LayerParamStage_SOURCE;
                    getLayerParamAndStage(h,child->stream(item.layerParam),cid,cstage);
                    if (item.layerId!=cid || item.stage!=cstage ||
                        std::abs(item.mode-child->value(item.modeParam,0))>1e-6) {
                        anyDiff=true;
                        break;
                    }
                }
            }
            children.push_back(std::move(child));
        }
    }
    if (rejected || anyDiff) {
        Undo undo(h,rejected?tr("清除无效替换图层","Clear Invalid Texture Layer")
                            :tr("同步分层替换贴图","Sync Split Slot Textures"));
        for (const auto& item:desired)
            if (item.invalid) setLayerParamAndStage(h,fx.stream(item.layerParam),0,AEGP_LayerParamStage_SOURCE);
        if (anyDiff) {
            for (auto& child:children)
                for (const auto& item:desired) {
                    linkTextureLayer(fx,*child,item.layerParam,true);
                    linkTextureMode(fx,*child,item.modeParam,true);
                }
        }
    }
    if (rejected)
        throw std::runtime_error(tr("不能选择 Spine 图层自身或拆分子层作为替换贴图","Cannot use the Spine layer or its split child as a replacement texture"));
}

std::vector<SlotTextureStatus> readSlotTextures(Instance& fx,const Binding& b) {
    std::vector<SlotTextureStatus> result;
    if (b.textureReplaces.empty()) return result;
    auto& h=fx.host;
    Comp comp(h,fx.layer);
    result.reserve(b.textureReplaces.size());
    for (const auto& d:b.textureReplaces) {
        SlotTextureStatus st{d.slotName,d.slot,0};
        if (auto layer=comp.find(d.layer)) {
            st.layer=d.layer;
            A_long index=0;
            SAE_CHECK(h.layers->AEGP_GetLayerIndex(layer,&index));
            st.layerNumber=int(index)+1;
            st.layerName=textureLayerName(h,layer);
            AEGP_ItemH src=nullptr;
            if (!h.layers->AEGP_GetLayerSourceItem(layer,&src) && src) {
                AEGP_ItemType type{};
                if (!h.items->AEGP_GetItemType(src,&type)) st.precomp=(type==AEGP_ItemType_COMP);
            }
        }
        result.push_back(std::move(st));
    }
    return result;
}

SlotTextureInfo inspectSlotTexture(Instance& fx,const std::string& slotName) {
    auto& h=fx.host;
    auto b=fx.read();
    if (b.owner || b.file.empty()) throw std::runtime_error(tr("请选择 Spine 主图层","Select the main Spine layer"));
    auto source=sourceFor(h,b);
    auto& rig=source->rig();
    int idx=slotIndex(rig,slotName);
    SlotTextureInfo info;
    info.slotName=slotName;
    for (const auto& d:b.textureReplaces) {
        if (d.slotName==slotName && size_t(d.slot)<textureReplaceSlots) {
            info.hasReplacement=true;
            info.currentLayer=d.layer;
            info.currentMode=std::clamp(int(std::round(fx.value(textureModeParam(d.slot),fx.current()))),int(SA_INHERIT),int(SA_ADAPTIVE));
            break;
        }
    }
    {
        auto playback=fx.playback(b);
        fx.enableDrivers(playback,b,rig);
        Timeline tl(rig,std::move(playback));
        auto player=source->checkout();
        auto frame=player.sample(tl,fx.current(),SA_MESH_GUIDES,slotName);
        for (uint32_t i=0;i<frame.draw_count;++i) {
            const auto& draw=frame.draws[i];
            if (draw.slot!=idx) continue;
            info.origWidth=draw.uv_map.width;
            info.origHeight=draw.uv_map.height;
            if (draw.region>=0 && size_t(draw.region)<source->asset().regions.size())
                info.regionName=source->asset().regions[size_t(draw.region)].name;
            break;
        }
    }
    Comp comp(h,fx.layer);
    A_long count=0;
    SAE_CHECK(h.layers->AEGP_GetCompNumLayers(comp.comp,&count));
    for (A_long i=0;i<count;++i) {
        AEGP_LayerH layer=nullptr;
        SAE_CHECK(h.layers->AEGP_GetCompLayerByIndex(comp.comp,i,&layer));
        int lid=h.layerId(layer);
        if (isOwnSplitOrMaster(h,fx,b,lid)) continue;
        auto fl=h.flags(layer);
        if (fl&(AEGP_LayerFlag_NULL_LAYER|AEGP_LayerFlag_ADJUSTMENT_LAYER)) continue;
        AEGP_ObjectType obj{};
        if (h.layers->AEGP_GetLayerObjectType(layer,&obj)) continue;
        if (obj!=AEGP_ObjectType_AV && obj!=AEGP_ObjectType_TEXT && obj!=AEGP_ObjectType_VECTOR) continue;
        LayerChoice c{};
        c.id=lid;
        c.layerNumber=int(i)+1;
        c.visible=(fl&AEGP_LayerFlag_VIDEO_ACTIVE)!=0;
        if (obj==AEGP_ObjectType_AV) {
            AEGP_ItemH src=nullptr;
            if (h.layers->AEGP_GetLayerSourceItem(layer,&src) || !src) continue;
            AEGP_ItemFlags iflags{};
            if (h.items->AEGP_GetItemFlags(src,&iflags) || !(iflags&AEGP_ItemFlag_HAS_VIDEO)) continue;
            AEGP_ItemType type{};
            if (!h.items->AEGP_GetItemType(src,&type)) c.precomp=(type==AEGP_ItemType_COMP);
            A_long lw=0,lh=0;
            if (!h.items->AEGP_GetItemDimensions(src,&lw,&lh)) { c.width=int(lw); c.height=int(lh); }
        } else {
            c.width=int(comp.width);
            c.height=int(comp.height);
        }
        c.name=textureLayerName(h,layer);
        info.candidates.push_back(std::move(c));
    }
    return info;
}

void bindSlotTexture(Instance& fx,const std::string& slotName,int targetLayerId,int textureMode,bool hideTarget) {
    auto& h=fx.host;
    auto b=fx.read();
    if (b.owner || b.file.empty()) throw std::runtime_error(tr("请选择 Spine 主图层","Select the main Spine layer"));
    auto source=sourceFor(h,b);
    slotIndex(source->rig(),slotName);
    Comp comp(h,fx.layer);
    auto targetLayer=comp.find(targetLayerId);
    if (!targetLayer || isOwnSplitOrMaster(h,fx,b,targetLayerId))
        throw std::runtime_error(tr("所选替换图层无效","Invalid replacement layer"));
    textureMode=std::clamp(textureMode,int(SA_INHERIT),int(SA_ADAPTIVE));
    auto it=std::find_if(b.textureReplaces.begin(),b.textureReplaces.end(),
        [&](auto& d){return d.slotName==slotName;});
    int slot=-1;
    AEGP_LayerParamStage stage=AEGP_LayerParamStage_ALL_EFFECTS;
    if (it!=b.textureReplaces.end()) {
        slot=it->slot;
        int prevId=0;
        AEGP_LayerParamStage prevStage=AEGP_LayerParamStage_ALL_EFFECTS;
        getLayerParamAndStage(h,fx.stream(textureLayerParam(size_t(slot))),prevId,prevStage);
        if (prevId==targetLayerId) stage=prevStage;
        it->layer=targetLayerId;
    } else {
        slot=freeTextureSlot(b.textureReplaces);
        if (slot<0)
            throw std::runtime_error(tr("每层最多替换 ","At most ")+std::to_string(textureReplaceSlots)+tr(" 个插槽"," replaced slots per layer"));
        b.textureReplaces.push_back({slotName,targetLayerId,slot});
    }
    Undo undo(h,tr("替换 Spine 插槽贴图","Replace Spine Slot Texture"));
    setLayerParamAndStage(h,fx.stream(textureLayerParam(size_t(slot))),targetLayerId,stage);
    auto& mode=fx.stream(textureModeParam(size_t(slot)));
    mode.clearKeys();
    mode.set(scalar(textureMode));
    if (hideTarget && !(h.flags(targetLayer)&AEGP_LayerFlag_LOCKED))
        SAE_CHECK(h.layers->AEGP_SetLayerFlag(targetLayer,AEGP_LayerFlag_VIDEO_ACTIVE,false));
    syncViews(fx,b);
    fx.write(b);
}

int bindSlotTextureFile(Instance& fx,const std::string& slotName,const fs::path& file,int textureMode,bool hideTarget) {
    auto& h=fx.host;
    auto b=fx.read();
    if (b.owner || b.file.empty()) throw std::runtime_error(tr("请选择 Spine 主图层","Select the main Spine layer"));
    auto source=sourceFor(h,b);
    slotIndex(source->rig(),slotName);
    textureMode=std::clamp(textureMode,int(SA_INHERIT),int(SA_ADAPTIVE));
    auto it=std::find_if(b.textureReplaces.begin(),b.textureReplaces.end(),
        [&](auto& d){return d.slotName==slotName;});
    int slot=it!=b.textureReplaces.end()?it->slot:freeTextureSlot(b.textureReplaces);
    if (slot<0)
        throw std::runtime_error(tr("每层最多替换 ","At most ")+std::to_string(textureReplaceSlots)+tr(" 个插槽"," replaced slots per layer"));
    FootageSuite api{h.basic,kAEGPFootageSuite,kAEGPFootageSuiteVersion5};
    AEGP_ItemH item=findFootageByPath(h,api,file);
    struct FootGuard {
        const AEGP_FootageSuite5* api;
        AEGP_FootageH ref=nullptr;
        ~FootGuard() { if (ref) api->AEGP_DisposeFootage(ref); }
    } pending{api.operator->()};
    if (!item) {
        if (api->AEGP_NewFootage(h.id,unicode(wide(file.u8string())),nullptr,nullptr,
                AEGP_InterpretationStyle_NO_DIALOG_GUESS,nullptr,&pending.ref) || !pending.ref)
            throw std::runtime_error(tr("AE 无法导入 ","AE cannot import ")+file.filename().u8string());
    } else {
        AEGP_ItemFlags iflags{};
        if (h.items->AEGP_GetItemFlags(item,&iflags) || !(iflags&AEGP_ItemFlag_HAS_VIDEO))
            throw std::runtime_error(tr("所选文件不包含画面","Selected file has no video or image"));
    }
    Comp comp(h,fx.layer);
    AEGP_ItemH compItem=nullptr,parentFolder=nullptr;
    SAE_CHECK(h.comps->AEGP_GetItemFromComp(comp.comp,&compItem));
    SAE_CHECK(h.items->AEGP_GetItemParentFolder(compItem,&parentFolder));
    int addedLayerId=0;
    {
        Undo undo(h,tr("替换 Spine 插槽贴图","Replace Spine Slot Texture"));
        bool newlyAdded=false;
        if (!item) {
            SAE_CHECK(api->AEGP_AddFootageToProject(pending.ref,parentFolder,&item));
            pending.ref=nullptr;
            newlyAdded=true;
        }
        AEGP_ItemFlags iflags{};
        if (h.items->AEGP_GetItemFlags(item,&iflags) || !(iflags&AEGP_ItemFlag_HAS_VIDEO)) {
            if (newlyAdded) (void)h.items->AEGP_DeleteItem(item);
            throw std::runtime_error(tr("所选文件不包含画面","Selected file has no video or image"));
        }
        AEGP_LayerH addedLayer=nullptr;
        SAE_CHECK(h.layers->AEGP_AddLayer(item,comp.comp,&addedLayer));
        A_Time zero{0,1};
        SAE_CHECK(h.layers->AEGP_SetLayerOffset(addedLayer,&zero));
        if (iflags&AEGP_ItemFlag_STILL)
            SAE_CHECK(h.layers->AEGP_SetLayerInPointAndDuration(addedLayer,AEGP_LTimeMode_CompTime,&zero,&comp.duration));
        A_long totalLayers=0;
        SAE_CHECK(h.layers->AEGP_GetCompNumLayers(comp.comp,&totalLayers));
        if (totalLayers>1) SAE_CHECK(h.layers->AEGP_ReorderLayer(addedLayer,totalLayers-1));
        if (hideTarget)
            SAE_CHECK(h.layers->AEGP_SetLayerFlag(addedLayer,AEGP_LayerFlag_VIDEO_ACTIVE,false));
        addedLayerId=h.layerId(addedLayer);
        if (it!=b.textureReplaces.end()) it->layer=addedLayerId;
        else b.textureReplaces.push_back({slotName,addedLayerId,slot});
        setLayerParamAndStage(h,fx.stream(textureLayerParam(size_t(slot))),addedLayerId,AEGP_LayerParamStage_ALL_EFFECTS);
        auto& mode=fx.stream(textureModeParam(size_t(slot)));
        mode.clearKeys();
        mode.set(scalar(textureMode));
        syncViews(fx,b);
        fx.write(b);
    }
    return addedLayerId;
}

int createReplacementComp(Instance& fx,const std::string& slotName,int width,int height,const std::string& regionName,
                          bool includeReference,int textureMode,bool openComp) {
    auto& h=fx.host;
    auto b=fx.read();
    if (b.owner || b.file.empty()) throw std::runtime_error(tr("请选择 Spine 主图层","Select the main Spine layer"));
    auto source=sourceFor(h,b);
    slotIndex(source->rig(),slotName);
    if (width<4 || width>30000 || height<4 || height>30000)
        throw std::runtime_error(tr("合成尺寸须在 4 到 30000 之间","Comp size must be between 4 and 30000"));
    textureMode=std::clamp(textureMode,int(SA_INHERIT),int(SA_ADAPTIVE));
    auto it=std::find_if(b.textureReplaces.begin(),b.textureReplaces.end(),
        [&](auto& d){return d.slotName==slotName;});
    int slot=it!=b.textureReplaces.end()?it->slot:freeTextureSlot(b.textureReplaces);
    if (slot<0)
        throw std::runtime_error(tr("每层最多替换 ","At most ")+std::to_string(textureReplaceSlots)+tr(" 个插槽"," replaced slots per layer"));
    Comp comp(h,fx.layer);
    AEGP_ItemH masterCompItem=nullptr,parentFolder=nullptr,mediaItem=nullptr;
    SAE_CHECK(h.comps->AEGP_GetItemFromComp(comp.comp,&masterCompItem));
    SAE_CHECK(h.items->AEGP_GetItemParentFolder(masterCompItem,&parentFolder));
    SAE_CHECK(h.layers->AEGP_GetLayerSourceItem(fx.layer,&mediaItem));
    auto baseName=wide(b.file.stem().u8string())+L"_"+wide(slotName)+tr(L" 贴图",L" Texture");
    auto compName=uniqueItemName(h,parentFolder,baseName);
    A_long newItemId=0;
    int addedLayerId=0;
    {
        Undo undo(h,tr("新建 Spine 替换合成","Create Spine Texture Comp"));
        AEGP_CompH newComp=nullptr;
        A_Ratio aspect{1,1},rate{A_long(comp.frame.scale),A_u_long(comp.frame.value)};
        SAE_CHECK(h.comps->AEGP_CreateComp(parentFolder,unicode(compName),width,height,&aspect,&comp.duration,&rate,&newComp));
        AEGP_ItemH newItem=nullptr;
        SAE_CHECK(h.comps->AEGP_GetItemFromComp(newComp,&newItem));
        SAE_CHECK(h.items->AEGP_GetItemID(newItem,&newItemId));
        if (includeReference && !regionName.empty() && mediaItem) {
            AEGP_LayerH refLayer=nullptr;
            SAE_CHECK(h.layers->AEGP_AddLayer(mediaItem,newComp,&refLayer));
            SAE_CHECK(h.layers->AEGP_SetLayerName(refLayer,unicode(wide(slotName)+tr(L" 原图参考",L" Reference"))));
            A_Time zero{0,1};
            SAE_CHECK(h.layers->AEGP_SetLayerOffset(refLayer,&zero));
            SAE_CHECK(h.layers->AEGP_SetLayerInPointAndDuration(refLayer,AEGP_LTimeMode_CompTime,&zero,&comp.duration));
            A_long mw=0,mh=0;
            SAE_CHECK(h.items->AEGP_GetItemDimensions(mediaItem,&mw,&mh));
            Stream(h,refLayer,AEGP_LayerStream_ANCHORPOINT).set(vector(mw*.5,mh*.5));
            Stream(h,refLayer,AEGP_LayerStream_POSITION).set(vector(width*.5,height*.5));
            AEGP_EffectRefH refEffect=nullptr;
            SAE_CHECK(h.effects->AEGP_ApplyEffect(h.id,refLayer,h.installed(true),&refEffect));
            Instance refFx(h,refLayer,refEffect,true);
            Binding refB;
            refB.file=b.file;
            refB.skeleton=b.skeleton;
            refB.media=b.media;
            refB.generation=b.generation;
            refB.reference={0,0,float(width),float(height)};
            refB.refRegion=regionName;
            refFx.write(refB);
        }
        AEGP_LayerH addedLayer=nullptr;
        SAE_CHECK(h.layers->AEGP_AddLayer(newItem,comp.comp,&addedLayer));
        A_Time zero{0,1};
        SAE_CHECK(h.layers->AEGP_SetLayerOffset(addedLayer,&zero));
        SAE_CHECK(h.layers->AEGP_SetLayerInPointAndDuration(addedLayer,AEGP_LTimeMode_CompTime,&zero,&comp.duration));
        A_long totalLayers=0;
        SAE_CHECK(h.layers->AEGP_GetCompNumLayers(comp.comp,&totalLayers));
        if (totalLayers>1) SAE_CHECK(h.layers->AEGP_ReorderLayer(addedLayer,totalLayers-1));
        SAE_CHECK(h.layers->AEGP_SetLayerFlag(addedLayer,AEGP_LayerFlag_VIDEO_ACTIVE,false));
        addedLayerId=h.layerId(addedLayer);
        if (it!=b.textureReplaces.end()) it->layer=addedLayerId;
        else b.textureReplaces.push_back({slotName,addedLayerId,slot});
        setLayerParamAndStage(h,fx.stream(textureLayerParam(size_t(slot))),addedLayerId,AEGP_LayerParamStage_ALL_EFFECTS);
        auto& mode=fx.stream(textureModeParam(size_t(slot)));
        mode.clearKeys();
        mode.set(scalar(textureMode));
        syncViews(fx,b);
        fx.write(b);
    }
    if (openComp && newItemId) {
        auto code="app.project.itemByID("+std::to_string(newItemId)+").openInViewer();";
        (void)runScript(h.basic,h.id,code.c_str(),false);
    }
    return addedLayerId;
}

size_t unbindSlotTextures(Instance& fx,const std::vector<std::string>& slotNames) {
    auto& h=fx.host;
    auto b=fx.read();
    if (b.owner || b.file.empty()) throw std::runtime_error(tr("请选择 Spine 主图层","Select the main Spine layer"));
    std::set<std::string> selected(slotNames.begin(),slotNames.end());
    std::vector<int> slots;
    b.textureReplaces.erase(std::remove_if(b.textureReplaces.begin(),b.textureReplaces.end(),[&](auto& d){
        if (!selected.count(d.slotName)) return false;
        slots.push_back(d.slot);
        return true;
    }),b.textureReplaces.end());
    if (slots.empty()) return 0;
    Undo undo(h,tr("恢复 Spine 原贴图","Restore Spine Slot Texture"));
    for (int slot:slots) resetTextureSlot(fx,size_t(slot));
    syncViews(fx,b);
    fx.write(b);
    return slots.size();
}

void resetSlotTextureTransform(Instance& fx,const std::string& slotName) {
    auto& h=fx.host;
    auto b=fx.read();
    if (b.owner || b.file.empty()) throw std::runtime_error(tr("请选择 Spine 主图层","Select the main Spine layer"));
    auto it=std::find_if(b.textureReplaces.begin(),b.textureReplaces.end(),
        [&](auto& d){return d.slotName==slotName;});
    if (it==b.textureReplaces.end() || size_t(it->slot)>=textureReplaceSlots)
        throw std::runtime_error(tr("该插槽未替换贴图","Slot texture is not replaced"));
    Undo undo(h,tr("重置 Spine 贴图变换","Reset Spine Texture Transform"));
    resetTransforms(fx,size_t(it->slot));
}

void selectTextureLayer(Instance& fx,const std::string& slotName) {
    auto b=fx.read();
    auto it=std::find_if(b.textureReplaces.begin(),b.textureReplaces.end(),
        [&](auto& d){return d.slotName==slotName;});
    if (it==b.textureReplaces.end()) throw std::runtime_error(tr("该插槽未替换贴图","Slot texture is not replaced"));
    Comp comp(fx.host,fx.layer);
    auto layer=comp.find(it->layer);
    if (!layer) throw std::runtime_error(tr("替换图层已删除或未指定","Replacement layer is missing or unset"));
    comp.select(layer);
}

void openTextureComp(Instance& fx,const std::string& slotName) {
    auto& h=fx.host;
    auto b=fx.read();
    auto it=std::find_if(b.textureReplaces.begin(),b.textureReplaces.end(),
        [&](auto& d){return d.slotName==slotName;});
    if (it==b.textureReplaces.end()) throw std::runtime_error(tr("该插槽未替换贴图","Slot texture is not replaced"));
    Comp comp(h,fx.layer);
    auto layer=comp.find(it->layer);
    if (!layer) throw std::runtime_error(tr("替换图层已删除或未指定","Replacement layer is missing or unset"));
    AEGP_ItemH src=nullptr;
    SAE_CHECK(h.layers->AEGP_GetLayerSourceItem(layer,&src));
    AEGP_ItemType type{};
    if (!src || h.items->AEGP_GetItemType(src,&type) || type!=AEGP_ItemType_COMP)
        throw std::runtime_error(tr("当前替换图层不是预合成","Replacement layer is not a precomp"));
    A_long itemId=0;
    SAE_CHECK(h.items->AEGP_GetItemID(src,&itemId));
    auto code="app.project.itemByID("+std::to_string(itemId)+").openInViewer();";
    auto result=runScript(h.basic,h.id,code.c_str(),false);
    if (!result) SAE_CHECK(result.err?result.err:A_Err_GENERIC);
}
}
