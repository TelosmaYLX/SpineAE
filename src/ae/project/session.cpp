#include "project/session.h"
#include <cmath>
#include <cstring>

namespace sae::ae::project {
A_Time ticks(double time) {
    // 120000 is exact for 23.976/29.97/59.94 and common integer frame rates.
    A_u_long scale=120000;
    while (std::abs(time)*scale>INT32_MAX && scale>1) scale/=2;
    return {A_long(std::llround(time*scale)),scale};
}
AEGP_ItemH Session::activeCompItem() const {
    AEGP_ItemH item=nullptr;
    AEGP_ItemType type{};
    SAE_CHECK(items->AEGP_GetActiveItem(&item));
    if (item) SAE_CHECK(items->AEGP_GetItemType(item,&type));
    return type==AEGP_ItemType_COMP?item:nullptr;
}
int Session::compId(AEGP_LayerH layer) const {
    AEGP_CompH comp=nullptr;
    AEGP_ItemH item=nullptr;
    A_long key=0;
    SAE_CHECK(layers->AEGP_GetLayerParentComp(layer,&comp));
    SAE_CHECK(comps->AEGP_GetItemFromComp(comp,&item));
    SAE_CHECK(items->AEGP_GetItemID(item,&key));
    return key;
}
AEGP_LayerH Session::resolve(int layer,int compId,bool searchProject) const {
    if (!layer) return nullptr;
    auto item=activeCompItem();
    A_long key=0;
    if (item) SAE_CHECK(items->AEGP_GetItemID(item,&key));
    if (compId && key!=compId) {
        // Never keep a host handle across idle calls. Skip the project walk on clock-only ticks.
        if (!searchProject) return nullptr;
        Suite<AEGP_ProjSuite6> projects(basic,kAEGPProjSuite,kAEGPProjSuiteVersion6);
        AEGP_ProjectH project=nullptr;
        SAE_CHECK(projects->AEGP_GetProjectByIndex(0,&project));
        if (!project) return nullptr;
        SAE_CHECK(items->AEGP_GetFirstProjItem(project,&item));
        while (item) {
            SAE_CHECK(items->AEGP_GetItemID(item,&key));
            if (key==compId) break;
            auto current=item;
            SAE_CHECK(items->AEGP_GetNextProjItem(project,current,&item));
        }
        AEGP_ItemType type{};
        if (!item || items->AEGP_GetItemType(item,&type) || type!=AEGP_ItemType_COMP) return nullptr;
    }
    if (!item) return nullptr;
    AEGP_CompH comp=nullptr;
    SAE_CHECK(comps->AEGP_GetCompFromItem(item,&comp));
    AEGP_LayerH result=nullptr;
    if (layers->AEGP_GetLayerFromLayerID(comp,layer,&result)) return nullptr;
    return result;
}
AEGP_LayerH Session::selected() const {
    AEGP_LayerH layer=nullptr;
    SAE_CHECK(layers->AEGP_GetActiveLayer(&layer));
    return layer;
}
// AE uses row vectors. Express the master's plane in the null parent's 3D basis.
ParentSpace parentSpace(const Session& h,AEGP_LayerH master,AEGP_LayerH parent,A_Time time) {
    A_Matrix4 from{},to{};
    SAE_CHECK(h.layers->AEGP_GetLayerToWorldXform(master,&time,&from));
    if (parent) SAE_CHECK(h.layers->AEGP_GetLayerToWorldXform(parent,&time,&to));
    else to.mat[0][0]=to.mat[1][1]=to.mat[2][2]=1;
    auto row=[](const A_Matrix4& m,int n) { return Vector3{m.mat[n][0],m.mat[n][1],m.mat[n][2]}; };
    auto cross=[](Vector3 a,Vector3 b) {
        return Vector3{a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
    };
    auto dot=[](Vector3 a,Vector3 b) { return a.x*b.x+a.y*b.y+a.z*b.z; };
    auto a=row(to,0),b=row(to,1),c=row(to,2);
    auto x=cross(b,c),y=cross(c,a),z=cross(a,b);
    double det=dot(a,x);
    if (!(std::abs(det)>1e-12)) throw std::runtime_error(tr("空对象父级缩放为零，无法换算坐标","Null parent scale is zero"));
    auto local=[&](Vector3 v) {return Vector3{dot(v,x)/det,dot(v,y)/det,dot(v,z)/det};};
    auto u=local(row(from,0)),v=local(row(from,1));
    auto p=row(from,3),q=row(to,3);
    auto origin=local({p.x-q.x,p.y-q.y,p.z-q.z});
    return {u,v,origin};
}

int Session::layerId(AEGP_LayerH layer) const {
    AEGP_LayerIDVal value=0;
    if (layer) SAE_CHECK(layers->AEGP_GetLayerID(layer,&value));
    return int(value);
}
AEGP_LayerH Session::parent(AEGP_LayerH layer) const {
    AEGP_LayerH result=nullptr;
    SAE_CHECK(layers->AEGP_GetLayerParent(layer,&result));
    return result;
}
AEGP_LayerFlags Session::flags(AEGP_LayerH layer) const {
    AEGP_LayerFlags result{};
    SAE_CHECK(layers->AEGP_GetLayerFlags(layer,&result));
    return result;
}
AEGP_EffectRefH Session::findEffect(AEGP_LayerH layer,int* index,bool* view) const {
    A_long count=0;
    SAE_CHECK(effects->AEGP_GetLayerNumEffects(layer,&count));
    for (int i=0;i<count;++i) {
        AEGP_EffectRefH effect=nullptr;
        SAE_CHECK(effects->AEGP_GetLayerEffectByIndex(id,layer,i,&effect));
        AEGP_InstalledEffectKey key{};
        char name[AEGP_MAX_EFFECT_MATCH_NAME_SIZE]{};
        if (!effects->AEGP_GetInstalledKeyFromLayerEffect(effect,&key) && key &&
            !effects->AEGP_GetEffectMatchName(key,name) && (std::strcmp(name,matchName)==0 || std::strcmp(name,viewMatchName)==0)) {
            if (view) *view=std::strcmp(name,viewMatchName)==0;
            if (index) *index=i;
            return effect;
        }
        effects->AEGP_DisposeEffect(effect);
    }
    return nullptr;
}
AEGP_InstalledEffectKey Session::installed(bool view) const {
    A_long count=0;
    SAE_CHECK(effects->AEGP_GetNumInstalledEffects(&count));
    AEGP_InstalledEffectKey key=AEGP_InstalledEffectKey_NONE;
    for (int i=0;i<count;++i) {
        SAE_CHECK(effects->AEGP_GetNextInstalledEffect(key,&key));
        char name[AEGP_MAX_EFFECT_MATCH_NAME_SIZE]{};
        SAE_CHECK(effects->AEGP_GetEffectMatchName(key,name));
        if (std::strcmp(name,view?viewMatchName:matchName)==0) return key;
    }
    throw std::runtime_error(tr("未加载 SpineAE.aex","SpineAE.aex is not loaded"));
}

Undo::Undo(const Session& h,const char* name) : host(h),title(commandText(name)) {
    SAE_CHECK(h.util->AEGP_StartUndoGroup(title.c_str()));
}
double Instance::timeScale() const {
    A_Ratio stretch{};
    SAE_CHECK(host.layers->AEGP_GetLayerStretch(layer,&stretch));
    return stretch.num>0 && stretch.den>0?double(stretch.den)/stretch.num:0;
}
double Instance::frameDuration() const {
    AEGP_CompH comp=nullptr;
    A_Time frame{};
    SAE_CHECK(host.layers->AEGP_GetLayerParentComp(layer,&comp));
    SAE_CHECK(host.comps->AEGP_GetCompFrameDuration(comp,&frame));
    return seconds(frame)*timeScale();
}

Comp::Comp(const Session& h,AEGP_LayerH layer,bool panelDrop) : host(h) {
    AEGP_ItemH item=nullptr;
    if (layer) {
        SAE_CHECK(h.layers->AEGP_GetLayerParentComp(layer,&comp));
        SAE_CHECK(h.comps->AEGP_GetItemFromComp(comp,&item));
    } else if ((item=h.activeCompItem())) {
        SAE_CHECK(h.comps->AEGP_GetCompFromItem(item,&comp));
    } else if (panelDrop) {
        // A footage viewer can have focus while the composition is still open.
        AEGP_ItemViewP view=nullptr;
        SAE_CHECK(h.comps->AEGP_GetMostRecentlyUsedComp(&comp));
        if (comp) SAE_CHECK(h.comps->AEGP_GetItemFromComp(comp,&item));
        if (item && (h.items->AEGP_GetItemMRUView(item,&view) || !view)) item=nullptr;
    }
    if (!item) throw std::runtime_error(tr("请先打开合成","Open a composition first"));
    SAE_CHECK(h.items->AEGP_GetItemDimensions(item,&width,&height));
    SAE_CHECK(h.items->AEGP_GetItemDuration(item,&duration));
    SAE_CHECK(h.comps->AEGP_GetCompFrameDuration(comp,&frame));
    SAE_CHECK(h.comps->AEGP_GetCompFramerate(comp,&fps));
}
AEGP_LayerH Comp::find(int id) const {
    AEGP_LayerH result=nullptr;
    if (!id || host.layers->AEGP_GetLayerFromLayerID(comp,id,&result)) return nullptr;
    return result;
}
void Comp::selectEffect(AEGP_LayerH layer) const {
    int index=-1;
    if (auto effect=host.findEffect(layer,&index)) {
        host.effects->AEGP_DisposeEffect(effect);
        select({layer},index);
    }
}
void Comp::select(const std::vector<AEGP_LayerH>& layers,int effectIndex) const {
    Suite<AEGP_CollectionSuite2> api(host.basic,kAEGPCollectionSuite,kAEGPCollectionSuiteVersion2);
    AEGP_Collection2H selection=nullptr;
    SAE_CHECK(api->AEGP_NewCollection(host.id,&selection));
    AEGP_CollectionItemV2 item{};
    item.type=AEGP_CollectionItemType_LAYER;
    A_Err err=A_Err_NONE;
    for (auto layer:layers) {
        item.u.layer.layerH=layer;
        err=api->AEGP_CollectionPushBack(selection,&item);
        if (err) break;
    }
    if (!err && effectIndex>=0) {
        item.type=AEGP_CollectionItemType_EFFECT;
        item.u.effect={layers.front(),effectIndex};
        err=api->AEGP_CollectionPushBack(selection,&item);
    }
    if (!err) err=host.comps->AEGP_SetSelection(comp,selection);
    api->AEGP_DisposeCollection(selection);
    check(err,tr("选择图层","Select layer"));
}
AEGP_LayerH Comp::nullObject(const std::wstring& name,AEGP_LayerH parent,bool threeD) const {
    AEGP_LayerH layer=nullptr;
    SAE_CHECK(host.comps->AEGP_CreateNullInComp(unicode(name),comp,&duration,&layer));
    if (threeD) SAE_CHECK(host.layers->AEGP_SetLayerFlag(layer,AEGP_LayerFlag_LAYER_IS_3D,true));
    SAE_CHECK(host.layers->AEGP_SetLayerParent(layer,parent));
    return layer;
}
}
