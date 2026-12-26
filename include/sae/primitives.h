#pragma once
/* Plain data shared by C, C++ and the device compiler. */
typedef struct SaVertex { float x, y, u, v; } SaVertex;
typedef struct SaColor { float r, g, b, a; } SaColor;
enum SaBlend {
    SA_NORMAL, SA_ADDITIVE, SA_MULTIPLY, SA_SCREEN, SA_MULTIPLY2,
    SA_DARKEN, SA_LIGHTEN, SA_SUBTRACT, SA_EXCLUSION, SA_LINEAR_BURN,
    SA_DARKER_COLOR, SA_COLOR_BURN, SA_LIGHTER_COLOR, SA_COLOR_DODGE, SA_OVERLAY,
    SA_SOFT_LIGHT, SA_HARD_LIGHT, SA_VIVID_LIGHT, SA_LINEAR_LIGHT, SA_PIN_LIGHT,
    SA_HARD_MIX, SA_DIFFERENCE, SA_DIVIDE, SA_HUE, SA_SATURATION, SA_COLOR, SA_LUMINOSITY,
    SA_HIDDEN, SA_MODE_MASK=255, SA_KEEP_ALPHA=256, SA_SPILL=512
};
typedef struct SaPatch { int x,y,w,h; unsigned offset; int pageWidth,pageHeight; } SaPatch;
/* Affine map from atlas UV (u, v) to untrimmed attachment UV (su, sv) in [0, 1]. */
typedef struct SaUvMap {
    float ua, ub, uc;
    float va, vb, vc;
    int width, height;
} SaUvMap;
enum SaPixelFormat {
    SA_PIXEL_RGBA = 0,
    SA_PIXEL_AE_ARGB8 = 1,
    SA_PIXEL_AE_ARGB16 = 2,
    SA_PIXEL_AE_ARGB32F = 3,
    SA_PIXEL_AE_BGRA32F = 4
};
/* Groups are consecutive runs in draw order. Parent 0 means the frame itself. */
typedef struct SaGroup {
    SaColor light,dark;
    unsigned parent,depth;
    int blend;
    float amount;
} SaGroup;
enum { SA_MAX_DEPTH=32 };
#ifdef __cplusplus
namespace sae {
struct Tile { unsigned start,count,firstFront; };
struct Triangle { SaVertex v[3]; unsigned material; float footprint; };
struct Material { SaColor light,dark; int page,blend,foreground; unsigned group; float amount; SaPatch patch; };
struct PageView {
    const unsigned char* rgba=nullptr;
    int width=0,height=0,pma=0;
    int channelBytes=1;
    unsigned repeat=0;
    bool minNearest=false,magNearest=false,mipNearest=false,cropped=false;
    unsigned blockShift=0;
    unsigned firstBlock=0,skippedTexels=0;
    int rowBytes=0;
    int format=SA_PIXEL_RGBA;
    bool lockAlpha=false;
    bool windowed=false;
    int originX=0,originY=0;
    float refWidth=0,refHeight=0;
};
}
#endif
