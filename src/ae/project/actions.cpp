#include "project/actions.h"
#include "model/labels.h"
#include <algorithm>
#include <cmath>

namespace sae::ae::project {
std::shared_ptr<Source> sourceFor(const Session& h,const Binding& b) {
    refreshMedia(h.basic,h.id,!b.media.empty() && !projectMedia(b.media)?MediaScan::force:MediaScan::idle);
    return boundSource(b);
}

// Keep the layer, its transforms and baked nulls. The caller owns the undo group.
static void resetArrangement(Instance& fx,const Binding& before,bool resetTiming) {
    removeViews(fx,before);
    clearEventMarkers(fx);
    if (!before.links.empty() || !before.shapes.empty()) {
        std::vector<std::pair<int,std::string>> clear;
        clear.reserve(before.links.size()+before.shapes.size());
        for (auto& l:before.links) clear.emplace_back(l.layer,"");
        for (auto& s:before.shapes) clear.emplace_back(s.layer,"");
        setLayerComments(fx.host,fx.host.compId(fx.layer),clear);
    }
    auto reset=[&](Param p) {
        auto& stream=fx.stream(p);
        stream.clearKeys();
        stream.set(scalar(parameters[p-1].value));
    };
    for (auto item:guideParams) reset(item.param);
    for (auto& track:trackParams) {
        reset(track.id);
        reset(track.enabled?track.enabled:track.loop);
        if (!resetTiming) continue;
        reset(track.rate);
        if (track.enabled) for (auto p:{track.loop,track.weight,track.blend}) reset(p);
    }
    reset(SkinId);
    reset(VisId);
    for (size_t s=0;s<driverSlots;++s) {
        setControlLayer(fx,ikLayerParam(s),0);
        clearExpression(fx,ikPosParam(s));
        reset(ikMixParam(s));
        reset(ikModeParam(s));
        resetConstraint(fx,Node::slider,s);
    }
    for (auto& d:before.pathDrivers) resetConstraint(fx,Node::path,d.slot);
    for (auto& d:before.transformDrivers) resetConstraint(fx,Node::transform,d.slot);
    for (size_t s=0;s<boneDriverSlots;++s) {
        setControlLayer(fx,boneLayerParam(s),0);
        clearExpression(fx,bonePosParam(s));
        clearExpression(fx,boneXParam(s));
        clearExpression(fx,boneYParam(s));
        reset(boneMixParam(s));
        reset(boneModeParam(s));
    }
    for (auto& d:before.textureReplaces) resetTextureSlot(fx,d.slot);
    if (resetTiming) for (auto p:{Wind,Gravity}) reset(p);
}

static bool updateAsset(Instance& fx,const fs::path& file,const ChooseMode& choose,const Review& review,
                        std::optional<bool> importToAE=std::nullopt,const std::string& skeleton={}) {
    bool reload=file.empty();
    auto& h=fx.host;
    Comp comp(h,fx.layer);
    auto before=fx.read();
    if (reload && !before.media.empty()) refreshMedia(h.basic,h.id,MediaScan::force);
    AssetLinks selection;
    selection.skeleton=skeleton;
    auto source=reload?boundSource(before,true):openSource(file,before.generation+1,selection);
    auto& rig=source->rig();
    auto mode=ReplaceMode::keep;
    if (!reload && !before.file.empty()) {
        if (!choose) return false;
        mode=choose(before.file,source->asset().path);
    }
    if (mode==ReplaceMode::cancel) return false;
    const bool link=reload?!before.media.empty():importToAE.value_or(autoImportMedia());
    auto applyMedia=[&](Binding& target) {
        bool rename=false;
        if (!before.file.empty() && (!before.skeleton.empty() || !target.skeleton.empty()) && assetTitle(before)!=assetTitle(target)) {
            AEGP_MemHandle name=nullptr;
            SAE_CHECK(h.layers->AEGP_GetLayerName(h.id,fx.layer,&name,nullptr));
            rename=takeText(h.basic,name)==assetTitle(before);
        }
        if (link) bindMedia(fx,target,source->asset());
        else {
            refreshColor(h.basic,h.id,comp.comp);
            source->asset().warmTextures(*workingSpace(),Alpha::automatic);
            detachMedia(fx);
        }
        if (rename) SAE_CHECK(h.layers->AEGP_SetLayerName(fx.layer,unicode(assetTitle(target))));
    };
    if (before.file.empty() || mode==ReplaceMode::restart) {
        // Validate the new default pose before touching the old arrangement.
        Binding fresh;
        fresh.generation=before.generation;
        fresh.attach(*source,true);
        Undo undo(h,before.file.empty()?labels::importAnimation():tr("替换 Spine 文件","Replace Spine File"));
        applyMedia(fresh);
        if (!before.file.empty()) resetArrangement(fx,before,true);
        fx.write(fresh);
        if (!rig.physics.empty()) bindWorld(fx);
        comp.select(fx.layer);
        return true;
    }
    auto& links=before.links;
    links.erase(std::remove_if(links.begin(),links.end(),[&](auto& l){return !attached(comp,l);}),links.end());
    Lanes lanes;
    for (size_t n=0;n<lanes.size();++n) {
        if (unusedOverlay(fx,n)) continue;
        auto& lane=lanes[n];
        auto& ids=trackParams[n];
        lane=arrangement(fx,comp,fx.switches(before,n));
        lane.rate=fx.value(ids.rate,fx.current());
        lane.uniform=!fx.stream(ids.rate).count();
    }
    AssetUpdate update(before,lanes,rig);
    if (!update.rows.empty() && (!review || !review(update))) return false;
    auto next=before;
    next.attach(*source,false);
    auto planned=lanes;
    update.apply(before,next,planned);
    auto playback=fx.playback(next);
    for (size_t n=0;n<lanes.size();++n)
        if (!playback.tracks[n].actions.empty()) playback.tracks[n].actions=planned[n].clips;
    auto check=playback;
    fx.enableControls(check,next,next.reference,0);
    AssetUpdate::rebaseControls(before,next,Timeline(rig,std::move(check)),fx.current());
    WritePins write;
    if (update.refresh) write=prepareBake(fx,next,*source,std::move(playback),next.links,true,bakeOptions());

    Undo undo(h,reload?tr("重新加载 Spine","Reload Spine"):tr("替换 Spine 文件","Replace Spine File"));
    applyMedia(next);
    for (size_t n=0;n<lanes.size();++n) {
        auto& old=lanes[n].clips;
        auto& clips=planned[n].clips;
        if (old.empty() || old==clips) continue;
        auto& s=fx.stream(trackParams[n].id);
        auto times=s.times();
        if (times.empty()) {
            if (old.front().name!=clips.front().name) s.set(scalar(next.id(clips.front().name)));
            continue;
        }
        // Remove moved keys first, including when a destination is another old key.
        for (int i=int(old.size())-1;i>=0;--i)
            if (old[i].at!=clips[i].at) SAE_CHECK(h.keys->AEGP_DeleteKeyframe(s.ref,i));
        for (size_t i=0;i<clips.size();++i)
            if (old[i].at!=clips[i].at || old[i].name!=clips[i].name)
                s.setKey(ticks(old[i].at==clips[i].at?times[i]:clips[i].at),scalar(next.id(clips[i].name)),true);
    }
    auto pruneSlots=[&](std::vector<std::string>& list) {
        list.erase(std::remove_if(list.begin(),list.end(),[&](auto& name) {
            return std::none_of(rig.slots.begin(),rig.slots.end(),[&](auto& s){return s.name==name;});
        }),list.end());
    };
    pruneSlots(next.soloSlots);
    pruneSlots(next.hiddenSlots);
    for (auto& set:next.hiddenSets) pruneSlots(set);
    auto removed=[&](auto& old,auto& list,auto clear) {
        for (auto& d:old)
            if (std::none_of(list.begin(),list.end(),[&](auto& n){return d.slot==n.slot;})) clear(d.slot);
    };
    removed(before.ikDrivers,next.ikDrivers,[&](size_t slot){
        setControlLayer(fx,ikLayerParam(slot),0);
        clearExpression(fx,ikPosParam(slot));
        fx.stream(ikMixParam(slot)).clearKeys();
        fx.stream(ikModeParam(slot)).clearKeys();
    });
    removed(before.pathDrivers,next.pathDrivers,[&](size_t s){resetConstraint(fx,Node::path,s);});
    removed(before.transformDrivers,next.transformDrivers,[&](size_t s){resetConstraint(fx,Node::transform,s);});
    removed(before.sliderDrivers,next.sliderDrivers,[&](size_t slot){
        resetConstraint(fx,Node::slider,slot);
    });
    removed(before.boneDrivers,next.boneDrivers,[&](size_t slot){
        setControlLayer(fx,boneLayerParam(slot),0);
        for (auto p:{bonePosParam(slot),boneXParam(slot),boneYParam(slot)}) clearExpression(fx,p);
        for (auto p:{boneMixParam(slot),boneModeParam(slot)}) fx.stream(p).clearKeys();
    });
    removed(before.textureReplaces,next.textureReplaces,[&](size_t slot){
        resetTextureSlot(fx,slot);
    });
    if (!rig.physics.empty() || !next.ikDrivers.empty() || !next.boneDrivers.empty()) bindWorld(fx);
    if (write) write(next);
    else if (!next.links.empty()) {
        std::vector<std::pair<int,std::string>> remapped;
        for (auto& l:next.links) {
            auto old=std::find_if(before.links.begin(),before.links.end(),[&](auto& prev){return prev.layer==l.layer;});
            if (old==before.links.end() || !(old->target==l.target))
                remapped.emplace_back(l.layer,encodeBakeTag(l));
        }
        setLayerComments(h,h.compId(fx.layer),remapped);
    }
    syncViews(fx,next);
    fx.write(next);
    return true;
}

bool reload(Instance& fx,const Review& review) {
    return updateAsset(fx,{},{},review);
}

bool replaceFile(Instance& fx,const fs::path& file,const ChooseMode& choose,const Review& review,
                 std::optional<bool> importToAE,const std::string& skeleton) {
    return !file.empty() && updateAsset(fx,file,choose,review,importToAE,skeleton);
}

void clearFile(Instance& fx) {
    auto before=fx.read();
    if (before.file.empty()) return;
    Undo undo(fx.host,tr("清除 Spine 动画","Clear Spine Animation"));
    resetArrangement(fx,before,false);
    fx.write({});
    Comp(fx.host,fx.layer).select(fx.layer);
}

void setSkins(Instance& fx,const std::vector<std::string>& names,bool key) {
    auto b=fx.read();
    auto source=sourceFor(fx.host,b);
    auto& skins=source->rig().skins;
    for (auto& name:names)
        if (std::find(skins.begin(),skins.end(),name)==skins.end()) throw std::runtime_error(tr("找不到皮肤 ","Skin not found  ")+name);
    auto& stream=fx.stream(SkinId);
    bool keyed=stream.count()>0;
    Undo undo(fx.host,(key || keyed)?tr("插入 Spine 皮肤关键帧","Keyframe Spine Skins"):tr("切换 Spine 皮肤","Change Spine Skins"));
    if (key || keyed) {
        double now=fx.current();
        if (!keyed && now>1e-6) stream.setKey(ticks(0),scalar(b.skinId(b.skins)),true);
        stream.setKey(ticks(now),scalar(b.skinId(names)),true);
    } else {
        b.skins=names;
        stream.set(scalar(0));
    }
    syncViews(fx,b);
    fx.write(b);
}
void clearSkinKeys(Instance& fx) {
    auto b=fx.read();
    auto& stream=fx.stream(SkinId);
    int currentId=int(std::round(fx.value(SkinId,fx.current())));
    if (stream.count()>0 || currentId>0) b.skins=b.skinSet(currentId);
    Undo undo(fx.host,tr("清除 Spine 皮肤关键帧","Clear Spine Skin Keys"));
    stream.clearKeys();
    stream.set(scalar(0));
    syncViews(fx,b);
    fx.write(b);
}
static void excludeHidden(std::vector<std::string>& names,const std::vector<std::string>& hidden) {
    names.erase(std::remove_if(names.begin(),names.end(),[&](auto& name){
        return std::find(hidden.begin(),hidden.end(),name)!=hidden.end();
    }),names.end());
}
void toggleSoloSlots(Instance& fx,std::vector<std::string> names) {
    auto b=fx.read();
    int id=int(std::round(fx.value(VisId,fx.current())));
    const auto& hidden=(fx.stream(VisId).count()>0 || id>0)?b.hiddenSet(id):b.hiddenSlots;
    excludeHidden(names,hidden);
    if (names.empty()) return;
    auto source=sourceFor(fx.host,b);
    for (auto& name:names) {
        auto it=std::find(b.soloSlots.begin(),b.soloSlots.end(),name);
        if (it!=b.soloSlots.end()) b.soloSlots.erase(it);
        else {
            slotIndex(source->rig(),name);
            b.soloSlots.push_back(std::move(name));
        }
    }
    Undo undo(fx.host,tr("切换 Spine 插槽独奏","Solo Spine Slot"));
    syncViews(fx,b);
    fx.write(b);
}
void setSlotVisibility(Instance& fx,std::vector<std::string> hidden,bool key) {
    auto b=fx.read();
    auto source=sourceFor(fx.host,b);
    auto& slots=source->rig().slots;
    std::sort(hidden.begin(),hidden.end());
    hidden.erase(std::unique(hidden.begin(),hidden.end()),hidden.end());
    for (auto& name:hidden)
        if (std::none_of(slots.begin(),slots.end(),[&](auto& s){return s.name==name;}))
            throw std::runtime_error(tr("找不到插槽 ","Slot not found  ")+name);
    excludeHidden(b.soloSlots,hidden);
    auto& stream=fx.stream(VisId);
    bool keyed=stream.count()>0;
    Undo undo(fx.host,(key || keyed)?tr("插入 Spine 插槽显隐关键帧","Keyframe Spine Slot Visibility"):tr("切换 Spine 插槽显隐","Toggle Spine Slot Visibility"));
    if (key || keyed) {
        double now=fx.current();
        if (!keyed && now>1e-6) stream.setKey(ticks(0),scalar(b.hiddenId(b.hiddenSlots)),true);
        stream.setKey(ticks(now),scalar(b.hiddenId(hidden)),true);
    } else {
        b.hiddenSlots=std::move(hidden);
        stream.set(scalar(0));
    }
    syncViews(fx,b);
    fx.write(b);
}
void clearSlotVisKeys(Instance& fx) {
    auto b=fx.read();
    auto& stream=fx.stream(VisId);
    int currentId=int(std::round(fx.value(VisId,fx.current())));
    if (stream.count()>0 || currentId>0) b.hiddenSlots=b.hiddenSet(currentId);
    excludeHidden(b.soloSlots,b.hiddenSlots);
    Undo undo(fx.host,tr("清除 Spine 插槽显隐关键帧","Clear Spine Slot Visibility Keys"));
    stream.clearKeys();
    stream.set(scalar(0));
    syncViews(fx,b);
    fx.write(b);
}
}
