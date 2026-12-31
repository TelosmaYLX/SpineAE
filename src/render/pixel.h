#pragma once
// Shared sample math. UVs are normalized and colors are PMA.
#if defined(__OPENCL_C_VERSION__) || defined(__METAL_VERSION__)
#define SAE_PACKET
#define SAE_IN(T) T
#define SAE_DEFAULT(x)
typedef long Offset;
#ifdef __METAL_VERSION__
#define SAE_INLINE inline
#define SAE_GLOBAL device
#define SAE_THREAD thread
#define SAE_UNIFORM(T) constant T&
#else
#define SAE_INLINE static inline
#define SAE_GLOBAL __global
#define SAE_THREAD
#define SAE_UNIFORM(T) T
#endif
#define floorf floor
#define ceilf ceil
#define fminf fmin
#define fmaxf fmax
#define fabsf fabs
#define sqrtf sqrt
#else
#ifdef __CUDACC__
#define SAE_INLINE __device__ __forceinline__
#else
#include <cmath>
#define SAE_INLINE inline
#endif
#define SAE_GLOBAL
#define SAE_THREAD
#define SAE_IN(T) const T&
#define SAE_DEFAULT(x) =x
namespace sae { namespace raster {
using Offset=long long;
#ifdef __APPLE__
using std::fma;
#endif
#endif
typedef SaColor Color;
SAE_INLINE Color rgba(float r,float g,float b,float a) {
    Color c={r,g,b,a};
    return c;
}
SAE_INLINE Color plus(Color x,Color y) {
    return rgba(x.r+y.r,x.g+y.g,x.b+y.b,x.a+y.a);
}
SAE_INLINE Color scale(Color x,float y) { return rgba(x.r*y,x.g*y,x.b*y,x.a*y); }
SAE_INLINE Color lerp(Color a,Color b,float t) {
    return rgba(a.r+(b.r-a.r)*t,a.g+(b.g-a.g)*t,a.b+(b.b-a.b)*t,a.a+(b.a-a.a)*t);
}
SAE_INLINE float saturate(float x) { return x<0?0:(x>1?1:x); }
SAE_INLINE Color readRgba(SAE_GLOBAL const unsigned char* p,int bytes) {
    if (bytes==4) return *(SAE_GLOBAL const Color*)p;
    if (bytes==2) {
        SAE_GLOBAL const unsigned short* v=(SAE_GLOBAL const unsigned short*)p;
        const float s=1.f/65535;
        return rgba(v[0]*s,v[1]*s,v[2]*s,v[3]*s);
    }
    const float s=1.f/255;
    return rgba(p[0]*s,p[1]*s,p[2]*s,p[3]*s);
}
SAE_INLINE Color premultiply(Color c,bool pma) {
    if (!pma) { c.r*=c.a;c.g*=c.a;c.b*=c.a; }
    return c;
}
SAE_INLINE Color texel(SAE_IN(PageView) tex,unsigned pixel,bool pma) {
    if (tex.blockShift) {
        unsigned base=((SAE_GLOBAL const unsigned*)tex.rgba)[(pixel>>tex.blockShift)-tex.firstBlock];
        if (!base) return rgba(0,0,0,0);
        pixel=base-tex.skippedTexels+(pixel&((1u<<tex.blockShift)-1));
    }
    return premultiply(readRgba(tex.rgba+(Offset)pixel*4*tex.channelBytes,tex.channelBytes),pma);
}
SAE_INLINE Color texelAt(SAE_IN(PageView) tex,int x,int y,bool pma) {
    Offset stride=tex.format==SA_PIXEL_AE_ARGB8?4:tex.format==SA_PIXEL_AE_ARGB16?8:
                  (tex.format==SA_PIXEL_AE_ARGB32F || tex.format==SA_PIXEL_AE_BGRA32F)?16:4*tex.channelBytes;
    Offset row=tex.rowBytes?tex.rowBytes:tex.width*stride;
    SAE_GLOBAL const unsigned char* p=tex.rgba+y*row+x*stride;
    Color c;
    if (tex.format==SA_PIXEL_AE_ARGB8) {
        const float s=1.f/255.f;
        c=rgba(p[1]*s,p[2]*s,p[3]*s,p[0]*s);
    } else if (tex.format==SA_PIXEL_AE_ARGB16) {
        SAE_GLOBAL const unsigned short* v=(SAE_GLOBAL const unsigned short*)p;
        const float s=1.f/32768.f;
        c=rgba(v[1]*s,v[2]*s,v[3]*s,v[0]*s);
    } else if (tex.format==SA_PIXEL_AE_ARGB32F) {
        SAE_GLOBAL const float* v=(SAE_GLOBAL const float*)p;
        c=rgba(v[1],v[2],v[3],v[0]);
    } else if (tex.format==SA_PIXEL_AE_BGRA32F) {
        SAE_GLOBAL const float* v=(SAE_GLOBAL const float*)p;
        c=rgba(v[2],v[1],v[0],v[3]);
    } else c=readRgba(p,tex.channelBytes);
    return premultiply(c,pma);
}
SAE_INLINE Color sampleRef(SAE_IN(PageView) page,int gx,int gy,int maxX,int maxY) {
    int cx=gx<0?0:(gx>maxX?maxX:gx);
    int cy=gy<0?0:(gy>maxY?maxY:gy);
    int lx=cx-page.originX, ly=cy-page.originY;
    if (lx<0 || lx>=page.width || ly<0 || ly>=page.height) return rgba(0,0,0,0);
    return texelAt(page,lx,ly,page.pma!=0);
}
SAE_INLINE Color fetchWindowed(SAE_IN(PageView) page,float u,float v,bool nearest) {
    float rw=page.refWidth>0?page.refWidth:(float)page.width;
    float rh=page.refHeight>0?page.refHeight:(float)page.height;
    if (!page.rgba || page.width<=0 || page.height<=0 || rw<=0 || rh<=0) return rgba(0,0,0,0);
    const float eps=1e-4f;
    if (u<-eps || u>1.f+eps || v<-eps || v>1.f+eps) return rgba(0,0,0,0);
    u=saturate(u);
    v=saturate(v);
    int maxX=(int)ceilf(rw)-1; if (maxX<0) maxX=0;
    int maxY=(int)ceilf(rh)-1; if (maxY<0) maxY=0;
    float px=u*rw, py=v*rh;
    if (nearest) return sampleRef(page,(int)floorf(px),(int)floorf(py),maxX,maxY);
    px-=.5f; py-=.5f;
    int i=(int)floorf(px), j=(int)floorf(py);
    float fx=px-i, fy=py-j;
    return lerp(lerp(sampleRef(page,i,j,maxX,maxY),sampleRef(page,i+1,j,maxX,maxY),fx),
                lerp(sampleRef(page,i,j+1,maxX,maxY),sampleRef(page,i+1,j+1,maxX,maxY),fx),fy);
}
SAE_INLINE int wrap(int x,int n,bool repeat) {
    return x<0?(repeat?n-1:0):x>=n?(repeat?0:n-1):x;
}
SAE_INLINE Color level(SAE_IN(PageView) page,unsigned start,int pitch,int w,int h,bool pma,
                       float u,float v,bool nearest) {
    bool rx=page.repeat&1,ry=page.repeat&2;
    float x=(rx?u-floorf(u):saturate(u))*w,y=(ry?v-floorf(v):saturate(v))*h;
    if (nearest) return texel(page,start+wrap((int)y,h,ry)*pitch+wrap((int)x,w,rx),pma);
    x-=.5f;y-=.5f;
    int i=(int)floorf(x),j=(int)floorf(y);
    int x0=wrap(i,w,rx),x1=wrap(i+1,w,rx);
    unsigned a=start+wrap(j,h,ry)*pitch,b=start+wrap(j+1,h,ry)*pitch;
    return lerp(lerp(texel(page,a+x0,pma),texel(page,a+x1,pma),x-i),
                lerp(texel(page,b+x0,pma),texel(page,b+x1,pma),x-i),y-j);
}
SAE_INLINE Color fetch(SAE_IN(PageView) page,float u,float v,bool nearest,float lod SAE_DEFAULT(0),SaPatch patch SAE_DEFAULT({})) {
    if (page.windowed || page.format!=SA_PIXEL_RGBA || page.rowBytes)
        return fetchWindowed(page,u,v,nearest || (lod<=0?page.magNearest:page.minNearest));
    int w=page.width,h=page.height,pitch=w;
    unsigned start=0;
    if (page.cropped) {
        // Vertex UVs and LOD still refer to the original atlas sheet.
        u=(u*patch.pageWidth-patch.x)/w;v=(v*patch.pageHeight-patch.y)/h;
    } else if (patch.w>0 && patch.h>0 && patch.x>=0 && patch.y>=0 &&
        patch.w<=w-patch.x && patch.h<=h-patch.y) {
        u=(u*w-patch.x)/patch.w;v=(v*h-patch.y)/patch.h;
        start=patch.y*w+patch.x;
        w=patch.w;h=patch.h;
    }
    if (nearest || lod<=0 || !patch.offset)
        return level(page,start,pitch,w,h,page.pma,u,v,nearest || (lod<=0?page.magNearest:page.minNearest));
    if (page.mipNearest) lod=floorf(lod+.5f);
    unsigned next=patch.offset;
    bool pma=page.pma;
    while (lod>=1 && (w>1 || h>1)) {
        start=next;
        pitch=w=w>1?w/2:1;h=h>1?h/2:1;
        next+=w*h;
        pma=true;
        lod-=1;
    }
    Color c=level(page,start,pitch,w,h,pma,u,v,page.minNearest);
    if (lod<=0 || (w==1 && h==1)) return c;
    w=w>1?w/2:1;h=h>1?h/2:1;
    return lerp(c,level(page,next,w,w,h,true,u,v,page.minNearest),lod);
}

SAE_INLINE Color tintColor(Color c,Color l,Color d) {
    return rgba((c.r*l.r+(c.a-c.r)*d.r)*l.a,
            (c.g*l.g+(c.a-c.g)*d.g)*l.a,
            (c.b*l.b+(c.a-c.b)*d.b)*l.a,c.a*l.a);
}

#ifndef SAE_PACKET
template<class Paint>
SAE_INLINE Color tint(Color c,const Paint& m) { return tintColor(c,m.light,m.dark); }
#endif

#include "blend.h"

// Solve front OVER back = full. Opaque backgrounds allow extra coverage for
// darkening blend modes. A translucent background may require signed float RGB.
SAE_INLINE float fitChannel(float pass,float full,float back) {
    if (back>0 && full<back*pass) return full/back;
    if (back<1 && 1-full<(1-back)*pass) return (1-full)/(1-back);
    return pass;
}
SAE_INLINE Color residual(Color full,Color back,float coverage,float quantum SAE_DEFAULT(0)) {
    float pass=1-coverage;
    if (back.a<.999999f) {
        pass=saturate((1-full.a)/(1-back.a));
        // Integer straight layers cannot carry negative or over-range edge colors.
        // Trade at most one output alpha step for the closest representable RGB.
        if (quantum>0) {
            float limit=saturate(pass-quantum/(1-back.a));
            pass=fitChannel(pass,full.r,back.r);
            pass=fitChannel(pass,full.g,back.g);
            pass=fitChannel(pass,full.b,back.b);
            if (pass<limit) pass=limit;
        }
    } else {
        if (back.r>0 && full.r<pass*back.r) pass=full.r/back.r;
        if (back.g>0 && full.g<pass*back.g) pass=full.g/back.g;
        if (back.b>0 && full.b<pass*back.b) pass=full.b/back.b;
    }
    return rgba(full.r-pass*back.r,full.g-pass*back.g,full.b-pass*back.b,1-pass);
}

SAE_INLINE float edge(SAE_IN(SaVertex) a,SAE_IN(SaVertex) b,float x,float y) {
    return (b.x-a.x)*(y-a.y)-(b.y-a.y)*(x-a.x);
}
SAE_INLINE bool inside(float w,SAE_IN(SaVertex) a,SAE_IN(SaVertex) b) {
    return w>0 || (w==0 && (b.y<a.y || (b.y==a.y && b.x>a.x)));
}
SAE_INLINE float weightedUV(float a,float b,float c,float w0,float w1,float w2) {
#if defined(__METAL_VERSION__) || defined(__APPLE__)
    // Some Metal drivers contract the first two terms in either order.
    // Specify exactly which products are rounded together on both Mac paths.
    return fma(c,w2,fma(a,w0,b*w1));
#else
    return a*w0+b*w1+c*w2;
#endif
}
SAE_INLINE bool coords(SAE_IN(Triangle) tri,float x,float y,SAE_THREAD float* u,SAE_THREAD float* v) {
    SaVertex a=tri.v[0],b=tri.v[1],c=tri.v[2];
    float w0=edge(b,c,x,y);
    if (!inside(w0,b,c)) return false;
    float w1=edge(c,a,x,y);
    if (!inside(w1,c,a)) return false;
    float w2=edge(a,b,x,y);
    if (!inside(w2,a,b)) return false;
    float inv=1/(w0+w1+w2);
    *u=weightedUV(a.u,b.u,c.u,w0,w1,w2)*inv;
    *v=weightedUV(a.v,b.v,c.v,w0,w1,w2)*inv;
    return true;
}
SAE_INLINE void sampleOffset(int count,int sample,SAE_THREAD float* dx,SAE_THREAD float* dy) {
    if (count==1) { *dx=.5f; *dy=.5f; return; }
    if (count==2) { *dx=*dy=sample?.75f:.25f; return; }
    *dx=sample==0?.375f:sample==1?.875f:sample==2?.125f:.625f;
    *dy=.125f+sample*.25f;
}

typedef struct Scene {
    SAE_GLOBAL const Triangle* triangles;
    SAE_GLOBAL const Material* materials;
    SAE_GLOBAL const unsigned* refs;
    SAE_GLOBAL const PageView* pages;
    int samples,nearest,front,straight;
    SAE_GLOBAL const SaGroup* groups;
    float quantum SAE_DEFAULT(0);
#ifdef SAE_PACKET
    SAE_GLOBAL const ulong* offsets;
    SAE_GLOBAL const uchar* atlas;
    SAE_GLOBAL const uchar* packet;
#endif
} Scene;

// Per-sample isolation for nested runs. A triangle outside this pixel does not
// start or end a group. Walk to the common ancestor of consecutive hits instead.
typedef struct Layers {
    Color saved[SA_MAX_DEPTH];
    unsigned current;
} Layers;
SAE_INLINE Color closeGroups(SAE_THREAD const Layers* stack,SAE_GLOBAL const SaGroup* groups,Color c,unsigned parent) {
    for (unsigned i=stack->current;i!=parent;) {
        SAE_IN(SaGroup) g=groups[i-1];
        c=blend(stack->saved[g.depth-1],tintColor(c,g.light,g.dark),g.blend,g.amount);
        i=g.parent;
    }
    return c;
}
SAE_INLINE Color enterGroup(SAE_THREAD Layers* stack,SAE_GLOBAL const SaGroup* groups,unsigned next,Color dst) {
    if (stack->current==next) return dst;
    unsigned a=stack->current,b=next;
    while (a!=b) {
        if (!b || (a && groups[a-1].depth>=groups[b-1].depth)) a=groups[a-1].parent;
        else b=groups[b-1].parent;
    }
    dst=closeGroups(stack,groups,dst,a);
    unsigned depth=a?groups[a-1].depth:0;
    unsigned target=next?groups[next-1].depth:0;
    while (depth<target) {
        stack->saved[depth++]=dst;
        dst=rgba(0,0,0,0);
    }
    stack->current=next;
    return dst;
}

SAE_INLINE Color evaluate(SAE_IN(Scene) scene,Tile tile,float x,float y,SAE_THREAD Color* backgrounds,
                          SAE_THREAD float* opacity,bool grouped) {
    Color dst={0};
    Layers stack;
    stack.current=0;
    float coverage=0;
    bool foreground=false;
    for (unsigned i=tile.start;i<tile.start+tile.count;++i) {
        SAE_IN(Triangle) tri=scene.triangles[scene.refs[i]];
        float u,v;
        if (!coords(tri,x,y,&u,&v)) continue;
        SAE_IN(Material) m=scene.materials[tri.material];
#ifdef SAE_PACKET
        // The host holds opaque buffers. Only the kernel can resolve device addresses.
        PageView page=scene.pages[m.page];
        ulong offset=scene.offsets[m.page];
        if (offset==~(ulong)0) continue;
        page.rgba=(page.windowed?scene.packet:scene.atlas)+offset;
#else
        const auto& page=scene.pages[m.page];
        if (!page.rgba) continue;
#endif
        if (scene.front && m.foreground && !foreground) {
            // The split may be inside a group. Resolve the background without
            // actually closing the open groups needed for the complete image.
            Color back=dst;
            if (grouped) back=closeGroups(&stack,scene.groups,dst,0);
            *backgrounds=plus(*backgrounds,back);
            foreground=true;
        }
        if (grouped) dst=enterGroup(&stack,scene.groups,m.group,dst);
        Color c=tintColor(fetch(page,u,v,scene.nearest!=0,tri.footprint,m.patch),m.light,m.dark);
        dst=blend(dst,c,m.blend,m.amount);
        if (foreground) coverage=c.a+coverage*(1-c.a);
    }
    if (grouped) dst=closeGroups(&stack,scene.groups,dst,0);
    if (scene.front && !foreground) *backgrounds=plus(*backgrounds,dst);
    *opacity+=coverage;
    return dst;
}

// Residual subtraction happens *after* AA resolve. Keep all backdrop
// samples if even one foreground sample touches the pixel.
SAE_INLINE bool touchesFront(SAE_IN(Scene) scene,Tile tile,int x,int y) {
    for (unsigned i=tile.firstFront;i<tile.count;++i) {
        SAE_IN(Triangle) tri=scene.triangles[scene.refs[tile.start+i]];
        if (!scene.materials[tri.material].foreground) continue;
        for (int j=0;j<scene.samples;++j) {
            float dx,dy,u,v;
            sampleOffset(scene.samples,j,&dx,&dy);
            if (coords(tri,x+dx,y+dy,&u,&v)) return true;
        }
    }
    return false;
}

SAE_INLINE Color shade(SAE_IN(Scene) scene,Tile tile,int x,int y,bool grouped) {
    Color color={0},backgrounds={0};
    float opacity=0;
    if (!tile.count || (scene.front && tile.firstFront && !touchesFront(scene,tile,x,y))) return color;
    for (int i=0;i<scene.samples;++i) {
        float dx,dy;
        sampleOffset(scene.samples,i,&dx,&dy);
        color=plus(color,evaluate(scene,tile,x+dx,y+dy,&backgrounds,&opacity,grouped));
    }
    float inv=1.f/scene.samples;
    color=scale(color,inv);
    if (scene.front) color=residual(color,scale(backgrounds,inv),opacity*inv,scene.quantum);
    // Resolve samples and backdrop subtraction in premultiplied space first.
    if (scene.straight && color.a>0) {
        color.r/=color.a;color.g/=color.a;color.b/=color.a;
    }
    return color;
}
#ifdef SAE_PACKET
#include "layout.h"
// Both buffer-based kernels read the same packet and write AE's pitched BGRA world.
SAE_INLINE void rasterize(SAE_GLOBAL const uchar* packet,SAE_GLOBAL const uchar* atlas,
                          SAE_GLOBAL uchar* dst,SAE_UNIFORM(Dispatch) d,int x,int y,int tileSize,bool grouped) {
    if (x>=d.width || y>=d.height) return;
    Scene scene={(SAE_GLOBAL const Triangle*)(packet+d.triangles),
                 (SAE_GLOBAL const Material*)(packet+d.materials),
                 (SAE_GLOBAL const unsigned*)(packet+d.refs),
                 (SAE_GLOBAL const PageView*)(packet+d.pages),
                 d.samples,d.nearest,d.front,d.straight,
                 (SAE_GLOBAL const SaGroup*)(packet+d.groups),d.quantum,
                 (SAE_GLOBAL const ulong*)(packet+d.offsets),atlas,packet};
    SAE_GLOBAL const Tile* tiles=(SAE_GLOBAL const Tile*)(packet+d.tiles);
    Tile tile=tiles[(y/tileSize)*d.columns+x/tileSize];
    Color c=shade(scene,tile,x,y,grouped);
    SAE_GLOBAL Color* row=(SAE_GLOBAL Color*)(dst+(size_t)y*d.stride);
    row[x]=rgba(c.b,c.g,c.r,c.a);
}
#undef SAE_PACKET
#undef SAE_UNIFORM
#undef floorf
#undef ceilf
#undef fminf
#undef fmaxf
#undef fabsf
#undef sqrtf
#else
#ifndef __CUDACC__
inline Color pixel(const Scene& scene,Tile tile,int x,int y) {
    return shade(scene,tile,x,y,scene.groups!=nullptr);
}
#endif
}}
#endif
#undef SAE_INLINE
#undef SAE_GLOBAL
#undef SAE_THREAD
#undef SAE_IN
#undef SAE_DEFAULT
