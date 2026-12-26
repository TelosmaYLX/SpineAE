#pragma once
#include "frame.h"
#include "attachment.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <set>
#include <string>
#include <prefix.h>
#include <spine/spine.h>
#include <spine/extension.h>
#if SAE_VERSION == 36
#include <spine/SkeletonClipping.h>
#include <spine/PointAttachment.h>
#endif

namespace adapter {
// All C objects, including partially loaded graphs, belong to the instance heap.
struct Runtime : SaRuntime, FrameBuffers {
    bool binary=false;
    spAtlas atlas{};
    spSkeletonData* data=nullptr;
    spSkeleton* skeleton=nullptr;
    spAnimationState* state=nullptr;
    spSkin* combined=nullptr;
#if SAE_VERSION == 36
    spSkeletonClipping* clip=nullptr;
#endif
    std::vector<int> skins;
    std::vector<uint8_t> hidden, dirtyBones;
    std::vector<PostIk> postIks;
    std::vector<SaBoneControl> postBones;
    std::set<std::string> missing;
    std::vector<SaItem> items;
    std::vector<std::pair<int,const char*>> refs;
    std::vector<float> xy,previousDeform;
    spAtlasRegion* insert(const SaRegion&,int region=-1);
    void load(const SaInput&);
    void describe();
    void setSkins(const int32_t* ids,uint32_t count);
    void applyControls(const SaSample&);
    void applyPostBones();
    void sample(const SaSample&,SaFrame&);
    void compute(spVertexAttachment*,spSlot*);
    void append(spSlot*,spAttachment*,int,bool meshGuides,bool preview,const SaSample&);
    void emit(const SaSample&,SaFrame&);
};
}
