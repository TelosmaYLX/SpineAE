#pragma once
#include "shared/host.h"
#include "model/picker.h"
#include <AE_EffectUI.h>
#include <memory>
#include <AE_ComputeCacheSuite.h>

namespace sae::ae::effect {
#ifdef SAE_GPU_ENABLED
void gpuSetup(PF_InData&,PF_OutData&,PF_GPUDeviceSetupExtra&);
void gpuSetdown(PF_InData&,PF_GPUDeviceSetdownExtra&);
void gpuRender(PF_InData&,PF_SmartRenderExtra&);
#endif
void setup(PF_InData&,PF_OutData&,bool view);
void pickerEvent(PF_InData&,PF_OutData&,PF_ParamDef**,PF_EventExtra&);
struct Guides {
    struct Label { std::string name; Vec2 center; };
    struct Mesh {
        std::vector<Vec2> vertices;
        std::vector<std::array<uint32_t,2>> boundary,interior,manual;
    } mesh,preview;
    std::vector<Handle> handles;
    std::vector<Label> names;
    std::vector<std::array<Vec2,2>> edges;
    struct Path {
        uint32_t rgba;
        std::vector<std::array<Vec2,4>> curves;
    };
    std::vector<Path> paths;
    std::array<Vec2,3> reference{};
};
Guides buildGuides(const Rig&,const Binding&,const SaFrame&,const Transform&,unsigned flags,const std::vector<std::string>& slots={},
                   const std::string& hoverSlot={});
// One layer-space sample per viewer. Pan and zoom only change the projection.
struct ViewKey {
    AEGP_TimeStamp stamp;
    A_long time,step;
    A_u_long scale;
    A_long width,height;
    std::weak_ptr<const Source> source;
    uint64_t preview;
    unsigned flags;
    std::vector<std::string> slots;
    std::string hoverSlot;
    bool operator==(const ViewKey&) const;
};
template<class T> struct ViewCache {
    std::optional<ViewKey> key;
    T value;
    template<class Sample> void update(std::optional<ViewKey> next,Sample sample) {
        if (next && key==next) return;
        key.reset();
        value=sample();
        key=std::move(next);
    }
};
void poseGuides(PF_InData&,ViewCache<Guides>&,unsigned flags,const std::vector<std::string>& slots,const std::string& hoverSlot);
void update(PF_InData&,PF_ParamDef**);
void changed(PF_InData&,PF_ParamDef**,Param id);
struct Pose {
    Transform matrix;
    std::vector<SaVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<SaDraw> draws;
    std::vector<SaGroup> groups;
    std::vector<int32_t> order;
    Pose()=default;
    Pose(const SaFrame&,const Transform&);
    SaFrame view() const;
};
struct SlotProbe {
    std::shared_ptr<const Source> source;
    Pose pose;
    Filter filter=Filter::linear;
    std::vector<int> replacedSlots;
    std::string at(Vec2 layerPoint) const;
};
void slotProbe(PF_InData&,ViewCache<SlotProbe>&);
struct Geometry {
    Bounds bounds;
    Projected pose;
    Geometry(const SaFrame& frame,const Transform& matrix):pose(frame,matrix) {}
    std::vector<AEGP_GUID> draws;
    size_t bytes() const;
};
struct LayerCheckout {
    int slot=-1;
    int checkoutId=0;
    float refWidth=0,refHeight=0;
    bool empty=false;
};
struct Frame {
    std::shared_ptr<Source> source;
    std::shared_ptr<const Asset> converted;
    const Asset& textures() const { return converted?*converted:source->asset(); }
    std::shared_ptr<Geometry> geometry;
    std::optional<AEGP_GUID> cacheKey;
    Options options;
    Bounds coverage;
    PF_LRect bounds{},result{};
    uint64_t revision=0,generation=0;
    bool managed=false;
    bool transient=false;
    std::vector<LayerCheckout> checkedOut;
    std::vector<SaTexturePlacement> placements;
    bool retainPixels() const;
};
// SmartFX callback failures (including cancellation) must reach AE unchanged.
struct CheckoutError { PF_Err code; };
inline void checkCheckout(PF_Err err) {
    if (err) throw CheckoutError{err};
}
class LayerInputs {
    PF_ProgPtr ref;
    PF_SmartRenderExtra& extra;
    std::vector<int> ids;
public:
    std::vector<SlotTexture> replacements;
    std::vector<PageView> pages;
    LayerInputs(PF_ProgPtr ref,PF_SmartRenderExtra& extra):ref(ref),extra(extra) {}
    LayerInputs(const LayerInputs&)=delete;
    ~LayerInputs();
    void read(const Frame&,const PF_WorldSuite2*,const PF_GPUDeviceSuite1* gpu=nullptr);
    PF_EffectWorld* output() const;
};
void registerCache(SPBasicSuite*,bool setup);
void drawCached(SPBasicSuite*,const Frame&,Surface,int x,int y);
void readProjectMedia(SPBasicSuite*);
void observeProject(SPBasicSuite*);
void preRender(PF_InData&,PF_PreRenderExtra&,bool view);
void smartRender(PF_InData&,PF_SmartRenderExtra&);
void classic(PF_InData&,PF_LayerDef&,bool view);
Plan prepare(const Frame&,int width,int height,int x,int y,const std::vector<SlotTexture>& replacements={});
void draw(const Frame&,Surface,int x,int y,const std::vector<SlotTexture>& replacements={},const std::vector<PageView>& external={});
}
