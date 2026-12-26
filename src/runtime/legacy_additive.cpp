#include "legacy.h"

namespace {
// Retain each version's interpolation, attachment selection and constraint logic.
void apply(spTimeline* t,spSkeleton* s,float time,float alpha,bool setup,bool out) {
#if SAE_VERSION == 35
    spTimeline_apply(t,s,time,time,nullptr,nullptr,alpha,setup,out);
#else
    spTimeline_apply(t,s,time,time,nullptr,nullptr,alpha,
                     setup?SP_MIX_POSE_SETUP:SP_MIX_POSE_CURRENT_LAYERED,
                     out?SP_MIX_DIRECTION_OUT:SP_MIX_DIRECTION_IN);
#endif
}

float addScale(float base,float setup,float key,float weight,bool out) {
    // Match MixBlend_Add: fades follow the outgoing base sign or the incoming key sign.
    if (weight==1) return base+key-setup;
    if (out) return base+(std::copysign(key,base)-setup)*weight;
    return std::copysign(base,key)+(key-std::copysign(setup,key))*weight;
}

void addBone(spTimeline* t,spSkeleton* s,float time,float weight,bool out) {
    auto* curve=reinterpret_cast<spBaseTimeline*>(t);
    if (time<curve->frames[0]) return;
    auto& b=*s->bones[curve->boneIndex];
    auto& setup=*b.data;
    float x=b.x,y=b.y,r=b.rotation,sx=b.scaleX,sy=b.scaleY,hx=b.shearX,hy=b.shearY;
    apply(t,s,time,1,true,out);
    switch (t->type) {
    case SP_TIMELINE_ROTATE: b.rotation=r+(b.rotation-setup.rotation)*weight; break;
    case SP_TIMELINE_TRANSLATE:
        b.x=x+(b.x-setup.x)*weight; b.y=y+(b.y-setup.y)*weight;
        break;
    case SP_TIMELINE_SHEAR:
        b.shearX=hx+(b.shearX-setup.shearX)*weight;
        b.shearY=hy+(b.shearY-setup.shearY)*weight;
        break;
    case SP_TIMELINE_SCALE:
        b.scaleX=addScale(sx,setup.scaleX,b.scaleX,weight,out);
        b.scaleY=addScale(sy,setup.scaleY,b.scaleY,weight,out);
        break;
    }
}

void addDeform(spTimeline* t,spSkeleton* s,float time,float weight,std::vector<float>& previous) {
    auto& curve=*reinterpret_cast<spDeformTimeline*>(t);
    if (time<curve.frames[0]) return;
    auto& slot=*s->slots[curve.slotIndex];
    int n=slot.attachmentVerticesCount;
    if (n) previous.assign(slot.attachmentVertices,slot.attachmentVertices+n);
    slot.attachmentVerticesCount=0;
    apply(t,s,time,1,true,false);
    // Inactive or unrelated attachment. The runtime did not write any vertices.
    if (!slot.attachmentVerticesCount) {
        slot.attachmentVerticesCount=n;
        return;
    }
    auto& attachment=*reinterpret_cast<spVertexAttachment*>(slot.attachment);
    for (int i=0;i<slot.attachmentVerticesCount;++i) {
        // Weighted meshes store offsets, unweighted meshes store positions.
        float setup=attachment.bones?0:attachment.vertices[i];
        float base=n==slot.attachmentVerticesCount?previous[i]:setup;
        float& key=slot.attachmentVertices[i];
        key=base+(key-setup)*weight;
    }
}
}

extern "C" void saAdditive(spTrackEntry* entry,spSkeleton* s,float time,float weight,int out) {
    if (weight<=0) return;
    auto& runtime=*static_cast<adapter::Runtime*>(entry->userData);
    for (int i=0;i<entry->animation->timelinesCount;++i) {
        auto* t=entry->animation->timelines[i];
        switch (t->type) {
        case SP_TIMELINE_ROTATE: case SP_TIMELINE_TRANSLATE:
        case SP_TIMELINE_SCALE: case SP_TIMELINE_SHEAR:
            addBone(t,s,time,weight,out!=0);
            break;
        case SP_TIMELINE_DEFORM:
            addDeform(t,s,time,weight,runtime.previousDeform);
            break;
        case SP_TIMELINE_EVENT: break; // Scheduled by the shared timeline.
        case SP_TIMELINE_ATTACHMENT: case SP_TIMELINE_DRAWORDER:
            if (!out) apply(t,s,time,weight,false,false);
            break;
        default: apply(t,s,time,weight,false,out!=0);
        }
    }
}
