#pragma once
#include "model/language.h"

namespace sae::ae::labels {
// Resolve these when the UI is created, after AE has selected its language.
inline auto createControl() { return tr(L"创建控制层",L"Controls"); }
inline auto selectControl() { return tr(L"选中控制层",L"Select control layers"); }
inline auto unbindBone() { return tr(L"解除控制层",L"Unbind"); }
inline auto unbindConstraint() { return tr(L"解除绑定",L"Unbind"); }
inline auto resetSkins() { return tr(L"恢复默认皮肤",L"Reset skins"); }
inline auto addSplit() { return tr(L"添加分层",L"Add split"); }
inline auto textureReplacement(bool editing) {
    return editing?tr(L"编辑贴图替换",L"Edit texture replacement"):tr(L"替换贴图",L"Replace texture");
}
inline auto restoreTexture() { return tr(L"恢复原贴图",L"Restore texture"); }
inline auto relink() { return tr(L"重定位",L"Relink"); }
inline constexpr char importAnimationEn[]="Import Spine Animation";
inline auto importAnimation() { return tr("导入 Spine 动画",importAnimationEn); }
inline auto importAssets() { return tr(L"导入素材到 AE",L"Import assets to AE"); }
inline auto textureReport() { return tr("贴图报告","Texture report"); }
inline auto floatingTimeline() { return tr(L"浮动时间轴",L"Floating timeline"); }
inline auto animationSpeed() { return tr(L"动画速度",L"Clip speed"); }
}
