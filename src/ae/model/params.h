#pragma once
#include "model/binding.h"
#include <functional>

namespace sae::ae {
inline constexpr size_t driverSlots=12;
inline constexpr size_t boneDriverSlots=32;
inline constexpr size_t constraintSlots=8;
inline constexpr size_t textureReplaceSlots=8;
inline constexpr double maxMix=60;
// Disk IDs and master stream indices use Param, including group markers.
// Only the internal split effect compacts stream indices via viewIndex().
enum Param : int {
    Input, ConsoleButton, MasterButton, FileButton, Data, ActionId, ActionButton, Loop, Rate,
    SkinId,
    TrackGroup,
    T1Group, T1Enabled, T1Id, T1Button, T1Loop, T1Rate, T1Weight, T1Blend, T1End,
    T2Group, T2Enabled, T2Id, T2Button, T2Loop, T2Rate, T2Weight, T2Blend, T2End,
    T3Group, T3Enabled, T3Id, T3Button, T3Loop, T3Rate, T3Weight, T3Blend, T3End,
    T4Group, T4Enabled, T4Id, T4Button, T4Loop, T4Rate, T4Weight, T4Blend, T4End,
    T5Group, T5Enabled, T5Id, T5Button, T5Loop, T5Rate, T5Weight, T5Blend, T5End,
    TrackEnd,
    PositionGroup, X, Y, Scale, Rotation, Align, Expand, ResetTransform, PositionEnd,
    PhysicsGroup, Physics, MotionGroup, MotionEnabled, MoveInfluence, TurnInfluence, MotionEnd,
    Wind, Gravity, Warmup, PhysicsEnd,
    ControlGroup,
    BoneGroup, BoneSlot0, BoneMix0, BoneMode0, BoneSlotEnd0,
    BoneEnd=BoneSlot0+(BoneSlotEnd0-BoneSlot0+1)*boneDriverSlots,
    IkGroup, IkSlot0, IkMix0, IkMode0, IkSlotEnd0,
    IkEnd=IkSlot0+(IkSlotEnd0-IkSlot0+1)*driverSlots,
    SliderGroup, SliderSlot0, Slider0, SliderMix0, SliderMode0, SliderSlotEnd0,
    SliderEnd=SliderSlot0+(SliderSlotEnd0-SliderSlot0+1)*driverSlots,
    PathGroup, PathSlot0, PathMix0, PathWeightMode0, PathPosition0, PathSpacing0, PathMask0, PathSlotEnd0,
    PathEnd=PathSlot0+(PathSlotEnd0-PathSlot0+1)*constraintSlots,
    TransformGroup, TransformSlot0, TransformMix0, TransformWeightMode0, TransformSlotEnd0,
    TransformEnd=TransformSlot0+(TransformSlotEnd0-TransformSlot0+1)*constraintSlots,
    ControlEnd,
    RenderGroup, VisId, AA, Filtering, Premultiply, RenderEnd,
    GuideGroup, ShowBones, ShowNames, ShowClips, ShowPaths, ShowPoints, GuideEnd,
    WorldCenter, WorldX, WorldY,
    IkPos0, BonePos0=IkPos0+driverSlots, BoneX0, BoneY0,
    IkLayer=BonePos0+3*boneDriverSlots,
    BoneLayer=IkLayer+driverSlots,LinkFirstKey=BoneLayer+boneDriverSlots,
    LinkSwitches,LinkPose,LinkForces,LinkIds,LinkMotion,
    LinkRates1,LinkRates2,LinkWeights1,LinkWeights2,LinkIds123,LinkIds45,
    LinkKeys,LinkDriverKeys1,LinkDriverKeys2,LinkDriverKeys3,LinkDriverKeys4,LinkSummary,
    TextureGroup,
    TextureSlot0,
    TextureLayer0, TextureMode0,
    TextureX0, TextureY0, TextureScaleX0, TextureScaleY0,
    TextureRotation0, TextureAnchorX0, TextureAnchorY0,
    TextureSlotEnd0,
    TextureEnd=TextureSlot0+(TextureSlotEnd0-TextureSlot0+1)*textureReplaceSlots,
    Count=TextureEnd+1
};
struct DriverLayout {
    Param category,first,last;
    constexpr Param at(size_t slot,Param field) const { return Param(field+slot*(last-first+1)); }
    constexpr Param group(size_t slot) const { return at(slot,first); }
    constexpr Param end(size_t slot) const { return at(slot,last); }
};
inline constexpr DriverLayout boneLayout{BoneGroup,BoneSlot0,BoneSlotEnd0},
    ikLayout{IkGroup,IkSlot0,IkSlotEnd0},sliderLayout{SliderGroup,SliderSlot0,SliderSlotEnd0},
    pathLayout{PathGroup,PathSlot0,PathSlotEnd0},transformLayout{TransformGroup,TransformSlot0,TransformSlotEnd0};

// Group labels, visibility and split-layer links follow the same bound slots.
template<class Visit> void visitDriverGroups(const Binding& b,Visit visit) {
    for (auto& d:b.boneDrivers) if (size_t(d.slot)<boneDriverSlots) visit(boneLayout,d.slot,d.bone);
    for (auto& d:b.ikDrivers) if (size_t(d.slot)<driverSlots) visit(ikLayout,d.slot,d.constraint);
    for (auto& d:b.sliderDrivers) if (size_t(d.slot)<driverSlots) visit(sliderLayout,d.slot,d.constraint);
    for (auto& d:b.pathDrivers) if (size_t(d.slot)<constraintSlots) visit(pathLayout,d.slot,d.constraint);
    for (auto& d:b.transformDrivers) if (size_t(d.slot)<constraintSlots) visit(transformLayout,d.slot,d.constraint);
}
inline constexpr Param ikLayerParam(size_t slot) { return Param(IkLayer+slot); }
inline constexpr Param boneLayerParam(size_t slot) { return Param(BoneLayer+slot); }
inline constexpr Param ikMixParam(size_t slot) { return ikLayout.at(slot,IkMix0); }
inline constexpr Param ikModeParam(size_t slot) { return ikLayout.at(slot,IkMode0); }
inline constexpr Param sliderParam(size_t slot) { return sliderLayout.at(slot,Slider0); }
inline constexpr Param sliderMixParam(size_t slot) { return sliderLayout.at(slot,SliderMix0); }
inline constexpr Param sliderModeParam(size_t slot) { return sliderLayout.at(slot,SliderMode0); }
inline constexpr Param ikPosParam(size_t slot) { return Param(int(IkPos0)+int(slot)); }
inline constexpr Param boneMixParam(size_t slot) { return boneLayout.at(slot,BoneMix0); }
inline constexpr Param boneModeParam(size_t slot) { return boneLayout.at(slot,BoneMode0); }
inline constexpr Param bonePosParam(size_t slot) { return Param(BonePos0+slot*3); }
inline constexpr Param boneXParam(size_t slot) { return Param(BoneX0+slot*3); }
inline constexpr Param boneYParam(size_t slot) { return Param(BoneY0+slot*3); }
inline constexpr Param pathMixParam(size_t slot) { return pathLayout.at(slot,PathMix0); }
inline constexpr Param pathPositionParam(size_t slot) { return pathLayout.at(slot,PathPosition0); }
inline constexpr Param pathSpacingParam(size_t slot) { return pathLayout.at(slot,PathSpacing0); }
inline constexpr Param pathMaskParam(size_t slot) { return pathLayout.at(slot,PathMask0); }
inline constexpr Param pathWeightModeParam(size_t slot) { return pathLayout.at(slot,PathWeightMode0); }
inline constexpr Param transformMixParam(size_t slot) { return transformLayout.at(slot,TransformMix0); }
inline constexpr Param transformWeightModeParam(size_t slot) { return transformLayout.at(slot,TransformWeightMode0); }
inline constexpr int textureSlotStride=TextureSlotEnd0-TextureSlot0+1;
inline constexpr Param textureParam(size_t slot,Param first) {
    return Param(first+slot*textureSlotStride);
}
inline constexpr Param textureSlotGroup(size_t slot) { return textureParam(slot,TextureSlot0); }
inline constexpr Param textureLayerParam(size_t slot) { return textureParam(slot,TextureLayer0); }
inline constexpr Param textureModeParam(size_t slot) { return textureParam(slot,TextureMode0); }
inline constexpr auto textureTransforms(size_t slot) {
    std::array<Param,TextureSlotEnd0-TextureX0> result{};
    for (size_t i=0;i<result.size();++i) result[i]=textureParam(slot,Param(TextureX0+i));
    return result;
}
inline constexpr bool isTextureLayer(Param p) {
    return p>TextureGroup && p<TextureEnd &&
           (int(p)-int(TextureSlot0))%textureSlotStride==(int(TextureLayer0)-int(TextureSlot0));
}
inline constexpr bool isTextureMode(Param p) {
    return p>TextureGroup && p<TextureEnd &&
           (int(p)-int(TextureSlot0))%textureSlotStride==(int(TextureMode0)-int(TextureSlot0));
}
inline constexpr bool isTextureControl(Param p) { return isTextureLayer(p) || isTextureMode(p); }
inline constexpr bool isTextureTransform(Param p) {
    if (p<=TextureGroup || p>=TextureEnd) return false;
    int offset=(int(p)-int(TextureSlot0))%textureSlotStride;
    return offset>=(int(TextureX0)-int(TextureSlot0)) && offset<(int(TextureSlotEnd0)-int(TextureSlot0));
}
inline constexpr Param motionParams[]{X,Y,Scale,Rotation,Align,MotionEnabled,MoveInfluence,TurnInfluence};
// Keep the common case small without limiting the number of controllers.
// Bindings outside this layout use the full effect on the same AE layer.
inline constexpr auto viewIndices=[] {
    std::array<int,Count+1> indices{};
    for (size_t i=0;i<4;++i)
        for (auto p:{boneMixParam(i),boneModeParam(i),bonePosParam(i),boneXParam(i),boneYParam(i)}) indices[p]=1;
    for (size_t i=0;i<2;++i)
        for (auto p:{ikMixParam(i),ikModeParam(i),ikPosParam(i),sliderParam(i),sliderMixParam(i),sliderModeParam(i),transformMixParam(i),transformWeightModeParam(i)}) indices[p]=1;
    for (auto p:{pathMixParam(0),pathPositionParam(0),pathSpacingParam(0),pathMaskParam(0),pathWeightModeParam(0)}) indices[p]=1;
    for (size_t i=0;i<2;++i) {
        for (auto p:{textureLayerParam(i),textureModeParam(i)}) indices[p]=1;
        for (auto p:textureTransforms(i)) indices[p]=1;
    }
    int next=1;
    for (int i=1;i<Count;++i) {
        if (indices[i] || i<=Data || (i>=WorldCenter && i<=WorldY) || (i>=LinkFirstKey && i<=LinkSummary)) indices[i]=next++;
    }
    indices[Count]=next;
    return indices;
}();
inline constexpr int viewIndex(Param p) { return viewIndices[p]; }
enum Guide : unsigned { Bones=1, Names=2, Clips=4, Paths=8, Points=16 };
inline constexpr struct { Param param; Guide flag; } guideParams[]={
    {ShowBones,Bones},{ShowNames,Names},{ShowClips,Clips},{ShowPaths,Paths},{ShowPoints,Points}
};
inline constexpr unsigned allGuides=Bones|Names|Clips|Paths|Points;
inline constexpr bool guideControl(Param p) { return p>GuideGroup && p<GuideEnd; }
inline constexpr int keyEnd=86400;
enum class Kind { data, action, button, number, angle, check, popup, group, end, point3D, layer, mask };
struct Caption {
    const char* zh;
    const char* en;
    constexpr Caption(const char* text) : zh(text),en(text) {}
    constexpr Caption(const char* zh,const char* en) : zh(zh),en(en) {}
};
inline constexpr Caption textureModes{
    "继承原网格|继承原网格（裁剪边界）|自由替换|自适应网格",
    "Inherit Mesh|Inherit Mesh (Trimmed)|Free|Adaptive Mesh"};
struct Spec {
    Param param;
    Kind kind;
    Caption label;
    double value=0,lo=0,hi=1;
    bool animated=true;
    Caption options="";
};
extern const Spec parameters[Count-1];
inline bool isDriverControl(Param p) {
    if (p<=ControlGroup || p>=ControlEnd) return false;
    auto kind=parameters[p-1].kind;
    return kind!=Kind::group && kind!=Kind::end;
}
inline bool isDriverCurve(Param p) {
    return p==MotionEnabled || p==MoveInfluence || p==TurnInfluence || p==Wind || p==Gravity || isDriverControl(p);
}
struct TrackParams { Param id,button,loop,rate,enabled,weight,blend,group; };
inline constexpr TrackParams trackParams[]{
    {ActionId,ActionButton,Loop,Rate},
    {T1Id,T1Button,T1Loop,T1Rate,T1Enabled,T1Weight,T1Blend,T1Group},
    {T2Id,T2Button,T2Loop,T2Rate,T2Enabled,T2Weight,T2Blend,T2Group},
    {T3Id,T3Button,T3Loop,T3Rate,T3Enabled,T3Weight,T3Blend,T3Group},
    {T4Id,T4Button,T4Loop,T4Rate,T4Enabled,T4Weight,T4Blend,T4Group},
    {T5Id,T5Button,T5Loop,T5Rate,T5Enabled,T5Weight,T5Blend,T5Group}
};
static_assert(std::size(trackParams)==std::tuple_size_v<decltype(Playback::tracks)>);

// The expression writer and PF reader share this layout. Continuous controls
// use one full-precision component each. Only checkboxes and menus use bits.
inline constexpr struct { Param output,values[3]; } linkGroups[]{
    {LinkPose,{X,Y,Scale}},
    {LinkForces,{Rotation,Wind,Gravity}},
    {LinkIds,{ActionId,SkinId,VisId}},
    {LinkMotion,{Warmup,MoveInfluence,TurnInfluence}},
    {LinkRates1,{Rate,T1Rate,T2Rate}},
    {LinkRates2,{T3Rate,T4Rate,T5Rate}},
    {LinkWeights1,{T1Weight,T2Weight,T3Weight}},
    {LinkWeights2,{T4Weight,T5Weight,Input}},
    {LinkIds123,{T1Id,T2Id,T3Id}},
    {LinkIds45,{T4Id,T5Id,Input}},
};
inline constexpr Param linkSwitches[]{
    T1Enabled,T2Enabled,T3Enabled,T4Enabled,T5Enabled,T1Loop,T2Loop,T3Loop,T4Loop,T5Loop,
    T1Blend,T2Blend,T3Blend,T4Blend,T5Blend,Align,Expand,
    Loop,Physics,MotionEnabled,AA,Filtering,Premultiply
};
inline constexpr size_t switchesPerAxis=10;
static_assert(std::size(linkSwitches)<=3*switchesPerAxis);
inline constexpr unsigned linkBit(Param output) { return 1u<<(output-LinkSwitches); }
inline constexpr unsigned linkKeysBit=linkBit(LinkKeys);
inline constexpr unsigned linkReady=linkKeysBit<<1;
inline constexpr unsigned linkOriginChanged=linkReady<<1;
static_assert(linkOriginChanged<1u<<23);
struct LinkField { Param output; size_t axis; unsigned shift; };
inline constexpr auto linkFields=[] {
    std::array<LinkField,Count> result{};
    for (auto& group:linkGroups) for (size_t i=0;i<3;++i)
        if (group.values[i]) result[group.values[i]]={group.output,i,0};
    for (size_t i=0;i<std::size(linkSwitches);++i)
        result[linkSwitches[i]]={LinkSwitches,i/switchesPerAxis,unsigned(2*(i%switchesPerAxis))};
    return result;
}();

// One time and two masks per 3D stream. Stay inside exact integer precision
// even when AE converts a point component to a single-precision value.
inline constexpr int keyBits=23;
inline constexpr Param keyStreams[]{LinkKeys,LinkDriverKeys1,LinkDriverKeys2,LinkDriverKeys3,LinkDriverKeys4};
using KeyChannels=std::array<std::array<Param,2*keyBits>,std::size(keyStreams)>;
extern const KeyChannels keyChannels;

struct Vector3 {
    double x,y,z;
    // PF applies the vertical preview scale to both Y and Z, including invalid controller sentinels.
    Vector3 fullResolution(double sx,double sy) const { return {x/sx,y/sy,z/sy}; }
};
struct BoneEdit;
class Reader {
public:
    virtual ~Reader()=default;
    virtual double value(Param param,double seconds)=0;
    virtual std::vector<double> times(Param param)=0;
    virtual double current() const=0;
    virtual double frameDuration() const=0;
    virtual int layerHeight() const { return 0; }
    virtual CubicPath mask(Param,double) { return {}; }
    virtual Vector3 world(Param p,double time)=0;
    void enableMotion(Playback&,Bounds reference,uint64_t revision);
    void enableControls(Playback&,const Binding&,Bounds reference,uint64_t revision,const BoneEdit* preview=nullptr);
    Curve curve(Param param,double factor=1,double bias=0);
    std::vector<Switch> switches(const Binding&,size_t track);
    Playback playback(const Binding&);
    Placement placement(double time,int width,int height,const Timeline& timeline);
    Options options(double time,const Binding&,const Rig&);
    uint64_t signature(const Binding&,const Timeline&);
};
}
