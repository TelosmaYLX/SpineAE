#include "private.h"
#include <spine/Group.h>
#include <spine/GroupData.h>

namespace adapter {
using namespace spine;

int blendMode(BlendMode mode) {
    static constexpr int modes[]={
        SA_NORMAL,SA_ADDITIVE,SA_MULTIPLY,SA_MULTIPLY2,SA_SCREEN,SA_DARKEN,SA_LIGHTEN,SA_SUBTRACT,
        SA_EXCLUSION,SA_LINEAR_BURN,SA_DARKER_COLOR,SA_COLOR_BURN,SA_LIGHTER_COLOR,SA_COLOR_DODGE,
        SA_OVERLAY,SA_SOFT_LIGHT,SA_HARD_LIGHT,SA_VIVID_LIGHT,SA_LINEAR_LIGHT,SA_PIN_LIGHT,
        SA_HARD_MIX,SA_DIFFERENCE,SA_DIVIDE,SA_HUE,SA_SATURATION,SA_COLOR,SA_LUMINOSITY,SA_HIDDEN
    };
    static_assert(sizeof(modes)/sizeof(*modes)==BlendMode_Hidden+1);
    return unsigned(mode)<=BlendMode_Hidden?modes[mode]:SA_NORMAL;
}

static void setBlend(SaGroup& layer,BlendPose& pose) {
    auto mode=pose.getBlendMode();
    bool fallback=BlendMode_isSpecial(mode) && !layer.parent;
    if (fallback) mode=pose.getBlendFallback();
    layer.blend=blendMode(mode);
    layer.amount=fallback?1.f:std::round(std::clamp(pose.getBlendAmount(),0.f,1.f)*255)/255;
    if (mode==BlendMode_Additive && !layer.amount) layer.blend=SA_NORMAL;
    if (layer.blend==SA_NORMAL || layer.blend==SA_HIDDEN) return;
    if (BlendMode_isSpecial(mode)) {
        if (pose.getBlendSpill()) layer.blend|=SA_SPILL;
    } else layer.blend|=SA_KEEP_ALPHA;
}

// Fold uncombined tint into the next layer. Black and white are the two endpoints
// of the tint transform, so composing both keeps tint-black correct.
static void tint(SaGroup& layer,GroupPose& pose) {
    auto& c=pose.getColor();
    SaColor dark{};
    if (pose.hasDarkColor()) {
        auto& d=pose.getDarkColor();
        dark={d.r,d.g,d.b,1};
    }
    for (auto* endpoint:{&layer.light,&layer.dark}) {
        endpoint->r=dark.r+(c.r-dark.r)*endpoint->r;
        endpoint->g=dark.g+(c.g-dark.g)*endpoint->g;
        endpoint->b=dark.b+(c.b-dark.b)*endpoint->b;
    }
    layer.light.a*=c.a;
}

// A neutral group with no special child is transparent to the draw order.
// Isolating it would make simple modes blend against empty pixels.
void Drawing::prepareGroups(Skeleton& skeleton) {
    active.clear();
    auto& all=skeleton.getGroups();
    backdrop.assign(all.size(),false);
    if (!all.size()) return;
    auto& slots=skeleton.getSlots();
    for (size_t i=0;i<slots.size();++i) {
        auto& slot=*slots[i];
        auto& pose=slot.getAppliedPose();
        auto* a=pose.getAttachment();
        if (!a) continue;
        auto& path=a->hasGroups()?a->getGroups():slot.getData().getGroups();
        int parent=-1;
        for (size_t j=0;j<path.size();++j) {
            if (!path[j]->getCombine()) continue;
            int index=path[j]->getIndex();
            if (parent>=0 && BlendMode_isSpecial(all[index]->getAppliedPose().getBlendMode()))
                backdrop[parent]=true;
            parent=index;
        }
        if (parent>=0 && BlendMode_isSpecial(pose.getBlendMode())) backdrop[parent]=true;
    }
}

SaGroup Drawing::layer(Skeleton& skeleton,Slot& slot,Attachment& attachment,SaColor light,SaColor dark) {
    auto& path=attachment.hasGroups()?attachment.getGroups():slot.getData().getGroups();
    auto pose=[&](size_t i)->GroupPose& {
        return skeleton.getGroups()[path[i]->getIndex()]->getAppliedPose();
    };
    size_t common=0;
    while (common<active.size() && common<path.size() && active[common].data==path[common]) ++common;
    active.resize(common);
    unsigned parent=0;
    auto paint=[&](SaColor white,SaColor black,BlendPose& source,size_t begin,size_t end) {
        SaGroup item{white,black,parent,parent?groups[parent-1].depth+1:1};
        setBlend(item,source);
        while (end>begin) tint(item,pose(--end));
        return item;
    };
    size_t fold=0;
    for (size_t i=0;i<path.size();++i) {
        if (i<common) parent=active[i].group;
        else {
            if (path[i]->getCombine()) {
                auto item=paint({1,1,1,1},{},pose(i),fold,i+1);
                if (item.blend==SA_HIDDEN) return item;
                auto c=item.light,d=item.dark;
                if (item.blend!=SA_NORMAL || backdrop[path[i]->getIndex()] ||
                    c.r!=1 || c.g!=1 || c.b!=1 || c.a!=1 || d.r || d.g || d.b) {
                    groups.push_back(item);
                    parent=unsigned(groups.size());
                }
            }
            active.push_back({path[i],parent});
        }
        if (path[i]->getCombine()) fold=i+1;
    }
    auto item=paint(light,dark,slot.getAppliedPose(),fold,path.size());
    if ((item.blend&SA_MODE_MASK)>=SA_DARKER_COLOR && item.blend!=SA_HIDDEN) {
        // Blend a self-overlapping mesh once, after rasterizing all its triangles.
        groups.push_back({{1,1,1,1},{},parent,item.depth,item.blend,item.amount});
        item.parent=unsigned(groups.size());
        item.blend=SA_NORMAL;
    }
    return item;
}
}
