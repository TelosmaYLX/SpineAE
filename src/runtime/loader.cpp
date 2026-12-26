#include "sae/language.h"
#include "private.h"

using namespace spine;

namespace adapter {
#if SAE_VERSION >= 43
Loader::Loader(Atlas& a) : AtlasAttachmentLoader(a), atlas(a) {}
#else
Loader::Loader(Atlas& a) : AtlasAttachmentLoader(&a), atlas(a) {}
#endif

void Loader::insert(const SaRegion& src,int region) {
    auto* r = new AtlasRegion();
    atlas.getRegions().add(r);
    const bool rotated = src.degrees == 90;
    const int w=rotated?src.height:src.width, h=rotated?src.width:src.height;
    const float u=float(src.x)/src.page_width, v=float(src.y)/src.page_height;
    const float u2=(float(src.x)+w)/src.page_width, v2=(float(src.y)+h)/src.page_height;
#if SAE_VERSION >= 43
    // Mesh UVs in 4.3+ use the backing page dimensions.
    auto*& page=pages[src.page];
    if (!page) {
        page=new AtlasPage("");
        atlas.getPages().add(page);
        page->width=src.page_width;
        page->height=src.page_height;
    }
    r->setPage(page);
    r->setName(src.name);
    r->setIndex(region);
    r->setX(src.x); r->setY(src.y);
    r->setRegionWidth(w); r->setRegionHeight(h);
    r->setPackedWidth(w); r->setPackedHeight(h);
    r->setOriginalWidth(src.original_width); r->setOriginalHeight(src.original_height);
    r->setOffsetX(float(src.offset_x)); r->setOffsetY(float(src.offset_y));
    r->setDegrees(src.degrees); r->setRotate(src.degrees==90);
    r->setU(u); r->setV(v); r->setU2(u2); r->setV2(v2);
#else
    r->name = String(src.name);
    // The local region ID addresses both the page and the isolated mip chain. No texture handles live in the runtime.
    r->index = region;
    r->x = src.x; r->y = src.y;
    r->width = src.width; r->height = src.height;
    r->originalWidth = src.original_width; r->originalHeight = src.original_height;
    r->offsetX = float(src.offset_x); r->offsetY = float(src.offset_y);
#if SAE_VERSION >= 38
    r->degrees = src.degrees;
#endif
#if SAE_VERSION <= 38
    r->rotate = src.degrees == 90;
#endif
    r->u=u; r->v=v; r->u2=u2; r->v2=v2;
#endif
}

void Loader::require(const String& path) {
    if (atlas.findRegion(path)) return;
    // Keep the skeleton and non-image attachments inspectable. Page -1 never draws.
    missing.insert(path.buffer() ? path.buffer() : "");
    insert({path.buffer(),-1,1,1,0,0,1,1,1,1,0,0,0});
}

#if SAE_VERSION >= 41
void Loader::require(const String& path,Sequence* seq) {
    if (!seq) return require(path);
    size_t count = seq->getRegions().size();
    if (!count) throw std::runtime_error(sae::tr("序列帧为空","Empty image sequence"));
    for (size_t i=0;i<count;++i) require(seq->getPath(path,int(i)));
}
#if SAE_VERSION >= 43
RegionAttachment* Loader::newRegionAttachment(Skin& skin,const String& placeholder,const String& name,const String& path,Sequence* seq) {
    require(path,seq);
    return AtlasAttachmentLoader::newRegionAttachment(skin,placeholder,name,path,seq);
}
MeshAttachment* Loader::newMeshAttachment(Skin& skin,const String& placeholder,const String& name,const String& path,Sequence* seq) {
    require(path,seq);
    return AtlasAttachmentLoader::newMeshAttachment(skin,placeholder,name,path,seq);
}
#else
RegionAttachment* Loader::newRegionAttachment(Skin& skin,const String& name,const String& path,Sequence* seq) {
    require(path,seq);
    return AtlasAttachmentLoader::newRegionAttachment(skin,name,path,seq);
}
MeshAttachment* Loader::newMeshAttachment(Skin& skin,const String& name,const String& path,Sequence* seq) {
    require(path,seq);
    return AtlasAttachmentLoader::newMeshAttachment(skin,name,path,seq);
}
#endif
#else
RegionAttachment* Loader::newRegionAttachment(Skin& skin,const String& name,const String& path) {
    require(path);
    return AtlasAttachmentLoader::newRegionAttachment(skin,name,path);
}
MeshAttachment* Loader::newMeshAttachment(Skin& skin,const String& name,const String& path) {
    require(path);
    return AtlasAttachmentLoader::newMeshAttachment(skin,name,path);
}
#endif
}

void adapter::Runtime::load(const SaInput& input) {
    for (uint32_t i=0;i<input.region_count;++i) {
        auto r=drawing.addRegion(input.regions[i]);
        loader.insert(r,r.missing?-1:int(i));
    }
#if SAE_VERSION >= 43
    auto& source=loader;
#else
    auto* source=&loader;
#endif
    if (input.binary) {
        SkeletonBinary reader(source);
#if SAE_VERSION >= 50
        // Probe already routes by major.minor; upstream 5.0 requires a trailing dot ("5.0.").
        reader.setVersionCheck(false);
#endif
        data.reset(reader.readSkeletonData(input.bytes,input.size));
        if (!data) throw std::runtime_error(reader.getError().buffer());
    } else {
        SkeletonJson reader(source);
#if SAE_VERSION >= 50
        reader.setVersionCheck(false);
#endif
        data.reset(reader.readSkeletonData(reinterpret_cast<const char*>(input.bytes)));
        if (!data) throw std::runtime_error(reader.getError().buffer());
    }
    if (!data->getBones().size()) throw std::runtime_error(sae::tr("缺少根骨骼","Missing root bone"));
    describe();
#if SAE_VERSION >= 43
    skeleton = std::make_unique<Skeleton>(*data);
    stateData = std::make_unique<AnimationStateData>(*data);
    state = std::make_unique<AnimationState>(*stateData);
#else
    skeleton = std::make_unique<Skeleton>(data.get());
    stateData = std::make_unique<AnimationStateData>(data.get());
    state = std::make_unique<AnimationState>(stateData.get());
#endif
}

namespace adapter {
template<class T> static bool missingImage(T* attachment) {
#if SAE_VERSION >= 41
#if SAE_VERSION >= 43
    auto* sequence=&attachment->getSequence();
#else
    auto* sequence=attachment->getSequence();
    if (!sequence) return page(attachment)<0;
#endif
    auto& regions=sequence->getRegions();
    for (size_t i=0;i<regions.size();++i) {
        auto* r=static_cast<AtlasRegion*>(regions[i]);
#if SAE_VERSION >= 43
        if (!r || r->getIndex()<0) return true;
#else
        if (!r || r->index<0) return true;
#endif
    }
    return false;
#else
    return page(attachment)<0;
#endif
}
}

void adapter::Runtime::describe() {
    auto folder=data->getAudioPath().buffer();
    if (folder && *folder) items.push_back({SA_AUDIO_DIRECTORY,-1,folder});
    auto& animations = data->getAnimations();
    for (size_t i=0;i<animations.size();++i) {
        auto* a=animations[i];
        items.push_back({SA_ACTION,-1,a->getName().buffer(),a->getDuration()});
        auto& timelines=a->getTimelines();
        for (size_t j=0;j<timelines.size();++j) {
            auto* t=timelines[j];
            if (!t->getRTTI().isExactly(EventTimeline::rtti)) continue;
            auto& events=static_cast<EventTimeline*>(t)->getEvents();
            for (size_t k=0;k<events.size();++k) {
                auto& e=*events[k];
                // 3.7 exposes this getter only on non-const EventData.
                auto audio=const_cast<EventData&>(e.getData()).getAudioPath().buffer();
                items.push_back({SA_EVENT,int(i),e.getData().getName().buffer(),e.getTime(),0,
#if SAE_VERSION >= 43
                    {e.getInt(),e.getFloat(),e.getString().buffer(),audio,
#else
                    {e.getIntValue(),e.getFloatValue(),e.getStringValue().buffer(),audio,
#endif
                     audio && *audio?e.getVolume():0,audio && *audio?e.getBalance():0}});
            }
        }
    }
    auto& bones = data->getBones();
    for (size_t i=0;i<bones.size();++i) {
        auto* b=bones[i];
        auto& c=b->getColor();
        auto byte=[](float v){ return uint32_t(v*255+.5f); };
        uint32_t rgba=byte(c.r)<<24 | byte(c.g)<<16 | byte(c.b)<<8 | byte(c.a);
        items.push_back({SA_BONE,b->getParent()?b->getParent()->getIndex():-1,b->getName().buffer(),b->getLength(),rgba});
    }
    auto driven=[&](auto& list) {
        for (size_t n=0;n<list.size();++n) items.push_back({SA_CONSTRAINT_BONE,list[n]->getIndex()});
    };
#if SAE_VERSION >= 43
    auto& constraints=data->getConstraints();
    for (size_t i=0;i<constraints.size();++i) {
        auto* c=constraints[i];
        const auto& type=c->getRTTI();
        int kind, parent=-1;
        float value=0;
        if (type.isExactly(IkConstraintData::rtti)) {
            kind=SA_IK;
            parent=static_cast<IkConstraintData*>(c)->getTarget().getIndex();
            ikIndices.push_back(i);
        } else if (type.isExactly(TransformConstraintData::rtti)) {
            kind=SA_TRANSFORM_CONSTRAINT;
            transformIndices.push_back(i);
        } else if (type.isExactly(PathConstraintData::rtti)) {
            kind=SA_PATH_CONSTRAINT;
            parent=static_cast<PathConstraintData*>(c)->getSlot().getIndex();
            pathIndices.push_back(i);
        } else if (type.isExactly(SliderData::rtti)) {
            auto* sl=static_cast<SliderData*>(c);
            kind=SA_SLIDER;
            value=sl->getAnimation().getDuration();
            parent=sl->getBone()?1:0;
#if SAE_VERSION >= 50
            if (sl->getVertexSource()) parent=1;
#endif
            sliderIndices.push_back(i);
        } else if (type.isExactly(PhysicsConstraintData::rtti)) {
            kind=SA_PHYSICS;
            value=static_cast<PhysicsConstraintData*>(c)->getStep();
            if (!(value>0) || !std::isfinite(value)) throw std::runtime_error(sae::tr("物理频率无效","Invalid physics frequency"));
        } else continue;
        items.push_back({kind,parent,c->getName().buffer(),value});
        switch (kind) {
        case SA_IK: driven(static_cast<IkConstraintData*>(c)->getBones());break;
        case SA_TRANSFORM_CONSTRAINT: driven(static_cast<TransformConstraintData*>(c)->getBones());break;
        case SA_PATH_CONSTRAINT: driven(static_cast<PathConstraintData*>(c)->getBones());break;
        case SA_PHYSICS: items.push_back({SA_CONSTRAINT_BONE,static_cast<PhysicsConstraintData*>(c)->getBone().getIndex()});break;
        case SA_SLIDER: {
            auto& timelines=static_cast<SliderData*>(c)->getAnimation().getTimelines();
            std::set<int> indices;
            for (size_t j=0;j<timelines.size();++j)
                if (auto* t=dynamic_cast<BoneTimeline*>(timelines[j])) indices.insert(t->getBoneIndex());
            for (int index:indices) items.push_back({SA_CONSTRAINT_BONE,index});
            break;
        }
        }
    }
#else
    auto& iks=data->getIkConstraints();
    for (size_t i=0;i<iks.size();++i) {
        auto* target=iks[i]->getTarget();
        items.push_back({SA_IK,target?target->getIndex():-1,iks[i]->getName().buffer(),0});
        driven(iks[i]->getBones());
    }
    auto constraints=[&](SaItemKind kind,auto& list,auto target) {
        for (size_t i=0;i<list.size();++i) {
            items.push_back({kind,target(list[i]),list[i]->getName().buffer(),0});
            driven(list[i]->getBones());
        }
    };
    constraints(SA_TRANSFORM_CONSTRAINT,data->getTransformConstraints(),[](auto*){return -1;});
    constraints(SA_PATH_CONSTRAINT,data->getPathConstraints(),[](auto* c){auto* t=c->getTarget();return t?t->getIndex():-1;});
#endif
    auto& events=data->getEvents();
    for (size_t i=0;i<events.size();++i) items.push_back({SA_EVENT_DEFINITION,-1,events[i]->getName().buffer(),0});
    auto& slots = data->getSlots();
    for (size_t i=0;i<slots.size();++i) {
        auto* s=slots[i];
#if SAE_VERSION == 50
        float mode=float(blendMode(s->getSetupPose().getBlendMode()));
#else
        float mode=float(s->getBlendMode());
#endif
#if SAE_VERSION >= 43
        bool visible=s->getVisible();
#elif SAE_VERSION == 42
        bool visible=s->isVisible();
#else
        bool visible=true;
#endif
        items.push_back({visible?SA_SLOT:SA_SLOT_HIDDEN,s->getBoneData().getIndex(),s->getName().buffer(),mode});
    }
    std::set<std::pair<size_t,std::string>> known;
    auto& all = data->getSkins();
    for (size_t i=0;i<all.size();++i) {
        items.push_back({SA_SKIN,-1,all[i]->getName().buffer(),0});
#if SAE_VERSION == 50
        auto& entries=all[i]->getAttachments();
        for (size_t j=0;j<entries.size();++j) {
            auto* a=entries[j]->getAttachment();
            auto slot=entries[j]->getSlotIndex();
            auto& key=entries[j]->getPlaceholder();
#else
        auto entries=all[i]->getAttachments();
        while (entries.hasNext()) {
            auto& e=entries.next();
            auto* a=e._attachment;
            auto slot=e._slotIndex;
#if SAE_VERSION == 43
            auto& key=e._placeholder;
#else
            auto& key=e._name;
#endif
#endif
            if (!a) continue;
            if (a->getRTTI().isExactly(PointAttachment::rtti) &&
                known.emplace(slot,key.buffer()).second) {
                items.push_back({SA_POINT,int(slot),key.buffer(),0});
                points.push_back({int(slot),key});
            } else if (a->getRTTI().isExactly(PathAttachment::rtti)) {
                items.push_back({SA_PATH_ATTACHMENT,int(slot),key.buffer(),0});
            } else if (a->getRTTI().isExactly(ClippingAttachment::rtti)) {
                auto* end=static_cast<ClippingAttachment*>(a)->getEndSlot();
                items.push_back({SA_CLIP,int(slot),key.buffer(),end?float(end->getIndex()):-1.f});
            } else if (a->getRTTI().isExactly(RegionAttachment::rtti)) {
                if (missingImage(static_cast<RegionAttachment*>(a)))
                    items.push_back({SA_MISSING_SLOT,int(slot),key.buffer(),0});
            } else if (a->getRTTI().isExactly(MeshAttachment::rtti)) {
                auto& mesh=*static_cast<MeshAttachment*>(a);
                if (missingImage(&mesh)) items.push_back({SA_MISSING_SLOT,int(slot),key.buffer(),0});
                auto& triangles=mesh.getTriangles();
                for (size_t k=0;k<triangles.size();++k)
                    if (triangles[k]>=mesh.getWorldVerticesLength()/2) throw std::runtime_error(sae::tr("网格索引越界","Mesh index out of range"));
            }
        }
    }
#if SAE_VERSION == 42
    auto& physics=data->getPhysicsConstraints();
    for (size_t i=0;i<physics.size();++i) {
        auto* p=physics[i];
        if (!(p->getStep()>0) || !std::isfinite(p->getStep())) throw std::runtime_error(sae::tr("物理频率无效","Invalid physics frequency"));
        items.push_back({SA_PHYSICS,-1,p->getName().buffer(),p->getStep()});
        items.push_back({SA_CONSTRAINT_BONE,p->getBone()->getIndex()});
    }
#endif
    for (const auto& name : loader.missing) items.push_back({SA_MISSING,-1,name.c_str(),0});
}
