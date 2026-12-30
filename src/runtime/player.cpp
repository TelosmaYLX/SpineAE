#include "sae/language.h"
#include "private.h"

using namespace spine;

#if SAE_VERSION == 37
// A 3.7 skin owns its attachments. Clear borrowed pointers before destruction.
namespace {
struct Composite : Skin {
    Composite() : Skin("SpineAE") {}
    ~Composite() override {
        auto entries=getAttachments();
        while (entries.hasNext()) entries.next()._attachment=nullptr;
    }
    void merge(Skin* skin) {
        auto entries=skin->getAttachments();
        while (entries.hasNext()) {
            auto& e=entries.next();
            addAttachment(e._slotIndex,e._name,e._attachment);
        }
    }
};
}
#endif

void adapter::Runtime::setSkins(const int32_t* ids,uint32_t count,bool dynamic) {
    if (skins.size()==count && std::equal(skins.begin(),skins.end(),ids)) return;
    auto& all=data->getSkins();
    Skin* selected=nullptr;
    std::unique_ptr<Skin> next;
    for (uint32_t i=0;i<count;++i)
        if (ids[i]<0 || size_t(ids[i])>=all.size()) throw std::out_of_range(sae::tr("皮肤索引越界","Skin index out of range"));
    if (count==1) selected=all[ids[0]];
    if (count>1) {
#if SAE_VERSION == 37
        auto merged=std::make_unique<Composite>();
        for (uint32_t i=0;i<count;++i) merged->merge(all[ids[i]]);
        next=std::move(merged);
#else
        next=std::make_unique<Skin>(String("SpineAE"));
        for (uint32_t i=0;i<count;++i) {
#if SAE_VERSION >= 43
            next->addSkin(*all[ids[i]]);
#else
            next->addSkin(all[ids[i]]);
#endif
        }
#endif
        selected=next.get();
    }
    skeleton->setSkin(selected);
#if SAE_VERSION >= 43
    skeleton->setupPoseSlots();
#else
    skeleton->setSlotsToSetupPose();
#endif
    combined=std::move(next);
    skins.assign(ids,ids+count);
#if SAE_VERSION >= 42
    if (!dynamic) snapshots.saved.clear();
#endif
}

void adapter::Runtime::applySkins(const SaSample& sample,double time) {
    if (sample.skins_at) {
        const int32_t* ids=nullptr;
        int32_t count=sample.skins_at(sample.user,time,&ids);
        if (count<0) throw std::runtime_error(sae::tr("皮肤求值失败","Cannot evaluate skin"));
        setSkins(ids,uint32_t(count),true);
    } else setSkins(sample.skins,sample.skin_count,false);
}

void adapter::Runtime::applyControls(const SaSample& sample,double time) {
    postIks.clear();
    postBones.clear();
#if SAE_VERSION >= 43
    auto pathAt=[&](size_t i){return static_cast<PathConstraint*>(skeleton->getConstraints()[pathIndices.at(i)]);};
    for (size_t i=0;i<pathIndices.size();++i) pathAt(i)->saeCount=0;
#else
    auto pathAt=[&](size_t i){return skeleton->getPathConstraints()[i];};
    for (size_t i=0;i<skeleton->getPathConstraints().size();++i) pathAt(i)->saeCount=0;
#endif
    if (sample.constraints_at) {
        const SaConstraintControl* items=nullptr;
        int count=sample.constraints_at(sample.user,time,&items);
        if (count<0) throw std::runtime_error(sae::tr("读取约束驱动失败","Cannot read constraint controls"));
        auto mixAxes=[](auto& p,const SaConstraintControl& d) {
#if SAE_VERSION >= 40
            p.setMixRotate(constraintMix(d,p.getMixRotate()));
            p.setMixX(constraintMix(d,p.getMixX()));
            p.setMixY(constraintMix(d,p.getMixY()));
#else
            p.setRotateMix(constraintMix(d,p.getRotateMix()));
            p.setTranslateMix(constraintMix(d,p.getTranslateMix()));
#endif
        };
        for (int i=0;i<count;++i) {
            auto& d=items[i];
            if (d.kind==SA_PATH_CONSTRAINT) {
                auto* path=pathAt(d.index);
#if SAE_VERSION >= 43
                auto& p=path->getPose();
#else
                auto& p=*path;
#endif
                mixAxes(p,d);
                p.setPosition(p.getPosition()+d.position);
                p.setSpacing(p.getSpacing()+d.spacing);
                if (d.count) {
                    auto& world=path->saeWorld();
                    world.setSize(d.count,0);
                    for (int j=0;j<d.count;++j) world[j]=d.vertices[j];
                    path->saeClosed=d.closed!=0;
                    path->saeCount=d.count;
                }
            } else {
#if SAE_VERSION >= 43
                auto& p=static_cast<TransformConstraint*>(skeleton->getConstraints()[transformIndices.at(d.index)])->getPose();
#else
                auto& p=*skeleton->getTransformConstraints()[d.index];
#endif
                mixAxes(p,d);
#if SAE_VERSION >= 40
                p.setMixScaleX(constraintMix(d,p.getMixScaleX()));
                p.setMixScaleY(constraintMix(d,p.getMixScaleY()));
                p.setMixShearY(constraintMix(d,p.getMixShearY()));
#if SAE_VERSION >= 50
                p.setMixDistance(constraintMix(d,p.getMixDistance()));
                p.setMixDirection(constraintMix(d,p.getMixDirection()));
#endif
#else
                p.setScaleMix(constraintMix(d,p.getScaleMix()));
                p.setShearMix(constraintMix(d,p.getShearMix()));
#endif
            }
        }
    }
#if SAE_VERSION >= 43
    for (auto index:sliderIndices) static_cast<Slider*>(skeleton->getConstraints()[index])->saeWeight=0;
#endif
    if (!sample.controls_at) return;
    const SaIkTarget* iks=nullptr;
    const SaSlider* sliders=nullptr;
    const SaBoneControl* bones=nullptr;
    int32_t ikCount=0,sliderCount=0,boneCount=0;
    SaForces forces{};
    if (!sample.controls_at(sample.user,time,&iks,&ikCount,&sliders,&sliderCount,&forces,&bones,&boneCount))
        throw std::runtime_error(sae::tr("读取约束驱动失败","Cannot read constraint controls"));
#if SAE_VERSION >= 42
    if (forces.wind || forces.gravity) {
        auto& list=skeleton->getPhysicsConstraints();
        for (size_t i=0;i<list.size();++i) {
#if SAE_VERSION >= 43
            auto& p=list[i]->getPose();
            p.setWind(p.getWind()+forces.wind);
            p.setGravity(p.getGravity()+forces.gravity);
#else
            list[i]->setWind(list[i]->getWind()+forces.wind);
            list[i]->setGravity(list[i]->getGravity()+forces.gravity);
#endif
        }
    }
#endif
#if SAE_VERSION >= 43
    for (int32_t i=0;i<sliderCount;++i) {
        auto& s=sliders[i];
        if (s.index<0 || size_t(s.index)>=sliderIndices.size()) continue;
        auto* sl=static_cast<Slider*>(skeleton->getConstraints()[sliderIndices[size_t(s.index)]]);
        sl->saeTime=s.time;
        sl->saeWeight=s.mix;
        sl->saeAdditive=s.additive!=0;
        if (!s.additive) {
            auto& p=sl->getPose();
            p.setMix(p.getMix()+(1-p.getMix())*s.mix);
        }
    }
#endif
    bool hasAdditive=collectTakeovers(bones,boneCount,postBones);
    if (ikCount>0 || hasAdditive) {
#if SAE_VERSION >= 42
        skeleton->updateWorldTransform(Physics_None);
#else
        skeleton->updateWorldTransform();
#endif
        auto& skBones=skeleton->getBones();
        auto propagate=[&](size_t idx) {
            dirtyBones.assign(skBones.size(),0);
            dirtyBones[idx]=1;
#if SAE_VERSION >= 43
            skBones[idx]->getAppliedPose().updateWorldTransform(*skeleton);
            for (size_t j=idx+1;j<skBones.size();++j) {
                if (auto* p=skBones[j]->getParent(); p && dirtyBones[size_t(p->getData().getIndex())]) {
                    dirtyBones[j]=1;
                    skBones[j]->getAppliedPose().updateWorldTransform(*skeleton);
                }
            }
#else
            skBones[idx]->updateWorldTransform();
            for (size_t j=idx+1;j<skBones.size();++j) {
                if (auto* p=skBones[j]->getParent(); p && dirtyBones[size_t(p->getData().getIndex())]) {
                    dirtyBones[j]=1;
                    skBones[j]->updateWorldTransform();
                }
            }
#endif
        };
        if (hasAdditive) {
            for (int32_t i=0;i<boneCount;++i) {
                auto& ov=bones[i];
                if (ov.mode!=SA_BONE_ADDITIVE || ov.index<0 || size_t(ov.index)>=skBones.size()) continue;
                auto* bone=skBones[size_t(ov.index)];
                auto* parent=bone->getParent();
                float px=0,py=0,pa=1,pb=0,pc=0,pd=1;
                if (parent) {
#if SAE_VERSION >= 43
                    auto& m=parent->getAppliedPose();
#else
                    auto& m=*parent;
#endif
                    px=m.getWorldX(); py=m.getWorldY();
                    pa=m.getA(); pb=m.getB(); pc=m.getC(); pd=m.getD();
                }
#if SAE_VERSION >= 43
                auto& bp=bone->getPose();
                BoneLocalState ls{bp.getX(),bp.getY(),bp.getRotation(),bp.getScaleX(),bp.getScaleY(),bp.getShearX(),bp.getShearY()};
#else
                BoneLocalState ls{bone->getX(),bone->getY(),bone->getRotation(),bone->getScaleX(),bone->getScaleY(),bone->getShearX(),bone->getShearY()};
#endif
                if (!applyBoneOverride(ov,parent!=nullptr,px,py,pa,pb,pc,pd,ls)) continue;
#if SAE_VERSION >= 43
                bp.setX(ls.x); bp.setY(ls.y); bp.setRotation(ls.rotation);
                bp.setScaleX(ls.scaleX); bp.setScaleY(ls.scaleY);
                bp.setShearX(ls.shearX); bp.setShearY(ls.shearY);
                auto& ap=bone->getAppliedPose();
                ap.setX(ls.x); ap.setY(ls.y); ap.setRotation(ls.rotation);
                ap.setScaleX(ls.scaleX); ap.setScaleY(ls.scaleY);
                ap.setShearX(ls.shearX); ap.setShearY(ls.shearY);
#else
                bone->setX(ls.x); bone->setY(ls.y); bone->setRotation(ls.rotation);
                bone->setScaleX(ls.scaleX); bone->setScaleY(ls.scaleY);
                bone->setShearX(ls.shearX); bone->setShearY(ls.shearY);
#endif
                propagate(size_t(ov.index));
            }
        }
        for (int32_t i=0;i<ikCount;++i) {
            auto& ov=iks[i];
            if (ov.mix<=0 || !std::isfinite(ov.x) || !std::isfinite(ov.y)) continue;
#if SAE_VERSION >= 43
            if (ov.index<0 || size_t(ov.index)>=ikIndices.size()) continue;
            auto* ik=static_cast<IkConstraint*>(skeleton->getConstraints()[ikIndices[size_t(ov.index)]]);
            auto* target=&ik->getTarget();
            auto& tap=target->getAppliedPose();
            float curWx=tap.getWorldX(),curWy=tap.getWorldY();
            float curLx=target->getPose().getX(),curLy=target->getPose().getY();
            float curMix=ik->getAppliedPose().getMix();
            float tipWx=curWx,tipWy=curWy;
            auto& ikBones=ik->getData().getBones();
            if (ikBones.size()>0) {
                auto* lastData=ikBones[ikBones.size()-1];
                auto& lm=skBones[size_t(lastData->getIndex())]->getAppliedPose();
                float len=lastData->getLength();
                if (len>1e-4f) { tipWx=lm.getWorldX()+lm.getA()*len; tipWy=lm.getWorldY()+lm.getC()*len; }
                else if (ikBones.size()==1 && std::hypot(lm.getA(),lm.getC())>1e-4f) {
                    tipWx=lm.getWorldX()+lm.getA()*100.f; tipWy=lm.getWorldY()+lm.getC()*100.f;
                } else { tipWx=lm.getWorldX(); tipWy=lm.getWorldY(); }
            }
#else
            auto& list=skeleton->getIkConstraints();
            if (ov.index<0 || size_t(ov.index)>=list.size()) continue;
            auto* ik=list[size_t(ov.index)];
            auto* target=ik->getTarget();
            if (!target) continue;
            float curWx=target->getWorldX(),curWy=target->getWorldY();
            float curLx=target->getX(),curLy=target->getY();
            float curMix=ik->getMix();
            float tipWx=curWx,tipWy=curWy;
            auto& ikBones=ik->getBones();
            if (ikBones.size()>0) {
                auto* last=ikBones[ikBones.size()-1];
                float len=last->getData().getLength();
                if (len>1e-4f) { tipWx=last->getWorldX()+last->getA()*len; tipWy=last->getWorldY()+last->getC()*len; }
                else if (ikBones.size()==1 && std::hypot(last->getA(),last->getC())>1e-4f) {
                    tipWx=last->getWorldX()+last->getA()*100.f; tipWy=last->getWorldY()+last->getC()*100.f;
                } else { tipWx=last->getWorldX(); tipWy=last->getWorldY(); }
            }
#endif
            auto* parent=target->getParent();
            float px=0,py=0,pa=1,pb=0,pc=0,pd=1;
            if (parent) {
#if SAE_VERSION >= 43
                auto& m=parent->getAppliedPose();
#else
                auto& m=*parent;
#endif
                px=m.getWorldX(); py=m.getWorldY();
                pa=m.getA(); pb=m.getB(); pc=m.getC(); pd=m.getD();
            }
            int32_t targetIdx=target->getData().getIndex();
            PostIk res{ov.index,targetIdx,0,0,0,0,0};
            if (!computeIkOverride(ov,parent!=nullptr,px,py,pa,pb,pc,pd,curLx,curLy,curWx,curWy,tipWx,tipWy,curMix,res))
                continue;
#if SAE_VERSION >= 43
            auto& bp=target->getPose();
            bp.setX(res.localX); bp.setY(res.localY);
            tap.setX(res.localX); tap.setY(res.localY);
            ik->getPose().setMix(res.mix);
#else
            target->setX(res.localX); target->setY(res.localY);
            ik->setMix(res.mix);
#endif
            propagate(size_t(targetIdx));
            postIks.push_back(res);
        }
    }
}

void adapter::Runtime::applyPostBones() {
    auto& skBones=skeleton->getBones();
    auto expectedTarget=[&](const PostIk& pi,float& ex,float& ey) {
        auto* target=skBones[size_t(pi.targetIdx)];
        if (auto* parent=target->getParent()) {
#if SAE_VERSION >= 43
            auto& m=parent->getAppliedPose();
#else
            auto& m=*parent;
#endif
            ex=m.getA()*pi.localX+m.getB()*pi.localY+m.getWorldX();
            ey=m.getC()*pi.localX+m.getD()*pi.localY+m.getWorldY();
        } else {
            ex=pi.localX; ey=pi.localY;
        }
    };
    bool needIkPost=false;
    for (auto& pi:postIks) {
        float ex=0,ey=0;
        expectedTarget(pi,ex,ey);
#if SAE_VERSION >= 43
        auto& tm=skBones[size_t(pi.targetIdx)]->getAppliedPose();
#else
        auto& tm=*skBones[size_t(pi.targetIdx)];
#endif
        if (std::fabs(tm.getWorldX()-ex)>1e-3f || std::fabs(tm.getWorldY()-ey)>1e-3f) {
            needIkPost=true;
            break;
        }
    }
    if (!needIkPost && postBones.empty()) return;
    // Capture every constrained bone's applied local pose before moving any parent.
#if SAE_VERSION >= 43
    for (size_t i=0;i<skBones.size();++i) skBones[i]->getAppliedPose().validateLocalTransform(*skeleton);
#else
    for (size_t i=0;i<skBones.size();++i) {
        auto* b=skBones[i];
        auto* p=b->getParent();
        SaBoneControl cur{0,SA_BONE_TAKEOVER,b->getWorldX(),b->getWorldY(),b->getA(),b->getB(),b->getC(),b->getD(),1.f};
        BoneLocalState ls{b->getX(),b->getY(),b->getRotation(),b->getScaleX(),b->getScaleY(),b->getShearX(),b->getShearY()};
        if (applyBoneOverride(cur,p!=nullptr,p?p->getWorldX():0,p?p->getWorldY():0,
                              p?p->getA():1,p?p->getB():0,p?p->getC():0,p?p->getD():1,ls)) {
            b->setAX(ls.x); b->setAY(ls.y); b->setAppliedRotation(ls.rotation);
            b->setAScaleX(ls.scaleX); b->setAScaleY(ls.scaleY);
            b->setAShearX(ls.shearX); b->setAShearY(ls.shearY);
        }
    }
#endif
    if (needIkPost) {
        // Re-apply controlled IKs whose target bone was overwritten by a Transform/Path constraint.
        for (auto& pi:postIks) {
            float ex=0,ey=0;
            expectedTarget(pi,ex,ey);
            auto* target=skBones[size_t(pi.targetIdx)];
#if SAE_VERSION >= 43
            auto& tap=target->getAppliedPose();
            if (std::fabs(tap.getWorldX()-ex)<=1e-3f && std::fabs(tap.getWorldY()-ey)<=1e-3f) continue;
            auto* ik=static_cast<IkConstraint*>(skeleton->getConstraints()[ikIndices[size_t(pi.index)]]);
            if (auto* parent=target->getParent()) {
                auto& pm=parent->getAppliedPose();
                float det=pm.getA()*pm.getD()-pm.getB()*pm.getC();
                if (std::fabs(det)>1e-12f) {
                    float dx=pi.desiredWx-pm.getWorldX(), dy=pi.desiredWy-pm.getWorldY();
                    tap.setX((dx*pm.getD()-dy*pm.getB())/det);
                    tap.setY((dy*pm.getA()-dx*pm.getC())/det);
                    tap.updateWorldTransform(*skeleton);
                } else { tap.setWorldX(pi.desiredWx); tap.setWorldY(pi.desiredWy); }
            } else {
                tap.setX(pi.desiredWx); tap.setY(pi.desiredWy);
                tap.updateWorldTransform(*skeleton);
            }
            dirtyBones.assign(skBones.size(),0);
            dirtyBones[size_t(pi.targetIdx)]=1;
            for (size_t j=size_t(pi.targetIdx)+1;j<skBones.size();++j) {
                if (auto* p=skBones[j]->getParent(); p && dirtyBones[size_t(p->getData().getIndex())]) {
                    dirtyBones[j]=1;
                    skBones[j]->getAppliedPose().updateWorldTransform(*skeleton);
                }
            }
            ik->getAppliedPose().setMix(pi.mix);
#if SAE_VERSION >= 50
            ik->apply(*skeleton,Physics_None);
#else
            ik->update(*skeleton,Physics_None);
#endif
            dirtyBones.assign(skBones.size(),0);
            auto& ikBones=ik->getData().getBones();
            for (size_t k=0;k<ikBones.size();++k) dirtyBones[size_t(ikBones[k]->getIndex())]=1;
            for (size_t j=0;j<skBones.size();++j) {
                if (!dirtyBones[j]) {
                    auto* p=skBones[j]->getParent();
                    if (!p || !dirtyBones[size_t(p->getData().getIndex())]) continue;
                    dirtyBones[j]=1;
                }
                skBones[j]->getAppliedPose().updateWorldTransform(*skeleton);
            }
#else
            if (std::fabs(target->getWorldX()-ex)<=1e-3f && std::fabs(target->getWorldY()-ey)<=1e-3f) continue;
            auto* ik=skeleton->getIkConstraints()[size_t(pi.index)];
            if (auto* parent=target->getParent()) {
                float det=parent->getA()*parent->getD()-parent->getB()*parent->getC();
                if (std::fabs(det)>1e-12f) {
                    float dx=pi.desiredWx-parent->getWorldX(), dy=pi.desiredWy-parent->getWorldY();
                    target->setAX((dx*parent->getD()-dy*parent->getB())/det);
                    target->setAY((dy*parent->getA()-dx*parent->getC())/det);
                    target->updateWorldTransform(target->getAX(),target->getAY(),target->getAppliedRotation(),
                                                 target->getAScaleX(),target->getAScaleY(),target->getAShearX(),target->getAShearY());
                } else { target->setWorldX(pi.desiredWx); target->setWorldY(pi.desiredWy); }
            } else {
                target->setAX(pi.desiredWx); target->setAY(pi.desiredWy);
                target->updateWorldTransform(target->getAX(),target->getAY(),target->getAppliedRotation(),
                                             target->getAScaleX(),target->getAScaleY(),target->getAShearX(),target->getAShearY());
            }
            dirtyBones.assign(skBones.size(),0);
            dirtyBones[size_t(pi.targetIdx)]=1;
            for (size_t j=size_t(pi.targetIdx)+1;j<skBones.size();++j) {
                if (auto* p=skBones[j]->getParent(); p && dirtyBones[size_t(p->getData().getIndex())]) {
                    dirtyBones[j]=1;
                    auto* c=skBones[j];
                    c->updateWorldTransform(c->getAX(),c->getAY(),c->getAppliedRotation(),
                                            c->getAScaleX(),c->getAScaleY(),c->getAShearX(),c->getAShearY());
                }
            }
            ik->setMix(pi.mix);
#if SAE_VERSION >= 42
            ik->update(Physics_None);
#else
            ik->update();
#endif
            dirtyBones.assign(skBones.size(),0);
            auto& ikBones=ik->getBones();
            for (size_t k=0;k<ikBones.size();++k) dirtyBones[size_t(ikBones[k]->getData().getIndex())]=1;
            for (size_t j=0;j<skBones.size();++j) {
                if (dirtyBones[j]) continue;
                auto* p=skBones[j]->getParent();
                if (p && dirtyBones[size_t(p->getData().getIndex())]) {
                    dirtyBones[j]=1;
                    auto* c=skBones[j];
                    c->updateWorldTransform(c->getAX(),c->getAY(),c->getAppliedRotation(),
                                            c->getAScaleX(),c->getAScaleY(),c->getAShearX(),c->getAShearY());
                }
            }
#endif
        }
    }
    for (auto& ov:postBones) {
        if (ov.index<0 || size_t(ov.index)>=skBones.size()) continue;
        auto* bone=skBones[size_t(ov.index)];
#if SAE_VERSION >= 43
        auto& ap=bone->getAppliedPose();
#else
        auto& ap=*bone;
#endif
        // Full takeover must also work with nonstandard inheritance and singular parents.
        if (ov.mix>=1.f) {
            ap.setWorldX(ov.x); ap.setWorldY(ov.y);
            ap.setA(ov.a); ap.setB(ov.b); ap.setC(ov.c); ap.setD(ov.d);
        } else {
            auto* parent=bone->getParent();
            float px=0,py=0,pa=1,pb=0,pc=0,pd=1;
            if (parent) {
#if SAE_VERSION >= 43
                auto& m=parent->getAppliedPose();
#else
                auto& m=*parent;
#endif
                px=m.getWorldX(); py=m.getWorldY();
                pa=m.getA(); pb=m.getB(); pc=m.getC(); pd=m.getD();
            }
#if SAE_VERSION >= 43
            BoneLocalState ls{ap.getX(),ap.getY(),ap.getRotation(),ap.getScaleX(),ap.getScaleY(),ap.getShearX(),ap.getShearY()};
#else
            BoneLocalState ls{bone->getAX(),bone->getAY(),bone->getAppliedRotation(),
                              bone->getAScaleX(),bone->getAScaleY(),bone->getAShearX(),bone->getAShearY()};
#endif
            if (!applyBoneOverride(ov,parent!=nullptr,px,py,pa,pb,pc,pd,ls)) continue;
#if SAE_VERSION >= 43
            ap.setX(ls.x); ap.setY(ls.y); ap.setRotation(ls.rotation);
            ap.setScaleX(ls.scaleX); ap.setScaleY(ls.scaleY);
            ap.setShearX(ls.shearX); ap.setShearY(ls.shearY);
            ap.updateWorldTransform(*skeleton);
#else
            bone->setAX(ls.x); bone->setAY(ls.y); bone->setAppliedRotation(ls.rotation);
            bone->setAScaleX(ls.scaleX); bone->setAScaleY(ls.scaleY);
            bone->setAShearX(ls.shearX); bone->setAShearY(ls.shearY);
            bone->updateWorldTransform(ls.x,ls.y,ls.rotation,ls.scaleX,ls.scaleY,ls.shearX,ls.shearY);
#endif
        }
        dirtyBones.assign(skBones.size(),0);
        dirtyBones[size_t(ov.index)]=1;
        for (size_t j=size_t(ov.index)+1;j<skBones.size();++j) {
            if (auto* p=skBones[j]->getParent(); p && dirtyBones[size_t(p->getData().getIndex())]) {
                dirtyBones[j]=1;
#if SAE_VERSION >= 43
                skBones[j]->getAppliedPose().updateWorldTransform(*skeleton);
#else
                auto* c=skBones[j];
                c->updateWorldTransform(c->getAX(),c->getAY(),c->getAppliedRotation(),
                                        c->getAScaleX(),c->getAScaleY(),c->getAShearX(),c->getAShearY());
#endif
            }
        }
    }
}

void adapter::Runtime::pose(const SaSample& sample,double time,double previous) {
    const SaKey* keys=nullptr;
    int count=sample.resolve(sample.user,time,previous,&keys);
    if (count<0) throw std::runtime_error(sae::tr("时间求值失败","Cannot evaluate time"));
    // Rebuild only overlapping transitions. Applying each predecessor is required:
    // AnimationState discards interruptions of entries it has never applied.
    state->clearTracks();
#if SAE_VERSION >= 43
    auto setup=[&]{ skeleton->setupPose(); };
    auto current=[&](int track){ return state->getTrack(track); };
#else
    auto setup=[&]{ skeleton->setToSetupPose(); };
    auto current=[&](int track){ return state->getCurrent(track); };
#endif
    setup();
    auto& animations=data->getAnimations();
    for (int i=0;i<count;++i) {
        const SaKey& k=keys[i];
        if (i && k.track==keys[i-1].track) {
            current(k.track)->setMixTime(float(k.start-keys[i-1].start));
            state->apply(*skeleton);
        }
#if SAE_VERSION >= 43
        auto* entry=&state->setAnimation(k.track,*animations[k.animation],k.loop!=0);
        entry->setAdditive(k.additive!=0);
#else
        auto* entry=state->setAnimation(k.track,animations[k.animation],k.loop!=0);
        entry->setMixBlend(k.additive ? MixBlend_Add : MixBlend_Replace);
#endif
        entry->setTrackTime(k.local);
        entry->setAnimationLast(k.local);
        entry->setMixDuration(k.mix);
        entry->setAlpha(k.weight);
    }
    // Use absolute clip clocks so rate changes, negative rates and seeks are order independent.
    TrackEntry* entry=nullptr;
    for (int i=count-1;i>=0;--i) {
        const auto& k=keys[i];
        if (i==count-1 || keys[i+1].track!=k.track) entry=current(k.track);
        if (!entry) throw std::runtime_error(sae::tr("动画过渡无效","Invalid animation transition"));
        entry->setMixTime(float(std::max(0.0,time-k.start)));
        // Entry keys can include a physics reset at local time zero.
        // In continuous mode only consume resets crossed inside the clip.
        bool entering=sample.physics==SA_PHYSICS_CONTINUOUS && k.previous<0;
        entry->setAnimationLast(entering?k.local:k.previous);
        entry=entry->getMixingFrom();
    }
    setup();
    state->apply(*skeleton);
}

#if SAE_VERSION >= 42
namespace adapter {
// Spine skips even Physics_Reset when mix is zero. A pooled skeleton
// must start clean, including constraints that are initially disabled.
// A constraint that missed a step must not integrate the whole dormant
// interval against its first active pose. Leave live springs untouched.
void Snapshots::prepare(Skeleton& skeleton,float priorClock,bool continuous,float step) {
    auto& list=skeleton.getPhysicsConstraints();
    for (size_t i=0;i<list.size();++i) {
        auto& p=*list[i];
        // Let the animation change the driving bones immediately. Keep
        // the setup influence on the same live solver across all tracks.
#if SAE_VERSION >= 43
        if (continuous) p.getPose().setMix(p.getData().getSetupPose().getMix());
        if (priorClock<0 || (p._lastTime<priorClock && p.getPose().getMix()!=0))
            p.reset(skeleton);
        else if (step>0 && !p._reset) p._lastTime=-step;
#else
        if (continuous) p.setMix(p.getData().getMix());
        if (priorClock<0 || (p.getLastTime()<priorClock && p.getMix()!=0))
            p.reset();
        else if (step>0 && !p.getReset()) p.setLastTime(-step);
#endif
    }
}

// Only persistent solver fields are snapshotted. Animated constraint parameters
// are recomputed by pose(). The asset's own PhysicsConstraintData::step is untouched.
void Snapshots::save(int tick,Skeleton& skeleton) {
    auto& list=skeleton.getPhysicsConstraints();
    auto& snapshot=saved[tick];
    snapshot.resize(list.size());
    for (size_t i=0;i<list.size();++i) {
        auto& p=*list[i];
#if SAE_VERSION >= 43
        snapshot[i]={p._ux,p._uy,p._cx,p._cy,p._tx,p._ty,
            p._xOffset,p._xVelocity,p._yOffset,p._yVelocity,
            p._rotateOffset,p._rotateVelocity,p._scaleOffset,p._scaleVelocity,
            p._remaining,p._lastTime,p._reset,p._xLag,p._yLag,p._rotateLag,p._scaleLag};
#else
        snapshot[i]={p.getUx(),p.getUy(),p.getCx(),p.getCy(),p.getTx(),p.getTy(),
            p.getXOffset(),p.getXVelocity(),p.getYOffset(),p.getYVelocity(),
            p.getRotateOffset(),p.getRotateVelocity(),p.getScaleOffset(),p.getScaleVelocity(),
            p.getRemaining(),p.getLastTime(),p.getReset()};
#endif
    }
    // Keep recent seconds dense. Thin older history by powers of two,
    // retaining the origin and the requested tick even on backward seeks.
    if (saved.size()>128) {
        auto victim=saved.end();
        int best=0;
        for (auto it=saved.begin();it!=saved.end();++it) {
            int n=it->first;
            if (!n || n==tick || std::abs(n-tick)<48*SA_PHYSICS_HZ) continue;
            int second=n/SA_PHYSICS_HZ;
            int spacing=second & -second;
            if (victim==saved.end() || spacing<best) { victim=it;best=spacing; }
        }
        if (victim!=saved.end()) saved.erase(victim);
    }
}

int Snapshots::restore(int tick,Skeleton& skeleton) {
    auto it=saved.upper_bound(tick);
    if (it==saved.begin()) return -1;
    --it;
    auto& list=skeleton.getPhysicsConstraints();
    for (size_t i=0;i<list.size();++i) {
        auto& p=*list[i];
        auto& m=it->second[i];
#if SAE_VERSION >= 43
        p._ux=m.ux; p._uy=m.uy; p._cx=m.cx; p._cy=m.cy; p._tx=m.tx; p._ty=m.ty;
        p._xOffset=m.x; p._xVelocity=m.vx; p._yOffset=m.y; p._yVelocity=m.vy;
        p._rotateOffset=m.angle; p._rotateVelocity=m.spin;
        p._scaleOffset=m.scale; p._scaleVelocity=m.stretch;
        p._remaining=m.remaining; p._lastTime=m.last; p._reset=m.reset;
        p._xLag=m.xLag; p._yLag=m.yLag; p._rotateLag=m.rotateLag; p._scaleLag=m.scaleLag;
#else
        p.setUx(m.ux); p.setUy(m.uy); p.setCx(m.cx); p.setCy(m.cy); p.setTx(m.tx); p.setTy(m.ty);
        p.setXOffset(m.x); p.setXVelocity(m.vx); p.setYOffset(m.y); p.setYVelocity(m.vy);
        p.setRotateOffset(m.angle); p.setRotateVelocity(m.spin);
        p.setScaleOffset(m.scale); p.setScaleVelocity(m.stretch);
        p.setRemaining(m.remaining); p.setLastTime(m.last); p.setReset(m.reset);
#endif
    }
    return it->first;
}
}
#endif

void adapter::Runtime::sample(const SaSample& sample,SaFrame& frame) {
    frame.restored_tick=-1;
    const double time=sample.seconds;
#if SAE_VERSION >= 42
    if (!sample.revision || revision!=sample.revision) {
        snapshots.saved.clear();
        revision=sample.revision;
    }
    if (sample.physics && skeleton->getPhysicsConstraints().size() && time>=0) {
        constexpr int hz=SA_PHYSICS_HZ;
        const double lead=sample.cycle_warmup;
        const int warm=lead>0?int(std::ceil(lead*hz-1e-8)):int(std::round(sample.warmup*hz));
        const double target=time*hz+warm;
        const int tick=int(std::floor(target+1e-8));
        const bool subframe=target-tick>1e-8;
        int from=frame.restored_tick=snapshots.restore(tick,*skeleton);
        for (auto it=snapshots.saved.begin();it!=snapshots.saved.end();)
            if (it->first%hz && it->first!=tick) it=snapshots.saved.erase(it); else ++it;
        // A track switch changes the pose, not the physics clock. Let Spine
        // see the displacement from the previous step with authored inertia.
        float priorClock=lead>0 && from>=0?0.f:float(double(from)/hz);
        auto advance=[&](double n,int prev,bool exact=false) {
            // Align tick warm with AE time zero. A fractional first step keeps
            // external controls on their original grid, even for odd periods.
            double elapsed=subframe && n==target?time:(n-warm)/hz;
            double prior=double(prev-warm)/hz;
            double at=std::max(0.,elapsed),previous=prev<0?-1.:std::max(0.,prior);
            double action=std::max(0.,elapsed+lead),last=prev<0?-1.:std::max(0.,prior+lead);
            applySkins(sample,at);
            // Spine subtracts two float timestamps. Use a relative clock for
            // animated laps so a rounded-down delta can't skip a solver step.
            float clock=lead>0?0.f:float(n/hz);
            skeleton->setTime(clock);
            if (!exact && sample.motion && previous>=0 && at>previous) {
                SaMotion m{};
                if (!sample.motion(sample.user,previous,at,&m)) throw std::runtime_error(sae::tr("读取图层运动失败","Cannot read layer motion"));
                if (m.degrees) skeleton->physicsRotate(m.pivot_x,m.pivot_y,m.degrees);
                if (m.x || m.y) skeleton->physicsTranslate(m.x,m.y);
            }
            pose(sample,action,last);
            float step=lead>0 && prev>=0 && !exact?float(action-last):0.f;
            Snapshots::prepare(*skeleton,priorClock,sample.physics==SA_PHYSICS_CONTINUOUS,step);
            applyControls(sample,at);
            if (exact) {
                // Animation timelines can reset a constraint. Restore the
                // solver after applying them, without integrating again.
                snapshots.restore(tick,*skeleton);
                skeleton->updateWorldTransform(Physics_Pose);
            } else skeleton->updateWorldTransform(Physics_Update);
            priorClock=clock;
        };
        if (!subframe && from==tick)
            advance(tick,tick-1,true);
        for (int n=from+1;n<=tick;++n) {
            advance(n,n-1);
            ++frame.simulated_steps;
            if (n%hz==0 || n==tick) snapshots.save(n,*skeleton);
        }
        if (subframe) {
            advance(target,tick);
            ++frame.simulated_steps;
        }
        applyPostBones();
    } else {
        applySkins(sample,time);
        skeleton->setTime(float(time));
        pose(sample,time,time);
        applyControls(sample,time);
        skeleton->updateWorldTransform(Physics_None);
        applyPostBones();
    }
#else
    applySkins(sample,time);
#if SAE_VERSION != 41
    skeleton->setTime(float(time));
#endif
    pose(sample,time,time);
    applyControls(sample,time);
    skeleton->updateWorldTransform();
    applyPostBones();
#endif
    hidden.clear();
    if (sample.hidden_at) {
        const int32_t* slots=nullptr;
        int32_t count=sample.hidden_at(sample.user,time,&slots);
        if (count<0) throw std::runtime_error(sae::tr("插槽显隐求值失败","Cannot evaluate slot visibility"));
        if (count>0) {
            hidden.assign(skeleton->getSlots().size(),0);
            for (int32_t i=0;i<count;++i)
                if (slots[i]>=0 && size_t(slots[i])<hidden.size()) hidden[size_t(slots[i])]=1;
        }
    }
    drawing.emit(*skeleton,points,sample,hidden,frame);
}
