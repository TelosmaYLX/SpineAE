#include "model/params.h"

namespace sae::ae {
// Console and file first, then action and playback. AE owns the spacing and theme.
using K=Kind;
constexpr Caption animationLabel{"动画","Animation"};
constexpr Caption chooseAnimation{"选择动画","Choose Animation"};
static constexpr Spec weight(Param p) {
    return {p,K::number,{"权重 (%)","Weight (%)"},100,0,100};
}
static constexpr Spec controlMode(Param p) {
    return {p,K::popup,{"控制模式","Control Mode"},SA_BONE_ADDITIVE,1,SA_BONE_TAKEOVER,true,{"叠加|接管","Additive|Override"}};
}
static constexpr Spec weightMode(Param p) {
    return {p,K::popup,{"权重模式","Weight Mode"},1,1,2,true,{"相对|绝对","Relative|Absolute"}};
}
#define IK_CONTROLS(n) \
    {ikLayout.group(n-1),K::group,"IK " #n}, \
    weight(ikMixParam(n-1)),controlMode(ikModeParam(n-1)), \
    {ikLayout.end(n-1),K::end,""}
#define BONE_CONTROLS(n) \
    {boneLayout.group(n-1),K::group,{"骨骼 " #n,"Bone " #n}}, \
    weight(boneMixParam(n-1)),controlMode(boneModeParam(n-1)), \
    {boneLayout.end(n-1),K::end,""}
#define BONE_POINTS(n) \
    {bonePosParam(n-1),K::point3D,"Spine Bone " #n " Pos"}, \
    {boneXParam(n-1),K::point3D,"Spine Bone " #n " X"}, \
    {boneYParam(n-1),K::point3D,"Spine Bone " #n " Y"}
const Spec parameters[Count-1]={
    {ConsoleButton,K::button,effectName,0,0,0,false,{"打开控制台","Open Console"}},
    {MasterButton,K::button,{"主图层","Main Layer"},0,0,0,false,{"定位主图层","Select Main Layer"}},
    {FileButton,K::button,{"动画文件","Animation File"},0,0,0,false,{"导入 / 替换","Import / Replace"}},
    {Data,K::data,{"Spine 数据","Spine Data"},0,0,0,false},
    {ActionId,K::action,{"动画切换","Animation ID"},1,1,1000000},
    {ActionButton,K::button,animationLabel,0,0,0,false,chooseAnimation},
    {Loop,K::check,{"循环","Loop"},1,0,1,false},
    {Rate,K::number,{"播放速度 (%)","Playback Speed (%)"},100,-1000,1000},
    {SkinId,K::action,{"皮肤切换","Skin ID"},0,0,1000000},
    {TrackGroup,K::group,{"叠加轨道","Overlay Tracks"}},
#define OVERLAY(n) \
    {T##n##Group,K::group,{"轨道 " #n,"Track " #n}}, \
    {T##n##Enabled,K::check,{"启用","Enable"}}, \
    {T##n##Id,K::action,{"轨道 " #n " 切换","Track " #n " Animation ID"},1,1,1000000}, \
    {T##n##Button,K::button,animationLabel,0,0,0,false,chooseAnimation}, \
    {T##n##Loop,K::check,{"动画循环","Loop Clip"},1}, \
    {T##n##Rate,K::number,{"播放速度 (%)","Playback Speed (%)"},100,-1000,1000}, \
    weight(T##n##Weight), \
    {T##n##Blend,K::popup,{"混合模式","Blend Mode"},1,1,2,true,{"覆盖|叠加","Replace|Additive"}}, \
    {T##n##End,K::end,""},
    OVERLAY(1) OVERLAY(2) OVERLAY(3) OVERLAY(4) OVERLAY(5)
#undef OVERLAY
    {TrackEnd,K::end,""},
    {PositionGroup,K::group,{"变换","Transform"}},
    {X,K::number,{"水平位置","Position X"},0,-100000,100000},
    {Y,K::number,{"垂直位置","Position Y"},0,-100000,100000},
    {Scale,K::number,{"缩放 (%)","Scale (%)"},100,0,10000},
    {Rotation,K::angle,{"旋转","Rotation"}},
    {Align,K::popup,{"对齐基准","Align"},2,1,3,true,{"原点居中|画面居中|原点置底","Origin Center|Bounds Center|Origin Bottom"}},
    {Expand,K::check,{"自动扩展边界","Expand Bounds"},1},
    {ResetTransform,K::button,"",0,0,0,false,{"重置变换","Reset Transform"}},
    {PositionEnd,K::end,""},
    {PhysicsGroup,K::group,{"物理","Physics"}},
    {Physics,K::check,{"物理模拟","Physics Simulation"},1,0,1,false},
    {MotionGroup,K::group,{"图层运动影响模拟","Layer Motion Influence"}},
    {MotionEnabled,K::check,{"启用影响","Enable Influence"}},
    {MoveInfluence,K::number,{"位移影响 (%)","Motion Influence (%)"},100,0,100},
    {TurnInfluence,K::number,{"旋转影响 (%)","Rotation Influence (%)"},100,0,100},
    {MotionEnd,K::end,""},
    {Wind,K::number,{"附加风力","Extra Wind"},0,-100,100},
    {Gravity,K::number,{"附加重力","Extra Gravity"},0,-100,100},
    {Warmup,K::number,{"预热次数","Warm-up Cycles"},0,0,maxWarmupCycles,false},
    {PhysicsEnd,K::end,""},
    {ControlGroup,K::group,{"骨骼与约束","Bones and Constraints"}},
#define TWELVE(F) F(1), F(2), F(3), F(4), F(5), F(6), F(7), F(8), F(9), F(10), F(11), F(12)
#define BONES(F) TWELVE(F), F(13), F(14), F(15), F(16), F(17), F(18), F(19), F(20), \
    F(21), F(22), F(23), F(24), F(25), F(26), F(27), F(28), F(29), F(30), F(31), F(32)
#define SLIDER(n) \
    {sliderLayout.group(n-1),K::group,{"滑块 " #n,"Slider " #n}}, \
    {sliderParam(n-1),K::number,{"进度 (%)","Progress (%)"},0,-1000,1000}, \
    weight(sliderMixParam(n-1)),controlMode(sliderModeParam(n-1)), \
    {sliderLayout.end(n-1),K::end,""}
    {BoneGroup,K::group,{"骨骼","Bones"}},
    BONES(BONE_CONTROLS),
    {BoneEnd,K::end,""},
    {IkGroup,K::group,{"IK 约束","IK constraints"}},
    TWELVE(IK_CONTROLS),
    {IkEnd,K::end,""},
    {SliderGroup,K::group,{"滑块约束","Slider constraints"}},
    TWELVE(SLIDER),
    {SliderEnd,K::end,""},
#define PATH_CONTROLS(n) \
    {pathLayout.group(n-1),K::group,{"路径 " #n,"Path " #n}}, \
    weight(pathMixParam(n-1)),weightMode(pathWeightModeParam(n-1)), \
    {pathPositionParam(n-1),K::number,{"位置偏移","Position Offset"},0,-100000,100000}, \
    {pathSpacingParam(n-1),K::number,{"间距偏移","Spacing Offset"},0,-100000,100000}, \
    {pathMaskParam(n-1),K::mask,{"蒙版","Mask"},0,0,0,false}, \
    {pathLayout.end(n-1),K::end,""}
#define TRANSFORM_CONTROL(n) \
    {transformLayout.group(n-1),K::group,{"变换 " #n,"Transform " #n}}, \
    weight(transformMixParam(n-1)),weightMode(transformWeightModeParam(n-1)), \
    {transformLayout.end(n-1),K::end,""}
#define EIGHT(F) F(1), F(2), F(3), F(4), F(5), F(6), F(7), F(8)
    {PathGroup,K::group,{"路径约束","Path constraints"}},
    EIGHT(PATH_CONTROLS),
    {PathEnd,K::end,""},
    {TransformGroup,K::group,{"变换约束","Transform constraints"}},
    EIGHT(TRANSFORM_CONTROL),
    {TransformEnd,K::end,""},
#undef PATH_CONTROLS
#undef TRANSFORM_CONTROL
    {ControlEnd,K::end,""},
    {RenderGroup,K::group,{"渲染","Render"}},
    {VisId,K::action,{"插槽显隐","Slot Visibility"},0,0,1000000},
    {AA,K::popup,{"抗锯齿","Anti-aliasing"},2,1,3,false,{"关|2x|4x","Off|2x|4x"}},
    {Filtering,K::popup,{"纹理过滤","Texture Filtering"},1,1,2,false,{"线性|最近邻","Linear|Nearest"}},
    {Premultiply,K::popup,"Alpha",1,1,3,false,{"自动|预乘|直通","Auto|Premultiplied|Straight"}},
    {RenderEnd,K::end,""},
    {GuideGroup,K::group,{"视图","Guides"}},
    {ShowBones,K::check,{"显示骨骼","Show Bones"},1,0,1,false},
    {ShowNames,K::check,{"显示名称","Show Names"},0,0,1,false},
    {ShowClips,K::check,{"显示裁剪","Show Clipping"},0,0,1,false},
    {ShowPaths,K::check,{"显示路径","Show Paths"},0,0,1,false},
    {ShowPoints,K::check,{"显示点附件","Show Points"},0,0,1,false},
    {GuideEnd,K::end,""},
    {WorldCenter,K::point3D,"Spine World Center"},
    {WorldX,K::point3D,"Spine World X"},
    {WorldY,K::point3D,"Spine World Y"},
#define IK_POS(n) {ikPosParam(n-1),K::point3D,"Spine IK " #n}
#define IK_LAYER(n) {ikLayerParam(n-1),K::layer,"Spine IK Layer " #n,0,0,1,false}
#define BONE_LAYER(n) {boneLayerParam(n-1),K::layer,"Spine Bone Layer " #n,0,0,1,false}
    TWELVE(IK_POS),
    BONES(BONE_POINTS),
    TWELVE(IK_LAYER),
    BONES(BONE_LAYER),
    {LinkFirstKey,K::number,"Spine First Key",0,-keyEnd,keyEnd},
    {LinkSwitches,K::point3D,"Spine Link Switches"},
    {LinkPose,K::point3D,"Spine Link Pose"},
    {LinkForces,K::point3D,"Spine Link Forces"},
    {LinkIds,K::point3D,"Spine Link Ids"},
    {LinkMotion,K::point3D,"Spine Link Motion"},
    {LinkRates1,K::point3D,"Spine Link Rates1"},
    {LinkRates2,K::point3D,"Spine Link Rates2"},
    {LinkWeights1,K::point3D,"Spine Link Weights1"},
    {LinkWeights2,K::point3D,"Spine Link Weights2"},
    {LinkIds123,K::point3D,"Spine Link Ids123"},
    {LinkIds45,K::point3D,"Spine Link Ids45"},
    {LinkKeys,K::point3D,"Spine Link Keys"},
    {LinkDriverKeys1,K::point3D,"Spine Driver Keys 1"},
    {LinkDriverKeys2,K::point3D,"Spine Driver Keys 2"},
    {LinkDriverKeys3,K::point3D,"Spine Driver Keys 3"},
    {LinkDriverKeys4,K::point3D,"Spine Driver Keys 4"},
    {LinkSummary,K::point3D,"Spine Link Summary"},
#define TEXTURE_SLOT(n) \
    {textureParam(n-1,TextureSlot0),K::group,{"插槽 " #n,"Slot " #n}}, \
    {textureParam(n-1,TextureLayer0),K::layer,{"贴图","Texture"},0,0,1,false}, \
    {textureParam(n-1,TextureMode0),K::popup,{"替换模式","Mode"},SA_INHERIT,SA_INHERIT,SA_ADAPTIVE,false,textureModes}, \
    {textureParam(n-1,TextureX0),K::number,{"位置 X","Position X"},0,-100000,100000}, \
    {textureParam(n-1,TextureY0),K::number,{"位置 Y","Position Y"},0,-100000,100000}, \
    {textureParam(n-1,TextureScaleX0),K::number,{"缩放 X (%)","Scale X (%)"},100,-10000,10000}, \
    {textureParam(n-1,TextureScaleY0),K::number,{"缩放 Y (%)","Scale Y (%)"},100,-10000,10000}, \
    {textureParam(n-1,TextureRotation0),K::angle,{"旋转","Rotation"}}, \
    {textureParam(n-1,TextureAnchorX0),K::number,{"锚点 X (%)","Anchor X (%)"},50,-1000,1000}, \
    {textureParam(n-1,TextureAnchorY0),K::number,{"锚点 Y (%)","Anchor Y (%)"},50,-1000,1000}, \
    {textureParam(n-1,TextureSlotEnd0),K::end,""}
    {TextureGroup,K::group,{"贴图替换","Texture Replacement"}},
    EIGHT(TEXTURE_SLOT),
    {TextureEnd,K::end,""},
#undef TEXTURE_SLOT
#undef EIGHT
#undef IK_POS
#undef IK_LAYER
#undef BONE_LAYER
#undef TWELVE
#undef BONES
#undef SLIDER
};
#undef IK_CONTROLS
#undef BONE_CONTROLS
#undef BONE_POINTS

const KeyChannels keyChannels=[] {
    KeyChannels list{};
    size_t base=0,driver=0;
    for (auto& s:parameters) {
        auto p=s.param;
        if (!s.animated) continue;
        if (isDriverControl(p)) {
            if (s.kind==Kind::mask) continue;
            list.at(1+driver/(2*keyBits))[driver%(2*keyBits)]=p;
            ++driver;
        } else if (s.kind==Kind::action || isDriverCurve(p) ||
                   (p<PositionGroup && linkFields[p].output)) {
            list[0].at(base++)=p;
        }
    }
    return list;
}();
}
