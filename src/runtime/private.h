#pragma once
#include "frame.h"
#include "attachment.h"
#include <spine/spine.h>
#include <spine/AtlasAttachmentLoader.h>
#include <spine/EventTimeline.h>
#if SAE_VERSION >= 41
#include <spine/Sequence.h>
#endif
#if SAE_VERSION >= 43
#include <spine/Slider.h>
#endif
#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace adapter {
#if SAE_VERSION >= 43
template<class T> using Buffer = spine::Array<T>;
#else
template<class T> using Buffer = spine::Vector<T>;
#endif
#if SAE_VERSION == 50
int blendMode(spine::BlendMode);
#endif
#if SAE_VERSION < 43
template<class AttachmentType>
static int page(AttachmentType* a) {
#if SAE_VERSION >= 41
    auto* r = static_cast<spine::AtlasRegion*>(a->getRegion());
#else
    auto* r = static_cast<spine::AtlasRegion*>(a->getRendererObject());
#endif
    return r ? r->index : -1;
}
#endif
struct Point { int slot; spine::String name; };

class Loader final : public spine::AtlasAttachmentLoader {
public:
    explicit Loader(spine::Atlas& atlas);
    void insert(const SaRegion&,int region=-1);
    std::set<std::string> missing;
#if SAE_VERSION >= 43
    spine::RegionAttachment* newRegionAttachment(spine::Skin&,const spine::String&,const spine::String&,const spine::String&,spine::Sequence*) override;
    spine::MeshAttachment* newMeshAttachment(spine::Skin&,const spine::String&,const spine::String&,const spine::String&,spine::Sequence*) override;
#elif SAE_VERSION >= 41
    spine::RegionAttachment* newRegionAttachment(spine::Skin&,const spine::String&,const spine::String&,spine::Sequence*) override;
    spine::MeshAttachment* newMeshAttachment(spine::Skin&,const spine::String&,const spine::String&,spine::Sequence*) override;
#else
    spine::RegionAttachment* newRegionAttachment(spine::Skin&,const spine::String&,const spine::String&) override;
    spine::MeshAttachment* newMeshAttachment(spine::Skin&,const spine::String&,const spine::String&) override;
#endif
private:
    spine::Atlas& atlas;
#if SAE_VERSION >= 43
    std::map<int,spine::AtlasPage*> pages;
#endif
    void require(const spine::String&);
#if SAE_VERSION >= 41
    void require(const spine::String&,spine::Sequence*);
#endif
};

struct Drawing : FrameBuffers {
    spine::SkeletonClipping clip;
    Buffer<float> xy, uncroppedUV;
    Buffer<unsigned short> quad, replacementIndices;
#if SAE_VERSION == 50
    struct Membership { spine::GroupData* data; unsigned group; };
    std::vector<Membership> active;
    std::vector<bool> backdrop;
    void prepareGroups(spine::Skeleton&);
    SaGroup layer(spine::Skeleton&,spine::Slot&,spine::Attachment&,SaColor,SaColor);
#endif
    Drawing();
    void emit(spine::Skeleton&, const std::vector<Point>&, const SaSample&, const std::vector<uint8_t>& hidden, SaFrame&);
private:
    void append(spine::Skeleton&, spine::Slot&, spine::Attachment&, int order,bool meshGuides,bool preview,const SaSample&);
};

#if SAE_VERSION >= 42
struct Motion {
    float ux,uy,cx,cy,tx,ty,x,vx,y,vy,angle,spin,scale,stretch,remaining,last;
    bool reset;
#if SAE_VERSION >= 43
    float xLag,yLag,rotateLag,scaleLag;
#endif
};
struct Snapshots {
    std::map<int,std::vector<Motion>> saved;
    static void prepare(spine::Skeleton&,float priorClock,bool continuous,float step);
    void save(int tick,spine::Skeleton&);
    int restore(int tick,spine::Skeleton&);
};
#endif

// Lifetime order matters. Skeleton and composite skin must die before SkeletonData and atlas.
struct Runtime : SaRuntime {
#if SAE_VERSION == 37
    spine::Atlas atlas{"",0,"",nullptr};
#else
    spine::Atlas atlas{"",0,"",nullptr,false};
#endif
    adapter::Loader loader{atlas};
    std::unique_ptr<spine::SkeletonData> data;
    std::unique_ptr<spine::Skin> combined;
    std::unique_ptr<spine::Skeleton> skeleton;
    std::unique_ptr<spine::AnimationStateData> stateData;
    std::unique_ptr<spine::AnimationState> state;
    std::vector<SaItem> items;
    std::vector<adapter::Point> points;
    std::vector<int> skins;
    std::vector<uint8_t> hidden, dirtyBones;
    std::vector<PostIk> postIks;
    std::vector<SaBoneControl> postBones;
#if SAE_VERSION >= 43
    std::vector<size_t> ikIndices, sliderIndices, pathIndices, transformIndices;
#endif
    uint64_t revision = 0;
    adapter::Drawing drawing;
#if SAE_VERSION >= 42
    adapter::Snapshots snapshots;
#endif
    void load(const SaInput&);
    void describe();
    void sample(const SaSample&,SaFrame&);
    void pose(const SaSample&,double time,double previous);
    void applyControls(const SaSample&,double time);
    void applyPostBones();
    void setSkins(const int32_t* ids,uint32_t count,bool dynamic);
    void applySkins(const SaSample&,double time);
};
}
