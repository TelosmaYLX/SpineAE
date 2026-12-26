#include "sae/language.h"
#include "private.h"

using namespace spine;
namespace adapter {
Drawing::Drawing() {
    for (auto i : {0,1,2,2,3,0}) quad.add(static_cast<unsigned short>(i));
}

static SaMatrix world(Bone& bone) {
#if SAE_VERSION >= 43
    auto& pose=bone.getAppliedPose();
#else
    auto& pose=bone;
#endif
    return {pose.getWorldX(),pose.getWorldY(),pose.getA(),pose.getB(),pose.getC(),pose.getD(),bone.isActive()};
}

static SaMatrix locate(Skeleton& skeleton,const Point& point) {
    auto* a = skeleton.getAttachment(point.slot,point.name);
    if (!a || !a->getRTTI().isExactly(PointAttachment::rtti)) return {};
    auto* p = static_cast<PointAttachment*>(a);
    auto& bone = skeleton.getSlots()[point.slot]->getBone();
    auto m = world(bone);
#if SAE_VERSION >= 43
    p->computeWorldPosition(bone.getAppliedPose(),m.x,m.y);
#else
    p->computeWorldPosition(bone,m.x,m.y);
#endif
    float radians = p->getRotation() * 0.0174532925199433f;
    float x = std::cos(radians), y = std::sin(radians);
    return {m.x,m.y,m.a*x+m.b*y,-m.a*y+m.b*x,m.c*x+m.d*y,-m.c*y+m.d*x,m.active};
}

#if SAE_VERSION >= 43
static int resolve(Sequence& seq, Slot& slot, Buffer<float>*& uv) {
    int index=seq.resolveIndex(slot.getAppliedPose());
    uv=&seq.getUVs(index);
    auto* region=static_cast<AtlasRegion*>(seq.getRegion(index));
    return region?region->getIndex():-1;
}
#endif

static auto& slotPose(Slot& slot) {
#if SAE_VERSION >= 43
    return slot.getAppliedPose();
#else
    return slot;
#endif
}

static void compute(Skeleton& skeleton, Slot& slot, VertexAttachment& a, Buffer<float>& xy) {
    xy.setSize(a.getWorldVerticesLength(),0);
#if SAE_VERSION >= 43
    a.computeWorldVertices(skeleton,slot,0,xy.size(),xy.buffer(),0,2);
#else
    a.computeWorldVertices(slot,0,xy.size(),xy.buffer(),0,2);
#endif
}

static bool drawable(Attachment* a) {
    return a && (a->getRTTI().isExactly(RegionAttachment::rtti) || a->getRTTI().isExactly(MeshAttachment::rtti));
}

static Attachment* previewAttachment(Skeleton& skeleton,SlotData& slot) {
    int index=slot.getIndex();
    auto& setup=slot.getAttachmentName();
    if (setup.length()) {
        if (auto* a=skeleton.getAttachment(index,setup);drawable(a)) return a;
    }
#if SAE_VERSION >= 43
    auto* base=skeleton.getData().getDefaultSkin();
#else
    auto* base=skeleton.getData()->getDefaultSkin();
#endif
    for (auto* skin:{skeleton.getSkin(),base}) {
        if (!skin) continue;
        Buffer<Attachment*> candidates;
        skin->findAttachmentsForSlot(index,candidates);
        for (size_t i=0;i<candidates.size();++i) {
            auto* a=candidates[i];
            if (drawable(a)) return a;
        }
    }
    return nullptr;
}

void Drawing::append(Skeleton& skeleton,Slot& slot,Attachment& attachment,int position,bool meshGuides,bool preview,const SaSample& sample) {
    int slotIndex=slot.getData().getIndex();
    auto t=placementFor(sample,slotIndex);
    bool uncropped=t && t->mode!=SA_TRIMMED;
    Buffer<float>* uv;
    Buffer<unsigned short>* triangles;
    Color* color;
    int texture;
    bool isRegion=false;
    if (attachment.getRTTI().isExactly(RegionAttachment::rtti)) {
        isRegion=true;
        auto* region = static_cast<RegionAttachment*>(&attachment);
        xy.setSize(8,0);
#if SAE_VERSION >= 43
        region->computeWorldVertices(slot,region->getOffsets(slotPose(slot)),xy,0,2);
        texture=resolve(region->getSequence(),slot,uv);
#else
#if SAE_VERSION >= 41
        region->computeWorldVertices(slot,xy,0,2);
#else
        region->computeWorldVertices(slot.getBone(),xy,0,2);
#endif
        uv=&region->getUVs();
        texture=page(region);
#endif
        if (uncropped && texture>=0) {
            auto m=world(slot.getBone());
            uncroppedUV.setSize(8,0);
            computeUncroppedQuad(region->getX(),region->getY(),region->getScaleX(),region->getScaleY(),
                                 region->getRotation(),region->getWidth(),region->getHeight(),
                                 m.x,m.y,m.a,m.b,m.c,m.d,xy.buffer(),uncroppedUV.buffer(),false);
            uv=&uncroppedUV;
        }
        triangles=&quad;
        color=&region->getColor();
    } else if (attachment.getRTTI().isExactly(MeshAttachment::rtti)) {
        auto* mesh = static_cast<MeshAttachment*>(&attachment);
        compute(skeleton,slot,*mesh,xy);
#if SAE_VERSION >= 43
        texture=resolve(mesh->getSequence(),slot,uv);
#else
        uv=&mesh->getUVs();
        texture=page(mesh);
#endif
        triangles=&mesh->getTriangles();
        color=&mesh->getColor();
    } else return;
    if (texture<0 || (!preview && !color->a) || !triangles->size()) return;
    if (xy.size()!=uv->size() || triangles->size()%3) throw std::runtime_error(sae::tr("附件顶点数据无效","Invalid attachment vertices"));
    auto& reg=regions.at(texture);
    bool localUV=isRegion && uncropped;
    if (reg.halfTurn && !localUV) {
        uncroppedUV.setSize(uv->size(),0);
        reg.turn(uv->buffer(),uncroppedUV.buffer(),uv->size());
        uv=&uncroppedUV;
    }
    SaUvMap uvMap=localUV?reg.identity():reg.map;
    if (t) {
        ReplacementMesh mesh;
        if (mesh.build(*t,uvMap,xy.buffer(),uv->buffer(),xy.size(),triangles->buffer(),triangles->size())) {
            if (mesh.indices.empty()) return;
            auto copy=[](auto& dst,const auto& src) {
                dst.setSize(src.size(),0);
                std::copy(src.begin(),src.end(),dst.buffer());
            };
            copy(xy,mesh.xy);
            copy(uncroppedUV,mesh.uv);
            copy(replacementIndices,mesh.indices);
            uv=&uncroppedUV;
            triangles=&replacementIndices;
            meshGuides=false;
        }
    }
    auto* coords = &xy;
    if (clip.isClipping()) {
        clip.clipTriangles(xy,*triangles,*uv,2);
        coords=&clip.getClippedVertices();
        uv=&clip.getClippedUVs();
        triangles=&clip.getClippedTriangles();
    }
    if (!triangles->size()) return;
    auto& c=slotPose(slot).getColor();
    auto& data=slot.getData();
    SaColor light{c.r*color->r,c.g*color->g,c.b*color->b,c.a*color->a};
    SaColor dark{};
    if (slotPose(slot).hasDarkColor()) {
        auto& d=slotPose(slot).getDarkColor();
        dark={d.r,d.g,d.b,1};
    }
#if SAE_VERSION == 50
    if (!preview && slot.isHidden()) return;
    auto paint=layer(skeleton,slot,attachment,light,dark);
    if (!preview && paint.blend==SA_HIDDEN) return;
    int mode=paint.blend;
    light=paint.light;
    dark=paint.dark;
#else
    int mode=int(data.getBlendMode());
#endif
    addDraw(coords->buffer(),coords->size(),uv->buffer(),triangles->buffer(),triangles->size(),
            texture,data.getIndex(),position,mode,light,dark,uvMap);
#if SAE_VERSION == 50
    draws.back().group=paint.parent;
    draws.back().amount=paint.amount;
#endif
    if (meshGuides && attachment.getRTTI().isExactly(MeshAttachment::rtti)) {
        auto* mesh=static_cast<MeshAttachment*>(&attachment);
#if SAE_VERSION >= 43
        auto* parent=mesh->getSourceMesh();
#else
        auto* parent=mesh->getParentMesh();
#endif
        auto& authored=(parent?parent:mesh)->getEdges();
        addMeshEdges(authored.buffer(),authored.size(),xy.size());
    }
}

void Drawing::emit(Skeleton& skeleton,const std::vector<Point>& refs,const SaSample& sample,
                   const std::vector<uint8_t>& hidden,SaFrame& frame) {
    reset();
    auto mode=SaSampleMode(sample.draw);
    bool bake=mode==SA_OUTLINES;
    bool guides=mode==SA_GUIDES || mode==SA_MESH_GUIDES;
    bool geometry=mode==SA_DRAW || mode==SA_MESH_GUIDES;
#if SAE_VERSION == 50
    if (geometry) prepareGroups(skeleton);
#endif
    if (guides) {
#if SAE_VERSION >= 43
        auto& constraints=skeleton.getConstraints();
        for (size_t i=0;i<constraints.size();++i) {
            if (!constraints[i]->getRTTI().isExactly(PathConstraint::rtti)) continue;
            auto* path=static_cast<PathConstraint*>(constraints[i]);
            auto& slot=path->getSlot();
#else
        auto& constraints=skeleton.getPathConstraints();
        for (size_t i=0;i<constraints.size();++i) {
            auto* path=constraints[i];
            auto& slot=*path->getTarget();
#endif
            if (path->saeCount) maskGuide(slot.getData().getIndex(),path->saeWorld().buffer(),path->saeCount);
        }
    }
    auto& all=skeleton.getBones();
    for (size_t i=0;i<all.size();++i) bones.push_back(world(*all[i]));
    for (auto& ref : refs) points.push_back(locate(skeleton,ref));
#if SAE_VERSION >= 43
    auto& slots=skeleton.getDrawOrder().getAppliedPose();
#else
    auto& slots=skeleton.getDrawOrder();
#endif
    order.resize(slots.size());
    clip.clipEnd();
    for (size_t i=0;i<slots.size();++i) {
        auto& slot=*slots[i];
        int slotIndex=slot.getData().getIndex();
        order[slotIndex]=int(i);
        if (mode==SA_POSE) continue;
        bool hide=size_t(slotIndex)<hidden.size() && hidden[size_t(slotIndex)];
        bool preview=mode==SA_MESH_GUIDES && sample.preview_slot==slotIndex+1;
        auto* attachment=slotPose(slot).getAttachment();
        if (preview && !attachment) attachment=previewAttachment(skeleton,slot.getData());
        if (hide && !(preview && drawable(attachment))) attachment=nullptr;
        if (attachment && slot.getBone().isActive()) {
            if (attachment->getRTTI().isExactly(ClippingAttachment::rtti)) {
                auto* mask=static_cast<ClippingAttachment*>(attachment);
                if (guides || bake) {
                    compute(skeleton,slot,*mask,xy);
                    contour(xy.buffer(),xy.size(),slotIndex,bake?mask->getName().buffer():nullptr);
                }
#if SAE_VERSION >= 43
                else clip.clipStart(skeleton,slot,mask);
#else
                else clip.clipStart(slot,mask);
#endif
                continue;
            }
            if ((guides || bake) && attachment->getRTTI().isExactly(PathAttachment::rtti) && !masked(slotIndex)) {
                auto& path=*static_cast<PathAttachment*>(attachment);
                size_t n=path.getWorldVerticesLength()/2;
                if (n<3 || n%3) continue;
                compute(skeleton,slot,path,xy);
#if SAE_VERSION >= 43
                bool closed=path.getClosed();
#else
                bool closed=path.isClosed();
#endif
                const auto& c=path.getColor();
                auto byte=[](float v){ return uint32_t(v*255+.5f); };
                addPath(xy.buffer(),n,closed,byte(c.r)<<24 | byte(c.g)<<16 | byte(c.b)<<8 | byte(c.a),
                        slotIndex,bake?path.getName().buffer():nullptr);
            }
            if (geometry && (preview || slotPose(slot).getColor().a>0))
                append(skeleton,slot,*attachment,int(i),mode==SA_MESH_GUIDES,preview,sample);
        }
        // End slots can be transparent, hidden, or on the other side of a split.
        clip.clipEnd(slot);
    }
    clip.clipEnd();
    publish(frame);
}
}
