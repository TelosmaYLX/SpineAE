#include "sae/language.h"
#include "legacy.h"

namespace adapter {
template<class T> static SaColor tint(T* value) {
#if SAE_VERSION == 36
    const auto& c=value->color;
#else
    const auto& c=*value;
#endif
    return {c.r,c.g,c.b,c.a};
}

void Runtime::compute(spVertexAttachment* a,spSlot* slot) {
    if (a->worldVerticesLength<0 || a->worldVerticesLength%2) throw std::runtime_error(sae::tr("附件顶点数据无效","Invalid attachment vertices"));
    xy.resize(a->worldVerticesLength);
#if SAE_VERSION == 36
    spVertexAttachment_computeWorldVertices(a,slot,0,int(xy.size()),xy.data(),0,2);
#else
    spVertexAttachment_computeWorldVertices(a,slot,xy.data());
#endif
}

static bool drawable(spAttachment* a) {
    return a && (a->type==SP_ATTACHMENT_REGION || a->type==SP_ATTACHMENT_MESH);
}

static spAttachment* previewAttachment(spSkeleton* skeleton,spSlotData* slot) {
    if (slot->attachmentName) {
        if (auto* a=spSkeleton_getAttachmentForSlotIndex(skeleton,slot->index,slot->attachmentName);drawable(a)) return a;
    }
    for (auto* skin:{skeleton->skin,skeleton->data->defaultSkin}) {
        if (!skin) continue;
        for (auto* e=reinterpret_cast<_spSkin*>(skin)->entries;e;e=e->next) {
            if (e->slotIndex==slot->index && drawable(e->attachment)) return e->attachment;
        }
    }
    return nullptr;
}

void Runtime::append(spSlot* slot,spAttachment* a,int position,bool meshGuides,bool preview,const SaSample& sample) {
    auto t=placementFor(sample,slot->data->index);
    bool uncropped=t && t->mode!=SA_TRIMMED;
    unsigned short quad[]={0,1,2,2,3,0};
    unsigned short* triangles=quad;
    int count=6;
    float* uv;
    float uncroppedUV[8]{};
    SaColor color;
    spAtlasRegion* region;
    bool isRegion=false;
    if (a->type==SP_ATTACHMENT_REGION) {
        isRegion=true;
        auto* r=reinterpret_cast<spRegionAttachment*>(a);
        xy.resize(8);
        region=static_cast<spAtlasRegion*>(r->rendererObject);
        if (uncropped && region && region->index>=0) {
            auto* b=slot->bone;
            computeUncroppedQuad(r->x,r->y,r->scaleX,r->scaleY,r->rotation,r->width,r->height,
                                 b->worldX,b->worldY,b->a,b->b,b->c,b->d,xy.data(),uncroppedUV,SAE_VERSION==35);
            uv=uncroppedUV;
        } else {
#if SAE_VERSION == 36
            spRegionAttachment_computeWorldVertices(r,slot->bone,xy.data(),0,2);
#else
            spRegionAttachment_computeWorldVertices(r,slot->bone,xy.data());
#endif
            uv=r->uvs;
        }
        color=tint(r);
    } else if (a->type==SP_ATTACHMENT_MESH) {
        auto* m=reinterpret_cast<spMeshAttachment*>(a);
        compute(&m->super,slot);
        uv=m->uvs;
        triangles=m->triangles;
        count=m->trianglesCount;
        color=tint(m);
        region=static_cast<spAtlasRegion*>(m->rendererObject);
    } else return;
    if (!region || region->index<0 || (!preview && !color.a) || count<=0) return;
    if (!uv || count%3) throw std::runtime_error(sae::tr("附件顶点数据无效","Invalid attachment vertices"));
    auto c=tint(slot);
    SaColor light{c.r*color.r,c.g*color.g,c.b*color.b,c.a*color.a}, dark{};
    auto* coords=xy.data();
    int length=int(xy.size());
    auto& reg=regions.at(region->index);
    SaUvMap uvMap=isRegion && uncropped?reg.identity():reg.map;
    ReplacementMesh mesh;
    if (t) {
        if (mesh.build(*t,uvMap,coords,uv,length,triangles,count)) {
            if (mesh.indices.empty()) return;
            coords=mesh.xy.data();
            uv=mesh.uv.data();
            triangles=mesh.indices.data();
            count=int(mesh.indices.size());
            length=int(mesh.xy.size());
            meshGuides=false;
        }
    }
#if SAE_VERSION == 36
    if (auto* d=slot->darkColor) dark={d->r,d->g,d->b,1};
    if (spSkeletonClipping_isClipping(clip)) {
        spSkeletonClipping_clipTriangles(clip,coords,length,triangles,count,uv,2);
        coords=clip->clippedVertices->items;
        length=clip->clippedVertices->size;
        uv=clip->clippedUVs->items;
        triangles=clip->clippedTriangles->items;
        count=clip->clippedTriangles->size;
    }
#endif
    if (count) {
        addDraw(coords,length,uv,triangles,count,region->index,slot->data->index,
                position,int(slot->data->blendMode),light,dark,uvMap);
    }
    if (count && meshGuides && a->type==SP_ATTACHMENT_MESH) {
        auto* mesh=reinterpret_cast<spMeshAttachment*>(a);
        // 3.5/3.6 declare int* but SkeletonBinary stores a packed short array.
        if (binary) addMeshEdges(reinterpret_cast<const unsigned short*>(mesh->edges),mesh->edgesCount,length);
        else addMeshEdges(mesh->edges,mesh->edgesCount,length);
    }
}

void Runtime::emit(const SaSample& sample,SaFrame& frame) {
    auto mode=SaSampleMode(sample.draw);
    reset();
    bool bake=mode==SA_OUTLINES;
    bool guides=mode==SA_GUIDES || mode==SA_MESH_GUIDES;
    bool geometry=mode==SA_DRAW || mode==SA_MESH_GUIDES;
    for (int i=0;i<skeleton->bonesCount;++i) {
        auto* b=skeleton->bones[i];
        bones.push_back({b->worldX,b->worldY,b->a,b->b,b->c,b->d,1});
    }
#if SAE_VERSION == 36
    for (auto& [index,name]:refs) {
        auto* a=spSkeleton_getAttachmentForSlotIndex(skeleton,index,name);
        if (!a || a->type!=SP_ATTACHMENT_POINT) { points.push_back({}); continue; }
        auto* p=reinterpret_cast<spPointAttachment*>(a);
        auto* b=skeleton->slots[index]->bone;
        float angle=p->rotation*0.0174532925199433f,x=std::cos(angle),y=std::sin(angle);
        SaMatrix m{0,0,b->a*x+b->b*y,-b->a*y+b->b*x,b->c*x+b->d*y,-b->c*y+b->d*x,1};
        spPointAttachment_computeWorldPosition(p,b,&m.x,&m.y);
        points.push_back(m);
    }
    spSkeletonClipping_clipEnd2(clip);
#endif
    if (guides) for (int i=0;i<skeleton->pathConstraintsCount;++i) {
        auto* path=skeleton->pathConstraints[i];
        if (path->saeCount) maskGuide(path->target->data->index,path->world,path->saeCount);
    }
    order.resize(skeleton->slotsCount);
    for (int i=0;i<skeleton->slotsCount;++i) {
        auto* slot=skeleton->drawOrder[i];
        int slotIndex=slot->data->index;
        order[slotIndex]=i;
        if (mode==SA_POSE) continue;
        bool hide=size_t(slotIndex)<hidden.size() && hidden[size_t(slotIndex)];
        bool preview=mode==SA_MESH_GUIDES && sample.preview_slot==slotIndex+1;
        auto* a=slot->attachment;
        if (preview && !a) a=previewAttachment(skeleton,slot->data);
        if (hide && !(preview && drawable(a))) a=nullptr;
#if SAE_VERSION == 36
        if (a && a->type==SP_ATTACHMENT_CLIPPING) {
            auto* mask=reinterpret_cast<spClippingAttachment*>(a);
            if (guides || bake) {
                compute(&mask->super,slot);
                contour(xy.data(),xy.size(),slotIndex,bake?a->name:nullptr);
            } else spSkeletonClipping_clipStart(clip,slot,mask);
            continue;
        }
#endif
        if (a && (guides || bake) && a->type==SP_ATTACHMENT_PATH && !masked(slotIndex)) {
            auto* path=reinterpret_cast<spPathAttachment*>(a);
            compute(&path->super,slot);
            if (xy.size()>=6 && !(xy.size()%6)) addPath(xy.data(),xy.size()/2,path->closed!=0,path->rgba,slotIndex,bake?a->name:nullptr);
        }
        if (a && geometry && (preview || tint(slot).a>0))
            append(slot,a,i,mode==SA_MESH_GUIDES,preview,sample);
#if SAE_VERSION == 36
        spSkeletonClipping_clipEnd(clip,slot);
#endif
    }
    publish(frame);
}
}
