#include "sae/language.h"
#include "legacy.h"

extern "C" void* saRealloc(void*,size_t);

// The asset module already resolved the pages and image paths.
extern "C" void _spAtlasPage_createTexture(spAtlasPage*,const char*) {}
extern "C" void _spAtlasPage_disposeTexture(spAtlasPage*) {}
extern "C" char* _spUtil_readFile(const char*,int*) { return nullptr; }

extern "C" spAtlasRegion* saMissing(spAtlas* atlas,const char* path) {
    auto* runtime=static_cast<adapter::Runtime*>(atlas->rendererObject);
    auto& name=*runtime->missing.insert(path).first;
    return runtime->insert({name.c_str(),-1,1,1,0,0,1,1,1,1,0,0,0});
}

namespace adapter {
spAtlasRegion* Runtime::insert(const SaRegion& src,int region) {
    auto* r=spAtlasRegion_create();
    r->next=atlas.regions;
    atlas.regions=r;
    r->name=src.name;
    r->index=region;
    r->x=src.x; r->y=src.y;
    r->width=src.width; r->height=src.height;
    r->originalWidth=src.original_width; r->originalHeight=src.original_height;
    r->offsetX=src.offset_x; r->offsetY=src.offset_y;
    r->rotate=src.degrees==90;
    r->u=float(src.x)/src.page_width; r->v=float(src.y)/src.page_height;
    r->u2=(float(src.x)+(r->rotate?src.height:src.width))/src.page_width;
    r->v2=(float(src.y)+(r->rotate?src.width:src.height))/src.page_height;
    return r;
}

void Runtime::load(const SaInput& input) {
    atlas.rendererObject=this;
    for (uint32_t i=0;i<input.region_count;++i) {
        auto r=addRegion(input.regions[i]);
        auto* region=insert(r,r.missing?-1:int(i));
        if (regions.back().halfTurn) {
            std::swap(region->u,region->u2);
            std::swap(region->v,region->v2);
        }
    }
    binary=input.binary!=0;
    if (binary) {
        auto* reader=spSkeletonBinary_create(&atlas);
        data=spSkeletonBinary_readSkeletonData(reader,input.bytes,input.size);
        if (!data) throw std::runtime_error(reader->error?reader->error:sae::tr("二进制骨架无效","Invalid binary skeleton"));
        spSkeletonBinary_dispose(reader);
    } else {
        auto* reader=spSkeletonJson_create(&atlas);
        data=spSkeletonJson_readSkeletonData(reader,reinterpret_cast<const char*>(input.bytes));
        if (!data) throw std::runtime_error(reader->error?reader->error:sae::tr("JSON 骨架无效","Invalid skeleton JSON"));
        spSkeletonJson_dispose(reader);
    }
    if (!data->bonesCount) throw std::runtime_error(sae::tr("缺少根骨骼","Missing root bone"));
    describe();
    skeleton=spSkeleton_create(data);
    state=spAnimationState_create(spAnimationStateData_create(data));
#if SAE_VERSION == 36
    clip=spSkeletonClipping_create();
#endif
}

static auto entries(spSkin* skin) { return reinterpret_cast<_spSkin*>(skin)->entries; }

void Runtime::describe() {
    for (int i=0;i<data->animationsCount;++i) {
        auto* a=data->animations[i];
        items.push_back({SA_ACTION,-1,a->name,a->duration});
        for (int j=0;j<a->timelinesCount;++j) {
            if (a->timelines[j]->type!=SP_TIMELINE_EVENT) continue;
            auto* t=reinterpret_cast<spEventTimeline*>(a->timelines[j]);
            for (int k=0;k<t->framesCount;++k) {
                auto* e=t->events[k];
                items.push_back({SA_EVENT,i,e->data->name,e->time,0,{e->intValue,e->floatValue,e->stringValue}});
            }
        }
    }
    for (int i=0;i<data->bonesCount;++i) {
        auto* b=data->bones[i];
        items.push_back({SA_BONE,b->parent?b->parent->index:-1,b->name,b->length,b->rgba});
    }
    auto constraints=[&](int kind,auto list,int count,auto target) {
        for (int i=0;i<count;++i) {
            auto* c=list[i];
            items.push_back({kind,target(c),c->name,0});
            for (int j=0;j<c->bonesCount;++j) items.push_back({SA_CONSTRAINT_BONE,c->bones[j]->index});
        }
    };
    auto none=[](auto*){return -1;};
    constraints(SA_IK,data->ikConstraints,data->ikConstraintsCount,[](auto* c){return c->target?c->target->index:-1;});
    constraints(SA_TRANSFORM_CONSTRAINT,data->transformConstraints,data->transformConstraintsCount,none);
    constraints(SA_PATH_CONSTRAINT,data->pathConstraints,data->pathConstraintsCount,[](auto* c){return c->target?c->target->index:-1;});
    auto names=[&](int kind,auto list,int count) {
        for (int i=0;i<count;++i) items.push_back({kind,-1,list[i]->name,0});
    };
    names(SA_EVENT_DEFINITION,data->events,data->eventsCount);
    names(SA_SKIN,data->skins,data->skinsCount);
    for (int i=0;i<data->slotsCount;++i) {
        auto* s=data->slots[i];
        items.push_back({SA_SLOT,s->boneData->index,s->name,float(s->blendMode)});
    }
    std::set<std::pair<int,std::string>> known;
    for (int i=0;i<data->skinsCount;++i) {
        for (auto* e=entries(data->skins[i]);e;e=e->next) {
            auto* a=e->attachment;
            if (!a) continue;
            spAtlasRegion* region=nullptr;
            if (a->type==SP_ATTACHMENT_REGION) region=static_cast<spAtlasRegion*>(reinterpret_cast<spRegionAttachment*>(a)->rendererObject);
            if (a->type==SP_ATTACHMENT_MESH) region=static_cast<spAtlasRegion*>(reinterpret_cast<spMeshAttachment*>(a)->rendererObject);
            if (region && region->index<0)
                items.push_back({SA_MISSING_SLOT,e->slotIndex,e->name,0});
            if (a->type==SP_ATTACHMENT_PATH) items.push_back({SA_PATH_ATTACHMENT,e->slotIndex,e->name,0});
            if (a->type==SP_ATTACHMENT_MESH) {
                auto* m=reinterpret_cast<spMeshAttachment*>(a);
                for (int j=0;j<m->trianglesCount;++j)
                    if (m->triangles[j]>=m->super.worldVerticesLength/2) throw std::runtime_error(sae::tr("网格索引越界","Mesh index out of range"));
                // 3.5/3.6 ignore trim margins on meshes. Invert the same atlas
                // map used for replacements once, after linked meshes resolve.
                if (region && region->index>=0 && (region->width!=region->originalWidth || region->height!=region->originalHeight)) {
                    auto& map=regions.at(region->index).map;
                    for (int j=0;j<m->super.worldVerticesLength;j+=2) {
                        float u=m->regionUVs[j]-map.uc,v=m->regionUVs[j+1]-map.vc;
                        m->uvs[j]=m->regionRotate?v/map.va:u/map.ua;
                        m->uvs[j+1]=m->regionRotate?u/map.ub:v/map.vb;
                    }
                }
            }
#if SAE_VERSION == 36
            if (a->type==SP_ATTACHMENT_POINT && known.emplace(e->slotIndex,e->name).second) {
                refs.emplace_back(e->slotIndex,e->name);
                items.push_back({SA_POINT,e->slotIndex,e->name,0});
            }
            if (a->type==SP_ATTACHMENT_CLIPPING) {
                auto* end=reinterpret_cast<spClippingAttachment*>(a)->endSlot;
                items.push_back({SA_CLIP,e->slotIndex,e->name,end?float(end->index):-1.f});
            }
#endif
        }
    }
    for (auto& name:missing) items.push_back({SA_MISSING,-1,name.c_str(),0});
}

void Runtime::setSkins(const int32_t* ids,uint32_t count) {
    if (skins.size()==count && std::equal(skins.begin(),skins.end(),ids)) return;
    spSkin* next=count>1?spSkin_create("SpineAE"):nullptr;
    spSkin* selected=next;
    for (uint32_t i=0;i<count;++i) {
        int index=ids[i];
        if (index<0 || index>=data->skinsCount) throw std::out_of_range(sae::tr("皮肤索引越界","Skin index out of range"));
        auto* skin=data->skins[index];
        if (!next) selected=skin;
        else for (auto* e=entries(skin);e;e=e->next) spSkin_addAttachment(next,e->slotIndex,e->name,e->attachment);
    }
    spSkeleton_setSkin(skeleton,selected);
    spSkeleton_setSlotsToSetupPose(skeleton);
    if (combined) {
        for (auto* e=entries(combined);e;e=e->next) e->attachment=nullptr;
        spSkin_dispose(combined);
    }
    combined=next;
    skins.assign(ids,ids+count);
}

void Runtime::applyControls(const SaSample& request) {
    postIks.clear();
    postBones.clear();
    for (int i=0;i<skeleton->pathConstraintsCount;++i) skeleton->pathConstraints[i]->saeCount=0;
    if (request.constraints_at) {
        const SaConstraintControl* items=nullptr;
        int count=request.constraints_at(request.user,request.seconds,&items);
        if (count<0) throw std::runtime_error(sae::tr("读取约束驱动失败","Cannot read constraint controls"));
        for (int i=0;i<count;++i) {
            auto& d=items[i];
            if (d.kind==SA_PATH_CONSTRAINT) {
                auto* p=skeleton->pathConstraints[d.index];
                p->rotateMix=constraintMix(d,p->rotateMix);
                p->translateMix=constraintMix(d,p->translateMix);
                p->position+=d.position;
                p->spacing+=d.spacing;
                if (d.count) {
                    if (p->worldCount!=d.count) {
                        p->world=static_cast<float*>(saRealloc(p->world,d.count*sizeof(float)));
                        p->worldCount=d.count;
                    }
                    std::copy_n(d.vertices,d.count,p->world);
                    p->saeCount=d.count;
                    p->saeClosed=d.closed;
                }
            } else {
                auto* p=skeleton->transformConstraints[d.index];
                p->rotateMix=constraintMix(d,p->rotateMix);
                p->translateMix=constraintMix(d,p->translateMix);
                p->scaleMix=constraintMix(d,p->scaleMix);
                p->shearMix=constraintMix(d,p->shearMix);
            }
        }
    }
    if (!request.controls_at) return;
    const SaIkTarget* iks=nullptr;
    const SaSlider* sliders=nullptr;
    const SaBoneControl* bones=nullptr;
    int32_t ikCount=0,sliderCount=0,boneCount=0;
    SaForces forces{};
    if (!request.controls_at(request.user,request.seconds,&iks,&ikCount,&sliders,&sliderCount,&forces,&bones,&boneCount))
        throw std::runtime_error(sae::tr("读取约束驱动失败","Cannot read constraint controls"));
    bool hasAdditive=collectTakeovers(bones,boneCount,postBones);
    if (ikCount<=0 && !hasAdditive) return;
    spSkeleton_updateWorldTransform(skeleton);
    auto propagate=[&](int idx) {
        dirtyBones.assign(size_t(skeleton->bonesCount),0);
        dirtyBones[size_t(idx)]=1;
        spBone_updateWorldTransform(skeleton->bones[idx]);
        for (int j=idx+1;j<skeleton->bonesCount;++j) {
            auto* c=skeleton->bones[j];
            if (c->parent && dirtyBones[size_t(c->parent->data->index)]) {
                dirtyBones[size_t(j)]=1;
                spBone_updateWorldTransform(c);
            }
        }
    };
    if (hasAdditive) {
        for (int32_t i=0;i<boneCount;++i) {
            auto& ov=bones[i];
            if (ov.mode!=SA_BONE_ADDITIVE || ov.index<0 || ov.index>=skeleton->bonesCount) continue;
            auto* bone=skeleton->bones[ov.index];
            auto* parent=bone->parent;
            float px=parent?parent->worldX:0,py=parent?parent->worldY:0;
            float pa=parent?parent->a:1,pb=parent?parent->b:0,pc=parent?parent->c:0,pd=parent?parent->d:1;
            BoneLocalState ls{bone->x,bone->y,bone->rotation,bone->scaleX,bone->scaleY,bone->shearX,bone->shearY};
            if (!applyBoneOverride(ov,parent!=nullptr,px,py,pa,pb,pc,pd,ls)) continue;
            bone->x=ls.x; bone->y=ls.y; bone->rotation=ls.rotation;
            bone->scaleX=ls.scaleX; bone->scaleY=ls.scaleY;
            bone->shearX=ls.shearX; bone->shearY=ls.shearY;
            propagate(ov.index);
        }
    }
    for (int32_t i=0;i<ikCount;++i) {
        auto& ov=iks[i];
        if (ov.mix<=0 || ov.index<0 || ov.index>=skeleton->ikConstraintsCount ||
            !std::isfinite(ov.x) || !std::isfinite(ov.y)) continue;
        auto* ik=skeleton->ikConstraints[ov.index];
        auto* target=ik->target;
        if (!target) continue;
        float tipWx=target->worldX,tipWy=target->worldY;
        if (ik->bonesCount>0) {
            auto* last=ik->bones[ik->bonesCount-1];
            float len=last->data->length;
            if (len>1e-4f) { tipWx=last->worldX+last->a*len; tipWy=last->worldY+last->c*len; }
            else if (ik->bonesCount==1 && std::hypot(last->a,last->c)>1e-4f) {
                tipWx=last->worldX+last->a*100.f; tipWy=last->worldY+last->c*100.f;
            } else { tipWx=last->worldX; tipWy=last->worldY; }
        }
        auto* parent=target->parent;
        float px=parent?parent->worldX:0,py=parent?parent->worldY:0;
        float pa=parent?parent->a:1,pb=parent?parent->b:0,pc=parent?parent->c:0,pd=parent?parent->d:1;
        PostIk res{ov.index,target->data->index,0,0,0,0,0};
        if (!computeIkOverride(ov,parent!=nullptr,px,py,pa,pb,pc,pd,target->x,target->y,
                               target->worldX,target->worldY,tipWx,tipWy,ik->mix,res))
            continue;
        target->x=res.localX; target->y=res.localY;
        ik->mix=res.mix;
        propagate(target->data->index);
        postIks.push_back(res);
    }
}

void Runtime::applyPostBones() {
    auto expectedTarget=[&](const PostIk& pi,float& ex,float& ey) {
        auto* target=skeleton->bones[pi.targetIdx];
        if (auto* parent=target->parent) {
            ex=parent->a*pi.localX+parent->b*pi.localY+parent->worldX;
            ey=parent->c*pi.localX+parent->d*pi.localY+parent->worldY;
        } else {
            ex=pi.localX; ey=pi.localY;
        }
    };
    bool needIkPost=false;
    for (auto& pi:postIks) {
        float ex=0,ey=0;
        expectedTarget(pi,ex,ey);
        auto* target=skeleton->bones[pi.targetIdx];
        if (std::fabs(target->worldX-ex)>1e-3f || std::fabs(target->worldY-ey)>1e-3f) {
            needIkPost=true;
            break;
        }
    }
    if (!needIkPost && postBones.empty()) return;
    for (int i=0;i<skeleton->bonesCount;++i) spBone_updateAppliedTransform(skeleton->bones[i]);
    if (needIkPost) {
        for (auto& pi:postIks) {
            float ex=0,ey=0;
            expectedTarget(pi,ex,ey);
            auto* target=skeleton->bones[pi.targetIdx];
            if (std::fabs(target->worldX-ex)<=1e-3f && std::fabs(target->worldY-ey)<=1e-3f) continue;
            auto* ik=skeleton->ikConstraints[pi.index];
            if (auto* parent=target->parent) {
                float det=parent->a*parent->d-parent->b*parent->c;
                if (std::fabs(det)>1e-12f) {
                    float dx=pi.desiredWx-parent->worldX, dy=pi.desiredWy-parent->worldY;
                    target->ax=(dx*parent->d-dy*parent->b)/det;
                    target->ay=(dy*parent->a-dx*parent->c)/det;
                    spBone_updateWorldTransformWith(target,target->ax,target->ay,target->arotation,
                                                    target->ascaleX,target->ascaleY,target->ashearX,target->ashearY);
                } else { CONST_CAST(float,target->worldX)=pi.desiredWx; CONST_CAST(float,target->worldY)=pi.desiredWy; }
            } else {
                target->ax=pi.desiredWx; target->ay=pi.desiredWy;
                spBone_updateWorldTransformWith(target,target->ax,target->ay,target->arotation,
                                                target->ascaleX,target->ascaleY,target->ashearX,target->ashearY);
            }
            dirtyBones.assign(size_t(skeleton->bonesCount),0);
            dirtyBones[size_t(pi.targetIdx)]=1;
            for (int j=pi.targetIdx+1;j<skeleton->bonesCount;++j) {
                auto* c=skeleton->bones[j];
                if (c->parent && dirtyBones[size_t(c->parent->data->index)]) {
                    dirtyBones[size_t(j)]=1;
                    spBone_updateWorldTransformWith(c,c->ax,c->ay,c->arotation,c->ascaleX,c->ascaleY,c->ashearX,c->ashearY);
                }
            }
            ik->mix=pi.mix;
            spIkConstraint_apply(ik);
            dirtyBones.assign(size_t(skeleton->bonesCount),0);
            for (int k=0;k<ik->bonesCount;++k) dirtyBones[size_t(ik->bones[k]->data->index)]=1;
            for (int j=0;j<skeleton->bonesCount;++j) {
                if (dirtyBones[size_t(j)]) continue;
                auto* c=skeleton->bones[j];
                if (c->parent && dirtyBones[size_t(c->parent->data->index)]) {
                    dirtyBones[size_t(j)]=1;
                    spBone_updateWorldTransformWith(c,c->ax,c->ay,c->arotation,c->ascaleX,c->ascaleY,c->ashearX,c->ashearY);
                }
            }
        }
    }
    for (auto& ov:postBones) {
        if (ov.index<0 || ov.index>=skeleton->bonesCount) continue;
        auto* bone=skeleton->bones[ov.index];
        if (ov.mix>=1.f) {
            // Spine C exposes computed world fields through its extension API.
            CONST_CAST(float,bone->worldX)=ov.x; CONST_CAST(float,bone->worldY)=ov.y;
            CONST_CAST(float,bone->a)=ov.a; CONST_CAST(float,bone->b)=ov.b;
            CONST_CAST(float,bone->c)=ov.c; CONST_CAST(float,bone->d)=ov.d;
        } else {
            auto* parent=bone->parent;
            float px=parent?parent->worldX:0,py=parent?parent->worldY:0;
            float pa=parent?parent->a:1,pb=parent?parent->b:0,pc=parent?parent->c:0,pd=parent?parent->d:1;
            BoneLocalState ls{bone->ax,bone->ay,bone->arotation,bone->ascaleX,bone->ascaleY,bone->ashearX,bone->ashearY};
            if (!applyBoneOverride(ov,parent!=nullptr,px,py,pa,pb,pc,pd,ls)) continue;
            bone->ax=ls.x; bone->ay=ls.y; bone->arotation=ls.rotation;
            bone->ascaleX=ls.scaleX; bone->ascaleY=ls.scaleY;
            bone->ashearX=ls.shearX; bone->ashearY=ls.shearY;
            spBone_updateWorldTransformWith(bone,ls.x,ls.y,ls.rotation,ls.scaleX,ls.scaleY,ls.shearX,ls.shearY);
        }
        dirtyBones.assign(size_t(skeleton->bonesCount),0);
        dirtyBones[size_t(ov.index)]=1;
        for (int j=ov.index+1;j<skeleton->bonesCount;++j) {
            auto* c=skeleton->bones[j];
            if (c->parent && dirtyBones[size_t(c->parent->data->index)]) {
                dirtyBones[size_t(j)]=1;
                spBone_updateWorldTransformWith(c,c->ax,c->ay,c->arotation,c->ascaleX,c->ascaleY,c->ashearX,c->ashearY);
            }
        }
    }
}

void Runtime::sample(const SaSample& request,SaFrame& frame) {
    if (request.skins_at) {
        const int32_t* ids=nullptr;
        int32_t count=request.skins_at(request.user,request.seconds,&ids);
        if (count<0) throw std::runtime_error(sae::tr("皮肤求值失败","Cannot evaluate skin"));
        setSkins(ids,uint32_t(count));
    } else setSkins(request.skins,request.skin_count);
    frame.restored_tick=-1;
    skeleton->time=float(request.seconds);
    const SaKey* keys=nullptr;
    int count=request.resolve(request.user,request.seconds,request.seconds,&keys);
    if (count<0) throw std::runtime_error(sae::tr("时间求值失败","Cannot evaluate time"));
    spAnimationState_clearTracks(state);
    spSkeleton_setToSetupPose(skeleton);
    for (int i=0;i<count;++i) {
        auto& k=keys[i];
        if (k.animation<0 || k.animation>=data->animationsCount) throw std::out_of_range(sae::tr("动画索引越界","Animation index out of range"));
        if (i && keys[i-1].track==k.track) {
            spAnimationState_getCurrent(state,k.track)->mixTime=float(k.start-keys[i-1].start);
            spAnimationState_apply(state,skeleton);
        }
        auto* entry=spAnimationState_setAnimation(state,k.track,data->animations[k.animation],k.loop);
        entry->userData=k.additive && k.track>0 ? this : nullptr;
        entry->trackTime=entry->animationLast=k.local;
        entry->mixDuration=k.mix;
        entry->alpha=k.weight;
    }
    spTrackEntry* entry=nullptr;
    for (int i=count-1;i>=0;--i) {
        auto& k=keys[i];
        if (i==count-1 || keys[i+1].track!=k.track) entry=spAnimationState_getCurrent(state,k.track);
        if (!entry) throw std::runtime_error(sae::tr("动画过渡无效","Invalid animation transition"));
        entry->mixTime=float(std::max(0.0,request.seconds-k.start));
        entry->animationLast=k.previous;
        entry=entry->mixingFrom;
    }
    spSkeleton_setToSetupPose(skeleton);
    spAnimationState_apply(state,skeleton);
    applyControls(request);
    spSkeleton_updateWorldTransform(skeleton);
    applyPostBones();
    hidden.clear();
    if (request.hidden_at) {
        const int32_t* slots=nullptr;
        int32_t hideCount=request.hidden_at(request.user,request.seconds,&slots);
        if (hideCount<0) throw std::runtime_error(sae::tr("插槽显隐求值失败","Cannot evaluate slot visibility"));
        if (hideCount>0) {
            hidden.assign(size_t(skeleton->slotsCount),0);
            for (int32_t i=0;i<hideCount;++i)
                if (slots[i]>=0 && size_t(slots[i])<hidden.size()) hidden[size_t(slots[i])]=1;
        }
    }
    emit(request,frame);
}
}
