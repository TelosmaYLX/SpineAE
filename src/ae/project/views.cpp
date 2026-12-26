#include "project/actions.h"
#include <algorithm>
#include <set>

namespace sae::ae::project {
namespace {
std::unique_ptr<Instance> companion(const Comp& comp,Instance& master,int id) {
    auto layer=comp.find(id);
    if (!layer || comp.host.parent(layer)!=master.layer) return {};
    auto child=Instance::find(comp.host,layer);
    if (!child) return {};
    auto b=child->read();
    if (b.owner!=comp.host.layerId(master.layer)) return {};
    return child;
}
// A split has its own mask IDs. Resolve the active bake range on the master.
void linkedMaskRanges(Instance& master,Binding& b) {
    for (auto& d:b.pathDrivers) if (d.bakedMask && master.value(pathMaskParam(d.slot),0)!=d.bakedMask) {
        d.bakedMask=0;
        d.maskRanges.clear();
    }
}
Binding linked(Instance& master,const Binding& owner,size_t output) {
    auto b=owner;
    linkedMaskRanges(master,b);
    b.links.clear();
    b.shapes.clear();
    b.markerRevision=0;
    b.owner=master.host.layerId(master.layer);b.output=output;
    return b;
}

void expression(Instance& fx,Param output,const std::string& expr) {
    auto& h=fx.host;
    auto s=fx.stream(output).ref;
    SAE_CHECK(h.streams->AEGP_SetExpression(h.id,s,unicode(wide(expr))));
    SAE_CHECK(h.streams->AEGP_SetExpressionState(h.id,s,true));
}
void clearExpressionImpl(Instance& fx,Param output) {
    auto& h=fx.host;
    auto s=fx.stream(output).ref;
    SAE_CHECK(h.streams->AEGP_SetExpression(h.id,s,unicode(L"")));
    SAE_CHECK(h.streams->AEGP_SetExpressionState(h.id,s,false));
}

// Native expressions expose property values, but a linked expression has no keys of its own.
// Private streams provide the first key and the channels changing at each key.
// The effect reads these streams via normal PF checkouts, including on render-only hosts.
// Locate the effect by its private stream layout, independent of the display
// name and the position in the parent's effect stack.
const std::string parentEffect=
    "var fx; for(var j=1;fx=parent.effect(j);j++){try{if(fx("+std::to_string(WorldCenter)+
    ").name=='"+parameters[WorldCenter-1].label.en+"')break;}catch(e){}}\n";
// The master reports non-default groups once for every child. Keep scale
// and playback rate unquantized. A time-zero checkout is necessary only
// when the values at the child's origin can differ from the current ones.
std::string linkSummary() {
    std::string fields;
    for (auto& spec:parameters) {
        auto p=spec.param;
        auto field=linkFields[p];
        if (!field.output) continue;
        if (!fields.empty()) fields+=",";
        fields+=std::to_string(p)+","+std::to_string(int(spec.value))+","+
            std::to_string(p==Scale || p==Rate?0:linkBit(field.output));
    }
    return "var fx=thisProperty.propertyGroup(1),ids=["+fields+"],m="+std::to_string(linkReady)+";\n"
        "for(var i=0;i<ids.length;i+=3){var p=fx(ids[i]);"
        "if(p.numKeys)m|="+std::to_string(linkKeysBit)+";"
        "if(p.value!=p.valueAtTime(thisLayer.startTime))m|="+std::to_string(linkOriginChanged)+";"
        "if(p.value!=ids[i+1])m|=ids[i+2];}\n"
        "[m,fx("+std::to_string(Scale)+").value,fx("+std::to_string(Rate)+").value];";
}

// Each key reports all channels changing at that instant. Other curves keep
// their own sample times, even if an unrelated control has hundreds of keys.
std::string firstKey(const std::string& ids) {
    return "posterizeTime(0);\nvar fx=thisProperty.propertyGroup(1),ids=["+ids+"],first="+std::to_string(keyEnd)+";\n"
        "for(var i=0;i<ids.length;i++){var p=fx(ids[i]);"
        "if(p.numKeys)first=Math.min(first,thisLayer.sourceTime(p.key(1).time));}\nfirst;";
}
std::string nextKeys(const std::string& ids) {
    return "var fx=thisProperty.propertyGroup(1),ids=["+ids+"],next="+std::to_string(keyEnd)+",a=0,b=0,n="+std::to_string(keyBits)+";\n"
           "for(var i=0;i<ids.length;i++){\n"
           "  if(!ids[i])continue;\n"
           "  var p=fx(ids[i]);if(!p.numKeys)continue;\n"
           "  var k=p.nearestKey(time).index;\n"
           "  if(p.key(k).time<=time+0.000001)k++;\n"
           "  if(k>p.numKeys)continue;\n"
           "  var t=thisLayer.sourceTime(p.key(k).time);\n"
           "  if(t<next){next=t;a=b=0;}\n"
           "  if(t==next){if(i<n)a|=1<<i;else b|=1<<(i-n);}\n"
           "}\n[next,a,b];";
}
std::wstring maskExpression(const Instance& master,A_long index) {
    auto& h=master.host;
    Suite<AEGP_DynamicStreamSuite4> dynamic(h.basic,kAEGPDynamicStreamSuite,kAEGPDynamicStreamSuiteVersion4);
    Stream layer(h),group(h);
    SAE_CHECK(dynamic->AEGP_GetNewStreamRefForLayer(h.id,master.layer,&layer.ref));
    SAE_CHECK(dynamic->AEGP_GetNewStreamRefByMatchname(h.id,layer.ref,"ADBE Mask Parade",&group.ref));
    auto nameOf=[&](A_long i) {
        Stream stream(h);
        SAE_CHECK(dynamic->AEGP_GetNewStreamRefByIndex(h.id,group.ref,i,&stream.ref));
        AEGP_MemHandle handle=nullptr;
        SAE_CHECK(h.streams->AEGP_GetStreamName(h.id,stream.ref,false,&handle));
        return takeText(h.basic,handle);
    };
    auto name=nameOf(index);
    A_long count=0;
    SAE_CHECK(dynamic->AEGP_GetNumStreamsInGroup(group.ref,&count));
    for (A_long i=0;i<count;++i) {
        if (i!=index && nameOf(i)==name)
            throw std::runtime_error(tr("请给同名蒙版改名","Give the masks unique names"));
    }
    std::wstring expr=L"parent.mask(\"";
    for (auto c:name) {
        if (c==L'"' || c==L'\\') expr+=L'\\';
        expr+=c;
    }
    return expr+L"\").maskPath;";
}

// PF_CheckoutPath can read only the effect layer's own masks. A non-clipping
// child mask follows the parent's selected outline, including animated handles.
void linkMask(Instance& master,Instance& child,Param p,bool active) {
    auto& h=child.host;
    LayerMask original(h,master.layer,active?AEGP_MaskIDVal(master.value(p,0)):0);
    LayerMask copy(h,child.layer,AEGP_MaskIDVal(child.value(p,0)));
    if (!original.ref) {
        if (copy.ref) {
            child.stream(p).set({});
            SAE_CHECK(copy.api->AEGP_DeleteMaskFromLayer(copy.ref));
        }
        return;
    }
    auto expr=maskExpression(master,original.index);
    if (!copy.ref) {
        SAE_CHECK(copy.api->AEGP_CreateNewMask(child.layer,&copy.ref,nullptr));
        SAE_CHECK(copy.api->AEGP_SetMaskMode(copy.ref,PF_MaskMode_NONE));
        AEGP_StreamVal2 value{};
        SAE_CHECK(copy.api->AEGP_GetMaskID(copy.ref,&value.mask_id));
        child.stream(p).set(value);
    }
    Stream path(h,copy.ref);
    SAE_CHECK(h.streams->AEGP_SetExpression(h.id,path.ref,unicode(expr)));
    SAE_CHECK(h.streams->AEGP_SetExpressionState(h.id,path.ref,true));
}

std::set<Param> driverStreams(const Binding& b) {
    std::set<Param> active;
    visitDriverGroups(b,[&](const DriverLayout& layout,int slot,const auto&) {
        for (int p=layout.group(slot)+1;p<layout.end(slot);++p) active.insert(Param(p));
    });
    for (auto& d:b.ikDrivers) active.insert(ikPosParam(d.slot));
    for (auto& d:b.boneDrivers) active.insert({bonePosParam(d.slot),boneXParam(d.slot),boneYParam(d.slot)});
    for (auto& d:b.textureReplaces) if (size_t(d.slot)<textureReplaceSlots) {
        active.insert({textureLayerParam(d.slot),textureModeParam(d.slot)});
        for (auto p:textureTransforms(d.slot)) active.insert(p);
    }
    return active;
}
bool compactView(const Binding& b) {
    auto active=driverStreams(b);
    return std::all_of(active.begin(),active.end(),[](Param p){return viewIndex(p)!=0;});
}
bool usesKeyStream(size_t i,const std::set<Param>& active) {
    auto& ids=keyChannels[i];
    return std::any_of(ids.begin(),ids.end(),[&](Param p){return active.count(p)!=0;});
}
void linkMasterKeys(Instance& master,const std::set<Param>& active) {
    std::string channels;
    for (size_t i=0;i<std::size(keyStreams);++i) {
        if (i && !usesKeyStream(i,active)) {
            clearExpressionImpl(master,keyStreams[i]);
            continue;
        }
        std::string ids;
        for (auto p:keyChannels[i]) {
            if (!p) break;
            bool enabled=!i || active.count(p);
            if (!ids.empty()) ids+=",";
            ids+=enabled?std::to_string(p):"0";
            if (enabled) {
                if (!channels.empty()) channels+=",";
                channels+=std::to_string(p);
            }
        }
        expression(master,keyStreams[i],nextKeys(ids));
    }
    expression(master,LinkFirstKey,firstKey(channels));
}
void linkControls(Instance& master,Instance& child,const Binding& b,const Binding* previous=nullptr) {
    auto active=driverStreams(b);
    auto before=previous?driverStreams(*previous):std::set<Param>{};
    auto forward=[&](Param p){expression(child,p,parentEffect+"fx("+std::to_string(p)+").value;");};
    if (previous) {
        for (auto p:active) if (before.count(p)) {
            if (isTextureLayer(p)) linkTextureLayer(master,child,p,true);
            else if (isTextureControl(p)) linkTextureMode(master,child,p,true);
            else if (isTextureTransform(p)) {
                // Projects saved before placement controls have no parent links yet.
                A_Boolean linked=false;
                SAE_CHECK(child.host.streams->AEGP_GetExpressionState(child.host.id,child.stream(p).ref,&linked));
                if (!linked) forward(p);
            }
        }
        if (before==active) return;
        for (auto p:before) if (!active.count(p)) {
            if (parameters[p-1].kind==Kind::mask) linkMask(master,child,p,false);
            else if (isTextureLayer(p)) linkTextureLayer(master,child,p,false);
            else if (isTextureControl(p)) linkTextureMode(master,child,p,false);
            else clearExpressionImpl(child,p);
        }
    }
    for (auto p:active) if (!before.count(p)) {
        if (parameters[p-1].kind==Kind::mask) linkMask(master,child,p,true);
        else if (isTextureLayer(p)) linkTextureLayer(master,child,p,true);
        else if (isTextureControl(p)) linkTextureMode(master,child,p,true);
        else forward(p);
    }
    for (size_t i=1;i<std::size(keyStreams);++i) {
        bool used=usesKeyStream(i,active);
        if (used==usesKeyStream(i,before)) continue;
        if (used) forward(keyStreams[i]);
        else clearExpressionImpl(child,keyStreams[i]);
    }
    if (previous) return;
    forward(LinkFirstKey);
    forward(LinkKeys);
    expression(child,LinkSummary,parentEffect+"var v=fx("+std::to_string(LinkSummary)+").value;"
        "if(thisLayer.startTime!=parent.startTime)v[0]|="+std::to_string(linkOriginChanged)+";v;");
    for (auto& group:linkGroups) forward(group.output);
    for (auto p:{LinkSwitches,WorldCenter,WorldX,WorldY}) forward(p);
}

void linkMaster(Instance& master,const Binding& b) {
    expression(master,LinkSummary,linkSummary());
    linkMasterKeys(master,driverStreams(b));
    for (auto& group:linkGroups) {
        std::string expr="var fx=thisProperty.propertyGroup(1);[";
        for (auto p:group.values) expr+=p?"fx("+std::to_string(p)+").value,":"0,";
        expr.back()=']';
        expression(master,group.output,expr+";");
    }
    std::string flags="var fx=thisProperty.propertyGroup(1);[";
    for (auto p:linkSwitches) {
        auto field=linkFields[p];
        if (p!=linkSwitches[0]) flags+=field.shift?"+":",";
        flags+="(fx("+std::to_string(p)+").value-"+std::to_string(int(parameters[p-1].lo))+")*"+
               std::to_string(1u<<field.shift);
    }
    expression(master,LinkSwitches,flags+"];");
}

std::unique_ptr<Instance> createView(Instance& master,const Comp& comp,const Binding& b,size_t output) {
    auto& h=master.host;
    auto name=wide(b.parts.at(output-1).layerName(b.file));
    AEGP_ItemH source=nullptr;
    SAE_CHECK(h.layers->AEGP_GetLayerSourceItem(master.layer,&source));
    auto view=Instance::create(comp,name,source,compactView(b));
    auto layer=view->layer;
    bool threeD=(h.flags(master.layer)&AEGP_LayerFlag_LAYER_IS_3D)!=0;
    if (threeD) SAE_CHECK(h.layers->AEGP_SetLayerFlag(layer,AEGP_LayerFlag_LAYER_IS_3D,true));
    SAE_CHECK(h.layers->AEGP_SetLayerParent(layer,master.layer));
    neutral(h,layer,threeD);
    auto center=vector(master.width*.5,master.height*.5);
    Stream(h,layer,AEGP_LayerStream_ANCHORPOINT).set(center);
    Stream(h,layer,AEGP_LayerStream_POSITION).set(center);
    A_Time start{},duration{},offset{};
    A_Ratio stretch{};
    SAE_CHECK(h.layers->AEGP_GetLayerOffset(master.layer,&offset));
    SAE_CHECK(h.layers->AEGP_GetLayerStretch(master.layer,&stretch));
    SAE_CHECK(h.layers->AEGP_GetLayerInPoint(master.layer,AEGP_LTimeMode_CompTime,&start));
    SAE_CHECK(h.layers->AEGP_GetLayerDuration(master.layer,AEGP_LTimeMode_CompTime,&duration));
    SAE_CHECK(h.layers->AEGP_SetLayerOffset(layer,&offset));
    SAE_CHECK(h.layers->AEGP_SetLayerStretch(layer,&stretch));
    SAE_CHECK(h.layers->AEGP_SetLayerInPointAndDuration(layer,AEGP_LTimeMode_CompTime,&start,&duration));
    linkControls(master,*view,b);
    return view;
}
void remove(const Session& h,std::unique_ptr<Instance>& view) {
    if (!view) return;
    auto layer=view->layer;
    view.reset();
    SAE_CHECK(h.layers->AEGP_DeleteLayer(layer));
}
}

void setExpression(Instance& fx,Param output,const std::string& expr) {
    expression(fx,output,expr);
}
void clearExpression(Instance& fx,Param output) {
    clearExpressionImpl(fx,output);
}
// Resolve the complete AE parenting and expression chain on the host.
// Rendering workers only check out the resulting point properties.
// AE toWorldVec can return reciprocal scales. Take a long displacement
// between points to get the actual basis without losing subpixel precision.
std::string worldAxis(const std::string& layer,int x,int y) {
    return "div(sub("+layer+".toWorld(["+std::to_string(x*1024)+","+std::to_string(y*1024)+
           ",0]),"+layer+".toWorld([0,0,0])),1024)";
}

void bindWorld(Instance& fx) {
    auto& h=fx.host;
    auto bind=[&](Param p,const std::string& op) {
        auto expr="var w="+op+"; [w[0],w[1],w.length>2?w[2]:0];";
        auto s=fx.stream(p).ref;
        A_Boolean enabled=false;
        if (!h.streams->AEGP_GetExpressionState(h.id,s,&enabled) && enabled) {
            AEGP_MemHandle handle=nullptr;
            if (!h.streams->AEGP_GetExpression(h.id,s,&handle) && takeText(h.basic,handle)==wide(expr)) return;
        }
        expression(fx,p,expr);
    };
    bind(WorldCenter,"thisLayer.toWorld([thisLayer.width/2,thisLayer.height/2,0])");
    bind(WorldX,worldAxis("thisLayer",1,0));
    bind(WorldY,worldAxis("thisLayer",0,1));
}

void syncMasks(Instance& fx) {
    auto b=fx.read();
    if (b.owner || b.parts.empty() || b.pathDrivers.empty()) return;
    Undo undo(fx.host,tr("同步分层蒙版","Sync split masks"));
    Comp comp(fx.host,fx.layer);
    bool scoped=std::any_of(b.pathDrivers.begin(),b.pathDrivers.end(),[](auto& d){return d.bakedMask!=0;});
    if (scoped) linkedMaskRanges(fx,b);
    for (auto& part:b.parts) if (auto child=companion(comp,fx,part.layer)) {
        for (auto& d:b.pathDrivers) linkMask(fx,*child,pathMaskParam(d.slot),true);
        if (scoped) {
            auto childData=child->read();
            if (childData.pathDrivers!=b.pathDrivers) {
                childData.pathDrivers=b.pathDrivers;
                child->write(childData);
            }
        }
    }
}
static void copyCompositing(Instance& from,Instance& to) {
    auto& h=from.host;
    Suite<AEGP_DynamicStreamSuite4> dynamic(h.basic,kAEGPDynamicStreamSuite,kAEGPDynamicStreamSuiteVersion4);
    Stream original(h),replacement(h);
    SAE_CHECK(dynamic->AEGP_GetNewParentStreamRef(h.id,from.stream(Data).ref,&original.ref));
    SAE_CHECK(dynamic->AEGP_GetNewParentStreamRef(h.id,to.stream(Data).ref,&replacement.ref));
    AEGP_MemHandle handle=nullptr;
    SAE_CHECK(h.streams->AEGP_GetStreamName(h.id,original.ref,false,&handle));
    auto name=takeText(h.basic,handle);
    if (name!=L"SpineAE") SAE_CHECK(dynamic->AEGP_SetStreamName(replacement.ref,unicode(name)));
    Stream source(h),target(h);
    constexpr auto group="ADBE Effect Built In Params";
    SAE_CHECK(dynamic->AEGP_GetNewStreamRefByMatchname(h.id,original.ref,group,&source.ref));
    SAE_CHECK(dynamic->AEGP_GetNewStreamRefByMatchname(h.id,replacement.ref,group,&target.ref));
    for (auto id:{"ADBE Effect Mask Opacity","ADBE Force CPU GPU"}) {
        Stream before(h),after(h);
        SAE_CHECK(dynamic->AEGP_GetNewStreamRefByMatchname(h.id,source.ref,id,&before.ref));
        A_Boolean modified=false;
        SAE_CHECK(dynamic->AEGP_GetStreamIsModified(before.ref,&modified));
        if (!modified) continue;
        SAE_CHECK(dynamic->AEGP_GetNewStreamRefByMatchname(h.id,target.ref,id,&after.ref));
        before.copyScalarTo(after);
    }
}

// Switch renderers only when a binding crosses the compact stream capacity.
// Keep the AE layer, its edits and the user's effect stack in place.
void Instance::updateView(Instance& master,const Binding& b) {
    auto previous=read();
    bool compact=compactView(b);
    if (view==compact) {
        linkControls(master,*this,b,&previous);
        write(b);
        return;
    }
    auto& h=host;
    int index=0;
    auto found=h.findEffect(layer,&index);
    if (!found) throw std::runtime_error(tr("找不到分层","Missing split layer"));
    h.effects->AEGP_DisposeEffect(found);
    AEGP_EffectFlags flags{};
    SAE_CHECK(h.effects->AEGP_GetEffectFlags(effect,&flags));
    AEGP_EffectRefH replacement=nullptr;
    SAE_CHECK(h.effects->AEGP_ApplyEffect(h.id,layer,h.installed(compact),&replacement));
    Instance next(h,layer,replacement,compact);
    try {
        linkControls(master,next,b);
        next.write(b);
        SAE_CHECK(h.effects->AEGP_SetEffectFlags(replacement,AEGP_EffectFlags_ACTIVE,flags));
        A_u_long masks=0;
        SAE_CHECK(h.effects->AEGP_NumEffectMask(effect,&masks));
        for (A_u_long i=0;i<masks;++i) {
            AEGP_MaskIDVal mask=0;
            SAE_CHECK(h.effects->AEGP_GetEffectMaskID(effect,i,&mask));
            SAE_CHECK(h.effects->AEGP_AddEffectMask(replacement,mask,nullptr));
        }
        copyCompositing(*this,next);
        for (auto& d:previous.pathDrivers) linkMask(master,*this,pathMaskParam(d.slot),false);
        for (auto& s:next.channels) s.reset();
        for (auto& s:channels) s.reset();
        // AE effect refs are positional. Insert after the original so its
        // index remains valid when deleting it, including on nonempty stacks.
        SAE_CHECK(h.effects->AEGP_ReorderEffect(replacement,index+1));
        SAE_CHECK(h.effects->AEGP_DeleteLayerEffect(effect));
    } catch (...) {
        h.effects->AEGP_DeleteLayerEffect(replacement);
        throw;
    }
    view=compact;
}

void syncViews(Instance& fx,const Binding& b) {
    if (b.parts.empty()) return;
    auto active=driverStreams(b);
    if (active!=driverStreams(fx.read())) linkMasterKeys(fx,active);
    Comp comp(fx.host,fx.layer);
    AEGP_ItemH source=nullptr;
    SAE_CHECK(fx.host.layers->AEGP_GetLayerSourceItem(fx.layer,&source));
    for (size_t i=0;i<b.parts.size();++i) {
        if (auto view=companion(comp,fx,b.parts[i].layer)) {
            if (source) replaceSource(*view,source);
            view->updateView(fx,linked(fx,b,i+1));
        }
    }
}
static void clearMasterLinks(Instance& fx) {
    for (auto p:{LinkSummary,LinkSwitches,LinkFirstKey}) clearExpressionImpl(fx,p);
    for (auto p:keyStreams) clearExpressionImpl(fx,p);
    for (auto& group:linkGroups) clearExpressionImpl(fx,group.output);
}
void removeViews(Instance& fx,const Binding& b) {
    if (!b.parts.empty()) clearMasterLinks(fx);
    Comp comp(fx.host,fx.layer);
    for (auto& part:b.parts)
        if (auto view=companion(comp,fx,part.layer)) remove(fx.host,view);
}

void split(Instance& fx,Parts parts) {
    auto& h=fx.host;
    Comp comp(h,fx.layer);
    auto b=fx.read();
    if (b.owner || b.file.empty()) throw std::runtime_error(tr("请选择 Spine 主图层","Select the main Spine layer"));
    validateParts(parts);
    if (!parts.empty()) {
        auto source=sourceFor(h,b);
        std::map<std::string,size_t> rank;
        for (auto& slot:source->rig().slots) rank.emplace(slot.name,rank.size());
        for (auto& part:parts) for (auto& slot:part.slots)
            if (!rank.count(slot)) throw std::runtime_error(tr("找不到分层插槽 ","Split slot not found  ")+slot);
        auto end=std::find_if(parts.begin(),parts.end(),[](auto& p){return p.fixed;});
        std::sort(parts.begin(),end,[&](auto& a,auto& b){return rank.at(a.slots[0])<rank.at(b.slots[0]);});
    }
    // Never operate on an unrelated layer, even if a saved ID went stale.
    std::map<int,size_t> old;
    auto unlocked=[&](AEGP_LayerH layer) {
        if (h.flags(layer)&AEGP_LayerFlag_LOCKED) throw std::runtime_error(tr("请先解锁要修改的 Spine 图层","Unlock Spine layers first"));
    };
    unlocked(fx.layer);
    for (size_t i=0;i<b.parts.size();++i) {
        auto& p=b.parts[i];
        old.emplace(p.layer,i);
        if (auto view=companion(comp,fx,p.layer)) unlocked(view->layer);
    }
    std::set<int> keep;
    for (auto& p:parts) if (p.layer) {
        if (!old.count(p.layer)) throw std::runtime_error(tr("分层已变化，请重新选择","Splits changed. Select again."));
        keep.insert(p.layer);
    }
    Undo undo(h,parts.empty()?tr("合并 Spine 图层","Merge Spine Layers"):tr("应用 Spine 分层","Apply Spine Splits"));
    if (b.parts.empty() && !parts.empty()) linkMaster(fx,b);
    if (!b.parts.empty() && parts.empty()) clearMasterLinks(fx);
    auto previous=std::move(b.parts);
    b.parts=std::move(parts);
    b.splitMaster=b.parts.empty()?0:h.layerId(fx.layer);
    std::vector<std::unique_ptr<Instance>> views;
    auto below=fx.layer;
    auto index=[&](AEGP_LayerH layer) {
        A_long i=0;
        SAE_CHECK(h.layers->AEGP_GetLayerIndex(layer,&i));
        return i;
    };
    for (size_t i=0;i<b.parts.size();++i) {
        auto& p=b.parts[i];
        auto view=companion(comp,fx,p.layer);
        bool fresh=!view;
        if (fresh) {
            view=createView(fx,comp,b,i+1);
            p.layer=h.layerId(view->layer);
        } else {
            const auto& prior=previous.at(old.at(p.layer));
            bool rename=prior.name!=p.name;
            if (!rename && p.name.empty() && prior.slots!=p.slots) {
                // Follow the edited slot only while the AE layer still has its automatic name.
                AEGP_MemHandle name=nullptr;
                SAE_CHECK(h.layers->AEGP_GetLayerName(h.id,view->layer,&name,nullptr));
                rename=takeText(h.basic,name)==wide(prior.layerName(b.file));
            }
            if (rename) SAE_CHECK(h.layers->AEGP_SetLayerName(view->layer,unicode(wide(p.layerName(b.file)))));
        }
        // Insert just above the previous band, without packing existing layers
        // together. AE effects placed between bands keep their stack positions.
        auto here=index(view->layer),under=index(below);
        if (fresh || (!p.fixed && here>under)) {
            auto dest=under-(here<under?1:0);
            if (here!=dest) SAE_CHECK(h.layers->AEGP_ReorderLayer(view->layer,dest));
        }
        below=view->layer;
        views.push_back(std::move(view));
    }
    for (size_t i=0;i<views.size();++i) views[i]->write(linked(fx,b,i+1));
    fx.write(b);
    for (auto& [id,part]:old) if (!keep.count(id))
        if (auto view=companion(comp,fx,id)) remove(h,view);
    comp.select(fx.layer);
}

void selectSplitLayer(Instance& fx,const std::string& slotName) {
    auto b=fx.read();
    int i=partIndex(b.parts,slotName);
    if (i<0) throw std::runtime_error(tr("该插槽未分层","Slot is not split"));
    Comp comp(fx.host,fx.layer);
    auto layer=comp.find(b.parts[i].layer);
    if (!layer) throw std::runtime_error(tr("分层图层已删除","Split layer was deleted"));
    comp.select(layer);
}

unsigned viewFlags(Instance& fx) {
    if (fx.compact()) return 0;
    unsigned flags=0;
    for (auto item:guideParams) if (fx.value(item.param,0)) flags|=item.flag;
    return flags;
}
void toggleGuide(Instance& fx) {
    if (fx.compact()) return;
    Undo undo(fx.host,tr("切换 Spine 参考线","Toggle Spine Guides"));
    bool show=!viewFlags(fx);
    for (auto item:guideParams) fx.number(item.param,show);
    if (show) Comp(fx.host,fx.layer).selectEffect(fx.layer);
}
void selectMaster(Instance& fx) {
    auto& h=fx.host;
    auto b=fx.read();
    Comp comp(h,fx.layer);
    auto isMaster=[&](AEGP_LayerH layer) {
        if (!layer) return false;
        auto candidate=Instance::find(h,layer);
        return candidate && !candidate->read().owner;
    };
    AEGP_LayerH target=nullptr;
    if (!b.owner) target=fx.layer;
    else if (auto parent=h.parent(fx.layer); isMaster(parent)) target=parent;
    else if (auto owner=comp.find(b.owner); isMaster(owner)) target=owner;
    if (!target) throw std::runtime_error(tr("找不到 Spine 主图层","Main Spine layer not found"));
    comp.select(target);
}
}
