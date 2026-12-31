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
#if defined(__cplusplus) || defined(__OPENCL_C_VERSION__) || defined(__METAL_VERSION__)
#if defined(__OPENCL_C_VERSION__) || defined(__METAL_VERSION__)
#define SAE_INIT(x)
#else
namespace sae {
#define SAE_INIT(x) =x
#endif
typedef struct Tile { unsigned start,count,firstFront; } Tile;
typedef struct Triangle { SaVertex v[3]; unsigned material; float footprint,invArea; } Triangle;
typedef struct Material { SaColor light,dark; int page,blend,foreground; unsigned group; float amount; SaPatch patch; } Material;
typedef struct PageView {
#ifdef __OPENCL_C_VERSION__
    __global const unsigned char* rgba;
#elif defined(__METAL_VERSION__)
    device const unsigned char* rgba;
#else
    const unsigned char* rgba=nullptr;
#endif
    int width SAE_INIT(0),height SAE_INIT(0),pma SAE_INIT(0);
    int channelBytes SAE_INIT(1);
    unsigned repeat SAE_INIT(0);
    unsigned char minNearest SAE_INIT(0),magNearest SAE_INIT(0),mipNearest SAE_INIT(0),cropped SAE_INIT(0);
    unsigned blockShift SAE_INIT(0);
    unsigned firstBlock SAE_INIT(0),skippedTexels SAE_INIT(0);
    int rowBytes SAE_INIT(0);
    int format SAE_INIT(SA_PIXEL_RGBA);
    unsigned char lockAlpha SAE_INIT(0),windowed SAE_INIT(0);
    int originX SAE_INIT(0),originY SAE_INIT(0);
    float refWidth SAE_INIT(0),refHeight SAE_INIT(0);
} PageView;
#undef SAE_INIT
#if !defined(__OPENCL_C_VERSION__) && !defined(__METAL_VERSION__)
}
#endif
#endif
