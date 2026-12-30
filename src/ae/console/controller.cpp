#include "console/console.h"
#include "panel/update.h"
#include "panel/dialog.h"
#include "panel/popup.h"
#include <algorithm>
#include <sstream>

namespace sae::ae::console {
using namespace project;
namespace {
std::unique_ptr<Instance> active(Session& h) {
    auto selected=h.selected();
    if (!selected) return {};
    if (auto fx=Instance::find(h,selected)) {
        auto b=fx->read();
        if (!b.refRegion.empty()) return {};
        if (!b.owner) return fx;
        return Instance::find(h,h.parent(selected));
    }
    if (!(h.flags(selected)&AEGP_LayerFlag_NULL_LAYER)) return {};
    if (int master=findBakeMaster(h,selected)) {
        Comp comp(h,selected);
        if (auto layer=comp.find(master))
            if (auto fx=Instance::find(h,layer)) return fx;
    }
    int id=h.layerId(selected);
    auto owner=[&](AEGP_LayerH layer)->std::unique_ptr<Instance> {
        auto fx=Instance::find(h,layer);
        if (!fx) return {};
        auto b=fx->read();
        if (b.owner) return {};
        for (auto& link:b.links) if (link.layer==id) return fx;
        for (auto& driver:b.ikDrivers) if (driver.layer==id) return fx;
        for (auto& driver:b.boneDrivers) if (driver.layer==id) return fx;
        return {};
    };
    for (auto p=h.parent(selected);p;p=h.parent(p))
        if (auto fx=owner(p)) return fx;
    // A control can live outside the Spine hierarchy after AE reparenting.
    Comp comp(h,selected);
    A_long count=0;
    SAE_CHECK(h.layers->AEGP_GetCompNumLayers(comp.comp,&count));
    for (A_long i=0;i<count;++i) {
        AEGP_LayerH layer=nullptr;
        SAE_CHECK(h.layers->AEGP_GetCompLayerByIndex(comp.comp,i,&layer));
        if (auto fx=owner(layer)) return fx;
    }
    return {};
}

std::vector<std::string> chooseRigs(HWND parent,const fs::path& file,bool allowAll) {
    auto names=projectSkeletons(file);
    if (names.size()<2) return {""};
    return panel::chooseSkeletons(parent,names,allowAll);
}

void report(HWND window,const Source& source) {
    auto& a=source.asset();
    auto& rig=source.rig();
    std::wostringstream s;
    s << a.path.filename().wstring();
    if (!a.skeleton.empty()) s << L" [" << wide(a.skeleton) << L"]";
    s << L"   " << wide(a.projectVersion.empty()?a.header.tag:a.projectVersion) << L"\n"
      << rig.bones.size() << tr(L" 根骨骼   ",L" bones   ") << rig.actions.size() << tr(L" 个动画   ",L" animations   ")
      << rig.skins.size() << tr(L" 个皮肤\n\n",L" skins\n\n");
    if (!a.atlas.empty()) s << a.atlas.filename().wstring() << L"\n";
    for (auto& page:a.textures) if (page.available())
        s << page.path.filename().wstring() << L"   " << page.width << L" × " << page.height << (page.pma?tr(L"   预乘\n",L"   Premultiplied\n"):tr(L"   直通\n",L"   Straight\n"));
    const auto& missing=rig.missing;
    if (missing.empty()) s << tr(L"\n贴图完整",L"\nAll textures found");
    else {
        s << tr(L"\n缺失 ",L"\nMissing ") << missing.size() << tr(L" 项\n",L" items\n");
        auto shown=std::min<size_t>(missing.size(),12);
        for (size_t i=0;i<shown;++i) s << wide(missing[i]) << L"\n";
        if (shown<missing.size()) s << missing.size()-shown << tr(L" 项未显示",L" more");
    }
    panel::textureReport(window,s.str());
}
}

void Controller::wakeIdle() {
    if (idleRequested || !util || !*util) return;
    idleRequested=true;
    (*util)->AEGP_CauseIdleRoutinesToBeCalled();
}
void Controller::submit(Request request) {
    // A slow composition must not replay stale mouse positions after release.
    if (request.command==Command::seek && !request.frameStep && !queue.empty() &&
        queue.back().command==Command::seek && !queue.back().frameStep &&
        queue.back().layer==request.layer && queue.back().compId==request.compId) queue.back()=std::move(request);
    else if ((request.command==Command::selectBoneControl || request.command==Command::selectControl) &&
             !queue.empty() && queue.back().command==request.command && queue.back().compId==request.compId &&
             queue.back().layer==request.layer && queue.back().names==request.names) return;
    else if (request.command==Command::preview && !queue.empty() &&
             queue.back().command==Command::preview) return;
    else if ((request.command==Command::syncGuides || request.command==Command::syncMasks ||
              request.command==Command::syncTextures) && !queue.empty() &&
             queue.back().command==request.command && queue.back().layer==request.layer) return;
    else queue.push_back(std::move(request));
    wakeIdle();
}
void Controller::notify(const std::string& text,bool error) {
    if (view && view->window() && IsWindowVisible(view->window())) view->message(text);
    else if (error) panel::showError(main,wide(text));
}
// Between full inspections, read only the layer clock, even with baked links.
void Controller::updateTime() {
    auto& state=view->current();
    if (!state.layer || !state.rig) { previewing=false; return; }
    Session h(basic,id);
    if (auto layer=h.resolve(state.layer,state.compId,false))
        view->syncTime(Playback::sequenceTime(h.playbackTime(layer,&previewing),state.period));
    else previewing=false;
}
void Controller::update() {
    previewing=false;
    Session h(basic,id);
    ConsoleState state;
    auto& previous=view->current();
    std::unique_ptr<Instance> fx;
    if (view->locked())
        fx=Instance::find(h,h.resolve(previous.layer,previous.compId));
    if (!fx) fx=active(h);
    // Resolve the previous target again in the active comp. AE handles may expire
    // between idle callbacks after a deletion, undo or project change.
    if (!fx && previous.layer && !previous.binding.file.empty() && !view->locked()) {
        fx=Instance::find(h,h.resolve(previous.layer,previous.compId,false));
        state.retained=bool(fx);
    }
    if (fx) {
        state.layer=h.layerId(fx->layer);
        state.compId=h.compId(fx->layer);
        AEGP_MemHandle name=nullptr;
        SAE_CHECK(h.layers->AEGP_GetLayerName(h.id,fx->layer,&name,nullptr));
        state.layerName=takeText(basic,name);
        state.binding=fx->read();
    }
    if (!state.binding.file.empty()) {
        state.guides=viewFlags(*fx);
        auto& b=state.binding;
        try {
            auto source=sourceFor(h,b);
            Comp comp(h,fx->layer);
            for (auto& d:b.ikDrivers) if (!d.layer) state.error=tr("IK 控制层已删除，请重新绑定","IK control layer deleted. Bind again.");
            for (auto& d:b.boneDrivers) if (!d.layer) state.error=tr("骨骼控制层已删除，请重新绑定","Bone control layer deleted. Bind again.");
            state.version=source->asset().header.line();
            state.rig=std::shared_ptr<const Rig>(source,&source->rig());
            state.revision=source->asset().revision;
            state.skinKeyed=fx->stream(SkinId).count()>0;
            state.skinId=int(std::round(fx->value(SkinId,fx->current())));
            state.visKeyed=fx->stream(VisId).count()>0;
            int vid=int(std::round(fx->value(VisId,fx->current())));
            state.activeHidden=(state.visKeyed || vid>0)?b.hiddenSet(vid):b.hiddenSlots;
            state.slotTextures=readSlotTextures(*fx,b);
            b.links.erase(std::remove_if(b.links.begin(),b.links.end(),
                [&](auto& link){return !attached(comp,link);}),b.links.end());
            Playback playback;
            if (!b.links.empty() || b.markerRevision || view->animating()) playback=fx->playback(b);
            if (view->animating()) {
                state.period=playback.sequenceDuration();
                auto span=arrangement(*fx,comp,{});
                span.now=Playback::sequenceTime(h.playbackTime(fx->layer,&previewing),state.period);
                for (size_t n=0;n<state.lanes.size();++n) {
                    auto& lane=state.lanes[n];
                    auto& ids=trackParams[n];
                    lane=span;
                    lane.keyedStart=b.keyedStart[n];
                    auto& keys=playback.tracks[n].actions;
                    // A disabled overlay without keys has a default AE value, but no clip.
                    if (lane.end>lane.start && (!keys.empty() || !unusedOverlay(*fx,n)))
                        lane.clips=keys.empty()?fx->switches(b,n):keys;
                    lane.enabled=!ids.enabled || fx->value(ids.enabled,fx->current())!=0;
                    lane.loop=n?fx->value(ids.loop,fx->current())!=0:playback.tracks[0].loop.value(span.now)!=0;
                    lane.rate=fx->value(ids.rate,fx->current());
                    lane.uniform=lane.enabled && lane.rate!=0 && !fx->stream(ids.rate).count() &&
                        !fx->stream(ids.loop).count();
                    lane.setTime(span.now);
                }
            }
            if (!b.links.empty() || b.markerRevision) {
                Timeline timeline(*state.rig,std::move(playback));
                if (!b.links.empty()) state.dirty=dirty(*fx,b,timeline);
                if (b.markerRevision) state.eventsDirty=b.markerRevision!=markerRevision(*fx,timeline);
            }
        } catch (const std::exception& e) {
            state.error=e.what();
            state.dirty=!b.links.empty();
            state.eventsDirty=b.markerRevision!=0;
        }
    }
    if (state.rig && !state.error.empty() && state.error!=previous.error) view->message(state.error);
    view->update(std::move(state));
}

void Controller::execute(Request request) try {
    if (request.command==Command::show || request.command==Command::pickGuide) {
        Panels panels(basic,kAEGPPanelSuite,kAEGPPanelSuiteVersion1);
        A_Boolean shown=false,front=false;
        SAE_CHECK(panels->AEGP_IsShown(panelId,&shown,&front));
        if (!shown || !front) SAE_CHECK(panels->AEGP_ToggleVisibility(panelId));
        if (request.command==Command::pickGuide && view) {
            update();
            if (view->current().layer==request.layer && view->current().rig)
                view->picked(request.targets,false);
        }
        return;
    }
    Session h(basic,id);
    if (request.command==Command::importFile) {
        const bool dropped=!request.importPath.empty();
        Comp comp(h,nullptr,dropped);
        auto& path=request.importPath;
        if (!dropped) path=chooseFile(main);
        if (path.empty()) return;
        auto names=chooseRigs(main,path,true);
        if (names.empty()) return;
        std::vector<std::string> missing;
        importAsset(comp,path,&missing,std::nullopt,names);
        if (!missing.empty()) {
            std::wstring text=tr(L"以下图片缺失，请进行检查\n",L"Please check the following missing images.\n");
            for (auto& name:missing) text+=L"\n"+wide(name);
            panel::textureReport(main,text);
        }
        return;
    }
    if (request.command==Command::checkFiles || request.command==Command::relinkFiles || request.command==Command::collectFiles) {
        fs::path folder;
        if (request.command==Command::relinkFiles) {
            folder=chooseFile(main,tr(L"选择搜索目录（包含子目录）",L"Search folder and subfolders"));
            if (folder.empty()) return;
        }
        auto action=request.command==Command::relinkFiles?labels::relink()
                   :request.command==Command::collectFiles?labels::importAssets():nullptr;
        try {
            int count=manageFiles(h,request.command,folder,[&](const auto& text,bool confirm) {
                return panel::fileReport(main,text,confirm?action:nullptr);
            });
            if (count) {
                auto done=request.command==Command::collectFiles
                    ?tr(L"已导入 Spine 素材到 AE，更新 ",L"Imported Spine assets into AE, updated ")
                        +std::to_wstring(count)
                        +tr(L" 个图层。请保存工程，可使用 AE「文件 → 依赖项 → 收集文件」打包移交。",
                            L" layers. Save your project, then use File > Dependencies > Collect Files to package it.")
                    :tr(L"已更新 ",L"Updated ")+std::to_wstring(count)+tr(L" 个主图层。请保存工程。",L" main layers. Save your project.");
                panel::fileReport(main,done);
            }
        } catch (const fs::filesystem_error& e) {
            panel::showError(main,tr(L"无法访问文件或目录\n",L"Cannot access path\n")+e.path1().wstring()+L"\n"+e.path2().wstring());
        }
        return;
    }
    // Supervised controls post these notifications. Replacing the file or
    // closing its panel can invalidate the target before the next idle.
    bool sync=request.command==Command::syncGuides || request.command==Command::syncMasks || request.command==Command::syncTextures;
    if (sync && (!request.layer || !h.activeCompItem())) return;
    auto fx=request.layer?Instance::find(h,h.resolve(request.layer,request.compId)):active(h);
    if (sync && !fx) return;
    if (!fx) throw std::runtime_error(tr("请选中 Spine 图层","Select a Spine layer"));
    auto review=[&](AssetUpdate& update){ return panel::reviewUpdate(main,update); };
    switch (request.command) {
    case Command::reload:
        reload(*fx,review);break;
    case Command::relink:
    case Command::replace: {
        auto& path=request.importPath;
        path=chooseFile(main);
        if (path.empty()) return;
        auto names=chooseRigs(main,path,false);
        if (names.empty()) return;
        replaceFile(*fx,path,[&](const auto& from,const auto& to) {
            if (request.command==Command::relink) return ReplaceMode::keep;
            return panel::chooseReplacement(main,from,to,fx->read().skeleton,names.front());
        },review,std::nullopt,names.front());
        break;
    }
    case Command::clear:
        if (panel::confirmClear(main)) clearFile(*fx);
        break;
    case Command::report: {
        auto b=fx->read();
        report(main,*sourceFor(h,b));break;
    }
    case Command::insert:
        insertAction(*fx,request.names.at(0),request.track);break;
    case Command::trim:case Command::trimIn:case Command::transition:case Command::replaceClip:
    case Command::append:case Command::seek:case Command::drop:case Command::moveSwitch:case Command::removeSwitch:
        arrange(*fx,request);break;
    case Command::continuousPhysics: toggleContinuousPhysics(*fx);break;
    case Command::warmupCycles: setWarmupCycles(*fx,request.passes);break;
    case Command::addTrack:case Command::closeTrack:
        setEmptyTrack(*fx,request.track,request.command==Command::addTrack);break;
    case Command::enableTrack: toggleTrack(*fx,request.track);break;
    case Command::skins:case Command::skinKey:
        setSkins(*fx,request.names,request.command==Command::skinKey);break;
    case Command::clearSkinKeys: clearSkinKeys(*fx);break;
    case Command::soloSlot: toggleSoloSlots(*fx,request.names);break;
    case Command::slotVisibility:case Command::slotVisKey:
        setSlotVisibility(*fx,request.names,request.command==Command::slotVisKey);break;
    case Command::clearSlotVisKeys: clearSlotVisKeys(*fx);break;
    case Command::bindConstraints: case Command::unbindConstraints: {
        bool bind=request.command==Command::bindConstraints;
        auto count=changeConstraints(*fx,request.constraints,bind,request.boneMode,bakeOptions());
        notify(std::string(bind?tr("已绑定 ","Bound "):tr("已解除 ","Unbound "))+std::to_string(count)+tr(" 个约束"," constraints"));
        break;
    }
    case Command::revealDriver: {
        revealDriver(*fx,request.constraints.at(0));
        constexpr AEGP_Command effectControls=2163;
        Suite<AEGP_CommandSuite1> commands(h.basic,kAEGPCommandSuite,kAEGPCommandSuiteVersion1);
        SAE_CHECK(commands->AEGP_DoCommand(effectControls));
        break;
    }
    case Command::selectControl:
        selectControls(*fx,request.names);break;
    case Command::bindBone: {
        auto count=bindBones(*fx,request.names,request.boneMode);
        notify(tr("已创建 ","Created ")+std::to_string(count)+tr(" 个控制层"," control layers"));
        break;
    }
    case Command::unbindBone: {
        auto count=unbindBones(*fx,request.names);
        notify(tr("已解除 ","Unbound ")+std::to_string(count)+tr(" 根骨骼的控制"," bone controls"));
        break;
    }
    case Command::editBone:
        editBone(*fx,request.boneEdit->bone,request.boneEdit->change);break;
    case Command::selectBaked: selectBaked(*fx,request.targets);break;
    case Command::selectBoneControl:
        selectBoneControls(*fx,request.names);break;
    case Command::selectMaster:
        selectMaster(*fx);break;
    case Command::bakeShapes: {
        int n=bakeShapes(*fx,request.names,bakeOptions());
        notify(tr("已烘焙 ","Baked ")+std::to_string(n)+tr(" 个形状图层"," shape layers"));
        break;
    }
    case Command::bakeMasks: {
        int n=bakeMasks(*fx,request.names,bakeOptions());
        notify(tr("已烘焙 ","Baked ")+std::to_string(n)+tr(" 条蒙版路径"," mask paths"));
        break;
    }
    case Command::create:case Command::refresh: {
        bool refresh=request.command==Command::refresh;
        int n=bake(*fx,request.targets,request.inherit,refresh,bakeOptions());
        notify(std::string(refresh?tr("已重新烘焙 ","Rebaked "):tr("已烘焙 ","Baked "))+std::to_string(n)+tr(" 个空对象"," nulls"));
        break;
    }
    case Command::clearMarkers: {
        int count=clearMarkers(*fx,request.names);
        notify(count?tr("已清除 ","Removed ")+std::to_string(count)+tr(" 个事件标记"," event markers"):tr("没有可清除的 Spine 事件标记","No Spine event markers"));
        break;
    }
    case Command::arrangeAudio: {
        int count=arrangeAudio(*fx,request.names);
        if (count) notify(tr("已排布 ","Placed ")+std::to_string(count)+tr(" 个音效"," sounds"));
        else notify(request.names.empty()?tr("当前范围内没有音效","No sounds in range"):
                    tr("所选事件在当前范围内没有音效","No sounds in range for selected events"));
        break;
    }
    case Command::events: {
        auto result=writeMarkers(*fx,request.names);
        std::string summary=tr("已写入 ","Wrote ")+std::to_string(result.written)+tr(" 个标记"," markers");
        if (!result.written && result.removed)
            summary=tr("已清除 ","Removed ")+std::to_string(result.removed)+tr(" 个旧标记"," old markers");
        if (result.skipped) summary+=tr("，跳过 ",", skipped ")+std::to_string(result.skipped)+tr(" 个重叠标记"," overlapping markers");
        notify(summary);
        break;
    }
    case Command::split:
        if (!request.layers || request.layers->before!=fx->read().parts)
            throw std::runtime_error(tr("分层已变化，请重试","Splits changed. Try again."));
        split(*fx,request.layers->after);
        break;
    case Command::guide: toggleGuide(*fx);break;
    case Command::syncMasks: syncMasks(*fx);break;
    case Command::syncTextures: syncTextures(*fx);break;
    case Command::replaceSlotTexture: {
        auto info=inspectSlotTexture(*fx,request.names.at(0));
        auto result=panel::editSlotTexture(main,info,chooseTextureFile);
        switch (result.action) {
        case panel::SlotTextureAction::bindLayer:
            bindSlotTexture(*fx,info.slotName,result.layerId,result.textureMode,result.hideLayer);
            notify(tr("已替换插槽贴图","Replaced slot texture"));
            break;
        case panel::SlotTextureAction::importFile:
            bindSlotTextureFile(*fx,info.slotName,result.importPath,result.textureMode,result.hideLayer);
            notify(tr("已导入并替换插槽贴图","Imported and replaced slot texture"));
            break;
        case panel::SlotTextureAction::createComp:
            createReplacementComp(*fx,info.slotName,result.width,result.height,info.regionName,
                                  result.includeReference,result.textureMode,result.openComp);
            notify(tr("已新建替换合成","Created texture comp"));
            break;
        case panel::SlotTextureAction::restore:
            unbindSlotTextures(*fx,{info.slotName});
            notify(tr("已恢复原贴图","Restored original texture"));
            break;
        case panel::SlotTextureAction::cancel: break;
        }
        break;
    }
    case Command::resetSlotTextureTransform:
        resetSlotTextureTransform(*fx,request.names.at(0));
        notify(tr("已重置贴图变换","Reset texture transform"));
        break;
    case Command::restoreSlotTexture: {
        auto count=unbindSlotTextures(*fx,request.names);
        notify(count>1?tr("已恢复 ","Restored ")+std::to_string(count)+tr(" 个插槽的原贴图"," slot textures"):
                       tr("已恢复原贴图","Restored original texture"));
        break;
    }
    case Command::selectTextureLayer: selectTextureLayer(*fx,request.names.at(0));break;
    case Command::openTextureComp: openTextureComp(*fx,request.names.at(0));break;
    case Command::selectSplitLayer: selectSplitLayer(*fx,request.names.at(0));break;
    case Command::syncGuides:
        if (viewFlags(*fx)) Comp(h,fx->layer).selectEffect(fx->layer);
        break;
    default: break;
    }
} catch (const MissingSkeletonVersion&) {
    if (_wcsicmp(request.importPath.extension().c_str(),L".json")) throw;
    panel::wrongJson(main);
}
}
