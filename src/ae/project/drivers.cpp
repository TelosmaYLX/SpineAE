#include "project/actions.h"
#include <algorithm>
#include <cmath>

namespace sae::ae::project {
void setControlLayer(Instance& fx,Param p,int id) {
    AEGP_StreamVal2 value{};
    value.layer_id=id;
    fx.stream(p).set(value);
}
static std::string controlExpression(Param layer,const std::string& operation) {
    return "try{var l=thisProperty.propertyGroup(1)("+std::to_string(layer)+");var w="+operation+
        ";[w[0],w[1],w.length>2?w[2]:0];}catch(e){[0,0,-999999];}";
}

void resetConstraint(Instance& fx,Node kind,size_t slot) {
    auto reset=[&](Param p) {
        auto& stream=fx.stream(p);
        stream.clearKeys();
        stream.set(scalar(parameters[p-1].value));
    };
    if (kind==Node::slider) {
        reset(sliderParam(slot));
        reset(sliderMixParam(slot));
        reset(sliderModeParam(slot));
    } else if (kind==Node::transform) {
        reset(transformMixParam(slot));
        reset(transformWeightModeParam(slot));
    } else {
        reset(pathWeightModeParam(slot));
        reset(pathMixParam(slot));
        reset(pathPositionParam(slot));
        reset(pathSpacingParam(slot));
        fx.stream(pathMaskParam(slot)).set({});
    }
}

namespace {
std::set<std::wstring> layerNames(const Comp& comp) {
    A_long n=0;
    SAE_CHECK(comp.host.layers->AEGP_GetCompNumLayers(comp.comp,&n));
    std::set<std::wstring> used;
    for (A_long i=0;i<n;++i) {
        AEGP_LayerH l=nullptr;
        SAE_CHECK(comp.host.layers->AEGP_GetCompLayerByIndex(comp.comp,i,&l));
        AEGP_MemHandle h=nullptr;
        SAE_CHECK(comp.host.layers->AEGP_GetLayerName(comp.host.id,l,&h,nullptr));
        used.insert(takeText(comp.host.basic,h));
    }
    return used;
}
std::wstring uniqueLayerName(std::set<std::wstring>& used,const std::wstring& base) {
    if (used.insert(base).second) return base;
    for (int k=2;;++k) {
        auto candidate=base+L" "+std::to_wstring(k);
        if (used.insert(candidate).second) return candidate;
    }
}
template<class List>
int freeDriverSlot(const List& list,size_t limit=driverSlots) {
    for (int s=0;s<int(limit);++s)
        if (std::none_of(list.begin(),list.end(),[&](auto& d){return d.slot==s;})) return s;
    return -1;
}
std::vector<AEGP_LayerH> unusedControls(const Comp& comp,AEGP_LayerH master,const Binding& next,std::set<int> controls) {
    if (controls.empty()) return {};
    auto& h=comp.host;
    // Duplicating a Spine layer can leave both masters using the same null.
    auto keepShared=[&](const Binding& binding) {
        if (binding.owner) return;
        for (auto& d:binding.boneDrivers) controls.erase(d.layer);
        for (auto& d:binding.ikDrivers) controls.erase(d.layer);
        for (auto& link:binding.links) controls.erase(link.layer);
    };
    keepShared(next);
    A_long count=0;
    SAE_CHECK(h.layers->AEGP_GetCompNumLayers(comp.comp,&count));
    for (A_long i=0;i<count && !controls.empty();++i) {
        AEGP_LayerH layer=nullptr;
        SAE_CHECK(h.layers->AEGP_GetCompLayerByIndex(comp.comp,i,&layer));
        if (auto parent=h.parent(layer)) controls.erase(h.layerId(parent));
        if (layer==master) continue;
        if (auto other=Instance::find(h,layer)) keepShared(other->read());
    }
    std::vector<AEGP_LayerH> remove;
    for (int id:controls) {
        auto layer=comp.find(id);
        if (!layer || layer==master) continue;
        auto flags=h.flags(layer);
        if (!(flags&AEGP_LayerFlag_NULL_LAYER)) continue;
        if (flags&AEGP_LayerFlag_LOCKED) throw std::runtime_error(tr("请先解锁控制层","Unlock the control layer"));
        remove.push_back(layer);
    }
    return remove;
}
void resetIkParams(Instance& fx,size_t slot,SaBoneMode mode) {
    auto& mix=fx.stream(ikMixParam(slot));
    mix.clearKeys();
    mix.set(scalar(100));
    auto& modeStream=fx.stream(ikModeParam(slot));
    modeStream.clearKeys();
    modeStream.set(scalar(mode));
}
}
size_t changeConstraints(Instance& fx,const std::vector<ConstraintKey>& keys,bool bind,SaBoneMode mode,BakeOptions options) {
    auto& h=fx.host;
    auto original=fx.read();
    if (original.owner || original.file.empty()) throw std::runtime_error(tr("请选择 Spine 主图层","Select the main Spine layer"));
    auto source=bind?sourceFor(h,original):nullptr;
    // Reserve every slot in a local copy. All IK references come from the same unmodified pose.
    auto b=original;
    std::vector<std::pair<Node,int>> slots;
    std::vector<int> targets;
    std::vector<PathBind> pathBinds;
    for (auto& key:keys) {
        auto kind=key.first;
        const auto& name=key.second;
        if (kind!=Node::ik && !effectConstraint(kind)) continue;
        auto change=[&](auto& list,size_t limit,auto append) {
            auto it=std::find_if(list.begin(),list.end(),[&](auto& d){return d.constraint==name;});
            if (bind==(it!=list.end())) return;
            int slot;
            if (bind) {
                auto c=findConstraint(source->rig(),key);
                if (!c) throw std::runtime_error(tr("找不到约束 ","Constraint not found  ")+name);
                slot=freeDriverSlot(list,limit);
                if (slot<0) throw std::runtime_error(name+tr(" 超出上限，每层同类最多 "," limit per layer  ")+std::to_string(limit)+tr(" 个"," controls"));
                append(slot,*c);
            } else {
                slot=it->slot;
                list.erase(it);
            }
            slots.emplace_back(kind,slot);
        };
        if (kind==Node::ik) {
            change(b.ikDrivers,driverSlots,[&](int slot,const Constraint& c){
                b.ikDrivers.push_back({name,0,slot});
                targets.push_back(c.target);
            });
        } else {
            auto& list=kind==Node::slider?b.sliderDrivers:kind==Node::path?b.pathDrivers:b.transformDrivers;
            change(list,kind==Node::slider?driverSlots:constraintSlots,[&](int slot,const Constraint& c){
                list.push_back({name,slot});
                if (kind==Node::path && c.target>=0) pathBinds.push_back({list.size()-1,c.target});
            });
        }
    }
    if (slots.empty()) return 0;
    std::vector<Vec2> positions;
    auto first=original.ikDrivers.size();
    if (!targets.empty()) {
        auto& rig=source->rig();
        auto playback=fx.playback(original);
        fx.enableDrivers(playback,original,rig);
        Timeline tl(rig,std::move(playback));
        auto player=source->checkout();
        auto now=fx.current();
        auto frame=player.sample(tl,now,SA_POSE);
        auto matrix=fx.placement(now,fx.width,fx.height,tl).matrix(b.reference);
        for (auto index:targets) {
            auto& d=b.ikDrivers[first+positions.size()];
            if (uint32_t(index)>=frame.bone_count || !frame.bones[index].active)
                throw std::runtime_error(tr("当前姿态中 IK 目标骨骼未激活 ","Inactive IK target  ")+d.constraint);
            auto& bone=frame.bones[index];
            d.refX=bone.x; d.refY=bone.y;
            positions.push_back(matrix.map(bone.x,bone.y));
        }
    }
    Comp comp(h,fx.layer);
    WritePathMasks writeMasks;
    if (!pathBinds.empty()) writeMasks=preparePathMasks(fx,comp,original,*source,std::move(pathBinds),options);
    std::set<int> released;
    if (b.ikDrivers.size()<original.ikDrivers.size())
        for (auto& d:original.ikDrivers) released.insert(d.layer);
    auto remove=unusedControls(comp,fx.layer,b,std::move(released));
    Undo undo(h,bind?tr("绑定 Spine 约束","Bind Spine Constraints"):tr("解除 Spine 约束绑定","Unbind Spine Constraints"));
    std::vector<AEGP_LayerH> controls;
    if (!positions.empty()) {
        auto used=layerNames(comp);
        bool threeD=(h.flags(fx.layer)&AEGP_LayerFlag_LAYER_IS_3D)!=0;
        A_Time start{},duration{};
        SAE_CHECK(h.layers->AEGP_GetLayerInPoint(fx.layer,AEGP_LTimeMode_CompTime,&start));
        SAE_CHECK(h.layers->AEGP_GetLayerDuration(fx.layer,AEGP_LTimeMode_CompTime,&duration));
        bindWorld(fx);
        for (auto pos:positions) {
            auto& d=b.ikDrivers[first+controls.size()];
            auto layer=comp.nullObject(uniqueLayerName(used,wide(d.constraint)+tr(L" 控制",L" Control")),fx.layer,threeD);
            neutral(h,layer,threeD);
            Stream(h,layer,AEGP_LayerStream_POSITION).set(vector(pos.x,pos.y,0));
            SAE_CHECK(h.layers->AEGP_SetLayerInPointAndDuration(layer,AEGP_LTimeMode_CompTime,&start,&duration));
            d.layer=h.layerId(layer);
            setControlLayer(fx,ikLayerParam(d.slot),d.layer);
            setExpression(fx,ikPosParam(d.slot),controlExpression(ikLayerParam(d.slot),"l.toWorld(l.anchorPoint)"));
            controls.push_back(layer);
        }
    }
    for (auto [kind,slot]:slots) {
        if (kind!=Node::ik) resetConstraint(fx,kind,slot);
        else {
            if (!bind) {
                setControlLayer(fx,ikLayerParam(slot),0);
                clearExpression(fx,ikPosParam(slot));
            }
            resetIkParams(fx,slot,bind?mode:SA_BONE_ADDITIVE);
        }
    }
    if (writeMasks) writeMasks(b);
    syncViews(fx,b);
    fx.write(b);
    for (auto layer:remove) SAE_CHECK(h.layers->AEGP_DeleteLayer(layer));
    if (!controls.empty()) comp.select(controls);
    return slots.size();
}
void revealDriver(Instance& fx,const ConstraintKey& key) {
    auto& [kind,name]=key;
    int slot=driverSlot(fx.read(),kind,name);
    if (slot<0) throw std::runtime_error(tr("绑定已解除","Control is no longer bound"));
    Param p;
    switch (kind) {
    case Node::ik: p=ikMixParam(slot);break;
    case Node::bone: p=boneMixParam(slot);break;
    case Node::slider: p=sliderParam(slot);break;
    case Node::path: p=pathMixParam(slot);break;
    case Node::transform: p=transformMixParam(slot);break;
    case Node::slot: p=textureLayerParam(slot);break;
    default: return;
    }
    // AE 27 crashes when AEGP_SetSelection receives an effect parameter stream.
    // Select the layer natively and use numeric indices for the scripting API.
    auto& h=fx.host;
    int index=-1;
    auto effect=h.findEffect(fx.layer,&index);
    if (!effect) throw std::runtime_error(tr("找不到 Spine 效果","Spine effect not found"));
    h.effects->AEGP_DisposeEffect(effect);
    Comp(h,fx.layer).select(fx.layer);
    auto code="app.project.itemByID("+std::to_string(h.compId(fx.layer))+").selectedLayers[0].effect("+
        std::to_string(index+1)+")("+std::to_string(p)+").selected=true;";
    auto result=runScript(h.basic,h.id,code.c_str(),false);
    if (!result) SAE_CHECK(result.err?result.err:A_Err_GENERIC);
}
static void selectControlLayers(const Comp& comp,const std::vector<AEGP_LayerH>& layers) {
    // GetActiveLayer returns null for a multi-selection. Only skip an exact single-layer repeat.
    if (layers.size()==1 && comp.host.selected()==layers.front()) return;
    comp.select(layers);
}
void selectControls(Instance& fx,const std::vector<std::string>& constraints) {
    auto b=fx.read();
    Comp comp(fx.host,fx.layer);
    std::vector<AEGP_LayerH> layers;
    for (auto& name:constraints) {
        auto it=std::find_if(b.ikDrivers.begin(),b.ikDrivers.end(),[&](auto& d){return d.constraint==name;});
        if (it==b.ikDrivers.end()) throw std::runtime_error(tr("该 IK 约束未绑定","IK constraint is unbound"));
        auto layer=comp.find(it->layer);
        if (!layer) throw std::runtime_error(tr("控制层已删除，请解除绑定后重新创建","Missing control layer. Unbind and recreate it."));
        layers.push_back(layer);
    }
    selectControlLayers(comp,layers);
}
namespace {
void resetBoneParams(Instance& fx,size_t slot,SaBoneMode mode) {
    auto& mix=fx.stream(boneMixParam(slot));
    mix.clearKeys();
    mix.set(scalar(100));
    auto& modeStream=fx.stream(boneModeParam(slot));
    modeStream.clearKeys();
    modeStream.set(scalar(mode));
}
}
size_t bindBones(Instance& fx,const std::vector<std::string>& bones,SaBoneMode mode) {
    auto& h=fx.host;
    Comp comp(h,fx.layer);
    auto b=fx.read();
    if (b.owner || b.file.empty()) throw std::runtime_error(tr("请选择 Spine 主图层","Select the main Spine layer"));
    std::set<std::string> seen;
    for (auto& d:b.boneDrivers) seen.insert(d.bone);
    std::vector<std::string> pending;
    for (auto& bone:bones) if (seen.insert(bone).second) pending.push_back(bone);
    if (pending.empty()) return 0;
    if (b.boneDrivers.size()+pending.size()>boneDriverSlots)
        throw std::runtime_error(tr("每层最多控制 ","Bone limit per layer  ")+std::to_string(boneDriverSlots)+tr(" 根骨骼，已绑定 ",", bound  ")+
                                 std::to_string(b.boneDrivers.size())+tr(" 根，本次需新增 ",", requested  ")+std::to_string(pending.size())+tr(" 根"," bones"));
    auto source=sourceFor(h,b);
    auto& rig=source->rig();
    // Validate the whole selection against one pose before changing the comp.
    auto first=b.boneDrivers.size();
    std::vector<Pin> pins;
    {
        auto playback=fx.playback(b);
        fx.enableDrivers(playback,b,rig);
        Timeline tl(rig,std::move(playback));
        auto player=source->checkout();
        auto now=fx.current();
        auto frame=player.sample(tl,now,SA_POSE);
        auto matrix=fx.placement(now,fx.width,fx.height,tl).matrix(b.reference);
        for (auto& bone:pending) {
            int index=findTarget(rig,{bone});
            if (index<0) throw std::runtime_error(tr("找不到骨骼 ","Bone not found  ")+bone);
            if (uint32_t(index)>=frame.bone_count || !frame.bones[index].active)
                throw std::runtime_error(tr("当前姿态中骨骼未激活 ","Inactive bone  ")+bone);
            auto m0=frame.bones[index];
            auto pin=decompose(m0,matrix);
            if (!std::isfinite(pin.scaleX) || std::fabs(pin.scaleX)<1e-3f) pin.scaleX=100.f;
            if (!std::isfinite(pin.scaleY) || std::fabs(pin.scaleY)<1e-3f) pin.scaleY=100.f;
            pins.push_back(pin);
            int slot=freeDriverSlot(b.boneDrivers,boneDriverSlots);
            b.boneDrivers.push_back({bone,0,slot,m0.x,m0.y,m0.a,m0.b,m0.c,m0.d});
        }
    }
    auto used=layerNames(comp);
    std::vector<AEGP_LayerH> layers;
    bool threeD=(h.flags(fx.layer)&AEGP_LayerFlag_LAYER_IS_3D)!=0;
    A_Time start{},duration{};
    SAE_CHECK(h.layers->AEGP_GetLayerInPoint(fx.layer,AEGP_LTimeMode_CompTime,&start));
    SAE_CHECK(h.layers->AEGP_GetLayerDuration(fx.layer,AEGP_LTimeMode_CompTime,&duration));
    Undo undo(h,tr("创建 Spine 控制层","Bind Spine Bones"));
    bindWorld(fx);
    for (size_t i=0;i<pins.size();++i) {
        auto& d=b.boneDrivers[first+i];
        auto& pin=pins[i];
        auto name=uniqueLayerName(used,wide(d.bone)+tr(L" 控制",L" Control"));
        auto slot=size_t(d.slot);
        // Initialize once in the master layer's space. Leave all null transforms editable.
        auto nullLayer=comp.nullObject(name,fx.layer,threeD);
        neutral(h,nullLayer,threeD);
        Stream(h,nullLayer,AEGP_LayerStream_POSITION).set(vector(pin.position.x,pin.position.y,0));
        Stream(h,nullLayer,AEGP_LayerStream_ROTATE_Z).set(scalar(pin.rotation));
        Stream(h,nullLayer,AEGP_LayerStream_SCALE).set(vector(pin.scaleX,pin.scaleY,100));
        SAE_CHECK(h.layers->AEGP_SetLayerInPointAndDuration(nullLayer,AEGP_LTimeMode_CompTime,&start,&duration));
        auto layer=boneLayerParam(slot);
        setControlLayer(fx,layer,h.layerId(nullLayer));
        setExpression(fx,bonePosParam(slot),controlExpression(layer,"l.toWorld(l.anchorPoint)"));
        setExpression(fx,boneXParam(slot),controlExpression(layer,worldAxis("l",1,0)));
        setExpression(fx,boneYParam(slot),controlExpression(layer,worldAxis("l",0,-1)));
        resetBoneParams(fx,slot,mode);
        d.layer=h.layerId(nullLayer);
        layers.push_back(nullLayer);
    }
    syncViews(fx,b);
    fx.write(b);
    comp.select(layers);
    return layers.size();
}
size_t unbindBones(Instance& fx,const std::vector<std::string>& bones) {
    auto& h=fx.host;
    auto b=fx.read();
    if (b.owner || b.file.empty()) throw std::runtime_error(tr("请选择 Spine 主图层","Select the main Spine layer"));
    Comp comp(h,fx.layer);
    std::set<std::string> selected(bones.begin(),bones.end());
    std::set<int> controls;
    std::vector<int> slots;
    auto& drivers=b.boneDrivers;
    drivers.erase(std::remove_if(drivers.begin(),drivers.end(),[&](auto& d) {
        if (!selected.count(d.bone)) return false;
        slots.push_back(d.slot);
        if (d.layer) controls.insert(d.layer);
        return true;
    }),drivers.end());
    if (slots.empty()) return 0;

    auto remove=unusedControls(comp,fx.layer,b,std::move(controls));
    Undo undo(h,tr("解除 Spine 控制层","Unbind Spine Bones"));
    for (int slot:slots) {
        if (slot<0 || size_t(slot)>=boneDriverSlots) continue;
        setControlLayer(fx,boneLayerParam(slot),0);
        clearExpression(fx,bonePosParam(size_t(slot)));
        clearExpression(fx,boneXParam(size_t(slot)));
        clearExpression(fx,boneYParam(size_t(slot)));
        resetBoneParams(fx,size_t(slot),SA_BONE_ADDITIVE);
    }
    syncViews(fx,b);
    fx.write(b);
    for (auto layer:remove) SAE_CHECK(h.layers->AEGP_DeleteLayer(layer));
    return slots.size();
}
void editBone(Instance& fx,const std::string& name,const BoneEdit& change,bool checkOnly) {
    const auto& h=fx.host;
    auto b=fx.read();
    if (std::none_of(b.boneDrivers.begin(),b.boneDrivers.end(),[&](auto& d){
            return d.bone==name && d.layer==change.control;
        })) throw std::runtime_error(tr("骨骼绑定已改变，请重新选择","Bindings changed. Select again."));
    auto layer=Comp(h,fx.layer).find(change.control);
    if (!layer || !(h.flags(layer)&AEGP_LayerFlag_NULL_LAYER))
        throw std::runtime_error(tr("找不到骨骼控制层","Bone control layer not found"));
    if (h.flags(layer)&AEGP_LayerFlag_LOCKED) throw std::runtime_error(tr("请先解锁控制层","Unlock the control layer"));
    if (std::abs(fx.current()-change.time)>1e-5) throw std::runtime_error(tr("当前时间已改变，请重新拖动","Time changed. Drag again."));
    auto edit=change;
    double dz=0;
    auto parent=h.parent(layer);
    if (parent!=fx.layer && !scaling(edit.grip)) {
        // The user can insert a parent or detach the control. Convert vectors, not points.
        A_Time at{};
        SAE_CHECK(h.layers->AEGP_GetLayerCurrentTime(fx.layer,AEGP_LTimeMode_CompTime,&at));
        auto space=parentSpace(h,fx.layer,parent,at);
        auto& u=space.u;
        auto& v=space.v;
        if (edit.grip==Grip::move && (h.flags(layer)&AEGP_LayerFlag_LAYER_IS_3D))
            dz=u.z*(edit.to.x-edit.from.x)+v.z*(edit.to.y-edit.from.y);
        if (edit.grip==Grip::rotate) {
            double det=u.x*v.y-u.y*v.x;
            if (!(std::abs(det)>1e-12)) throw std::runtime_error(tr("控制层父级无法转换旋转","Cannot convert parent rotation"));
            if (det<0) edit.turns=-edit.turns;
        }
        auto local=[&](Vec2 p) {
            return Vec2{float(u.x*p.x+v.x*p.y),float(u.y*p.x+v.y*p.y)};
        };
        edit.from=local(edit.from);
        edit.to=local(edit.to);
    }
    auto property=edit.grip==Grip::move?AEGP_LayerStream_POSITION:
                  edit.grip==Grip::rotate?AEGP_LayerStream_ROTATE_Z:AEGP_LayerStream_SCALE;
    Stream stream(h,layer,property);
    if (edit.grip==Grip::move) {
        Suite<AEGP_DynamicStreamSuite4> api(h.basic,kAEGPDynamicStreamSuite,kAEGPDynamicStreamSuiteVersion4);
        A_Boolean separated=false;
        SAE_CHECK(api->AEGP_AreDimensionsSeparated(stream.ref,&separated));
        if (separated) throw std::runtime_error(tr("请先合并控制层的位置维度","Combine control position dimensions first"));
    }
    A_Boolean expression=false;
    SAE_CHECK(h.streams->AEGP_GetExpressionState(h.id,stream.ref,&expression));
    if (expression) throw std::runtime_error(tr("该控制属性已由表达式驱动","Control has an expression"));
    if (checkOnly) return;
    A_Time time{};
    SAE_CHECK(h.layers->AEGP_GetLayerCurrentTime(layer,AEGP_LTimeMode_LayerTime,&time));
    auto value=Value(h,stream,time).data.val;
    switch (edit.grip) {
    case Grip::move:
        value.three_d.x+=edit.to.x-edit.from.x;
        value.three_d.y+=edit.to.y-edit.from.y;
        if (dz) value.three_d.z+=dz;
        break;
    case Grip::rotate: value.one_d+=edit.angle()*57.29577951308232;break;
    case Grip::scale: case Grip::scaleX: case Grip::scaleY: {
        auto k=edit.scaleFactors();
        value.three_d.x*=k.x;
        value.three_d.y*=k.y;
        break;
    }
    default: return;
    }
    Undo undo(h,tr("调整 Spine 骨骼控制层","Edit Spine Bone Control"));
    if (stream.count()) stream.setKey(time,value);
    else stream.set(value);
}
void selectBoneControls(Instance& fx,const std::vector<std::string>& bones) {
    auto b=fx.read();
    Comp comp(fx.host,fx.layer);
    std::set<std::string> selected(bones.begin(),bones.end());
    std::vector<AEGP_LayerH> layers;
    for (auto& d:b.boneDrivers) {
        if (!selected.count(d.bone)) continue;
        auto layer=comp.find(d.layer);
        if (!layer) throw std::runtime_error(d.bone+tr(" 控制层已删除，请解除绑定后重新创建"," control deleted. Unbind and recreate it."));
        layers.push_back(layer);
    }
    if (layers.empty()) throw std::runtime_error(tr("所选骨骼未绑定控制层","No control layer for this bone"));
    selectControlLayers(comp,layers);
}
}
