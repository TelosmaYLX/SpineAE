#pragma once
// Shared CPU/CUDA sample math. Input UVs are normalized. Output is premultiplied.
#ifdef __CUDACC__
#define SAE_INLINE __device__ __forceinline__
#else
#include <cmath>
#define SAE_INLINE inline
#endif

namespace sae { namespace raster {
using Color=SaColor;
SAE_INLINE Color plus(Color x,Color y) {
    return {x.r+y.r,x.g+y.g,x.b+y.b,x.a+y.a};
}
SAE_INLINE Color scale(Color x,float y) { return {x.r*y,x.g*y,x.b*y,x.a*y}; }
SAE_INLINE Color lerp(Color a,Color b,float t) {
    return {a.r+(b.r-a.r)*t,a.g+(b.g-a.g)*t,a.b+(b.b-a.b)*t,a.a+(b.a-a.a)*t};
}
SAE_INLINE float saturate(float x) { return x<0?0:(x>1?1:x); }
SAE_INLINE Color texel(const PageView& tex,unsigned pixel,bool pma) {
    if (tex.blockShift) {
        auto base=reinterpret_cast<const unsigned*>(tex.rgba)[(pixel>>tex.blockShift)-tex.firstBlock];
        if (!base) return {};
        pixel=base-tex.skippedTexels+(pixel&((1u<<tex.blockShift)-1));
    }
    auto* p=tex.rgba+4ull*pixel*tex.channelBytes;
    Color c;
    if (tex.channelBytes==4) c=*reinterpret_cast<const Color*>(p);
    else if (tex.channelBytes==2) {
        auto* v=reinterpret_cast<const unsigned short*>(p);
        constexpr float s=1.f/65535;
        c={v[0]*s,v[1]*s,v[2]*s,v[3]*s};
    } else {
        constexpr float s=1.f/255;
        c={p[0]*s,p[1]*s,p[2]*s,p[3]*s};
    }
    if (!pma) { c.r*=c.a;c.g*=c.a;c.b*=c.a; }
    return c;
}
SAE_INLINE Color texelAt(const PageView& tex,int x,int y,bool pma) {
    long long stride=tex.format==SA_PIXEL_AE_ARGB8?4ll:tex.format==SA_PIXEL_AE_ARGB16?8ll:
                     (tex.format==SA_PIXEL_AE_ARGB32F || tex.format==SA_PIXEL_AE_BGRA32F)?16ll:4ll*tex.channelBytes;
    long long row=tex.rowBytes?static_cast<long long>(tex.rowBytes):static_cast<long long>(tex.width)*stride;
    auto* p=tex.rgba+static_cast<long long>(y)*row+static_cast<long long>(x)*stride;
    Color c{};
    if (tex.format==SA_PIXEL_AE_ARGB8) {
        constexpr float s=1.f/255.f;
        c={p[1]*s,p[2]*s,p[3]*s,p[0]*s};
    } else if (tex.format==SA_PIXEL_AE_ARGB16) {
        auto* v=reinterpret_cast<const unsigned short*>(p);
        constexpr float s=1.f/32768.f;
        c={v[1]*s,v[2]*s,v[3]*s,v[0]*s};
    } else if (tex.format==SA_PIXEL_AE_ARGB32F) {
        auto* v=reinterpret_cast<const float*>(p);
        c={v[1],v[2],v[3],v[0]};
    } else if (tex.format==SA_PIXEL_AE_BGRA32F) {
        auto* v=reinterpret_cast<const float*>(p);
        c={v[2],v[1],v[0],v[3]};
    } else if (tex.channelBytes==4) {
        c=*reinterpret_cast<const Color*>(p);
    } else if (tex.channelBytes==2) {
        auto* v=reinterpret_cast<const unsigned short*>(p);
        constexpr float s=1.f/65535.f;
        c={v[0]*s,v[1]*s,v[2]*s,v[3]*s};
    } else {
        constexpr float s=1.f/255.f;
        c={p[0]*s,p[1]*s,p[2]*s,p[3]*s};
    }
    if (!pma) { c.r*=c.a;c.g*=c.a;c.b*=c.a; }
    return c;
}
SAE_INLINE Color fetchWindowed(const PageView& page,float u,float v,bool nearest) {
    float rw=page.refWidth>0?page.refWidth:float(page.width);
    float rh=page.refHeight>0?page.refHeight:float(page.height);
    if (!page.rgba || page.width<=0 || page.height<=0 || rw<=0 || rh<=0) return {};
    constexpr float eps=1e-4f;
    if (u<-eps || u>1.f+eps || v<-eps || v>1.f+eps) return {};
    u=saturate(u);
    v=saturate(v);
    int maxX=int(ceilf(rw))-1; if (maxX<0) maxX=0;
    int maxY=int(ceilf(rh))-1; if (maxY<0) maxY=0;
    bool pma=page.pma!=0;
    auto sampleRef=[&](int gx,int gy) -> Color {
        int cx=gx<0?0:(gx>maxX?maxX:gx);
        int cy=gy<0?0:(gy>maxY?maxY:gy);
        int lx=cx-page.originX, ly=cy-page.originY;
        if (lx<0 || lx>=page.width || ly<0 || ly>=page.height) return {};
        return texelAt(page,lx,ly,pma);
    };
    float px=u*rw, py=v*rh;
    if (nearest) return sampleRef(int(floorf(px)),int(floorf(py)));
    px-=.5f; py-=.5f;
    int i=int(floorf(px)), j=int(floorf(py));
    float fx=px-i, fy=py-j;
    return lerp(lerp(sampleRef(i,j),sampleRef(i+1,j),fx),
                lerp(sampleRef(i,j+1),sampleRef(i+1,j+1),fx),fy);
}
SAE_INLINE int wrap(int x,int n,bool repeat) {
    return x<0?(repeat?n-1:0):x>=n?(repeat?0:n-1):x;
}
SAE_INLINE Color level(const PageView& page,unsigned start,int pitch,int w,int h,bool pma,
                       float u,float v,bool nearest) {
    bool rx=page.repeat&1,ry=page.repeat&2;
    float x=(rx?u-floorf(u):saturate(u))*w,y=(ry?v-floorf(v):saturate(v))*h;
    if (nearest) return texel(page,start+wrap(int(y),h,ry)*pitch+wrap(int(x),w,rx),pma);
    x-=.5f;y-=.5f;
    int i=int(floorf(x)),j=int(floorf(y));
    int x0=wrap(i,w,rx),x1=wrap(i+1,w,rx);
    unsigned a=start+wrap(j,h,ry)*pitch,b=start+wrap(j+1,h,ry)*pitch;
    return lerp(lerp(texel(page,a+x0,pma),texel(page,a+x1,pma),x-i),
                lerp(texel(page,b+x0,pma),texel(page,b+x1,pma),x-i),y-j);
}
SAE_INLINE Color fetch(const PageView& page,float u,float v,bool nearest,float lod=0,SaPatch patch={}) {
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
    auto next=patch.offset;
    bool pma=page.pma;
    while (lod>=1 && (w>1 || h>1)) {
        start=next;
        pitch=w=w>1?w/2:1;h=h>1?h/2:1;
        next+=w*h;
        pma=true;
        lod-=1;
    }
    auto c=level(page,start,pitch,w,h,pma,u,v,page.minNearest);
    if (lod<=0 || (w==1 && h==1)) return c;
    w=w>1?w/2:1;h=h>1?h/2:1;
    return lerp(c,level(page,next,w,w,h,true,u,v,page.minNearest),lod);
}

template<class Paint>
SAE_INLINE Color tint(Color c,const Paint& m) {
    Color l=m.light, d=m.dark;
    return {(c.r*l.r+(c.a-c.r)*d.r)*l.a,
            (c.g*l.g+(c.a-c.g)*d.g)*l.a,
            (c.b*l.b+(c.a-c.b)*d.b)*l.a,c.a*l.a};
}

#include "blend.h"

// Solve front OVER back = full. Opaque backgrounds allow extra coverage for
// darkening blend modes. A translucent background may require signed float RGB.
SAE_INLINE float fitChannel(float pass,float full,float back) {
    if (back>0 && full<back*pass) return full/back;
    if (back<1 && 1-full<(1-back)*pass) return (1-full)/(1-back);
    return pass;
}
SAE_INLINE Color residual(Color full,Color back,float coverage,float quantum=0) {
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
    return {full.r-pass*back.r,full.g-pass*back.g,full.b-pass*back.b,1-pass};
}

SAE_INLINE float edge(const SaVertex& a,const SaVertex& b,float x,float y) {
    return (b.x-a.x)*(y-a.y)-(b.y-a.y)*(x-a.x);
}
SAE_INLINE bool inside(float w,const SaVertex& a,const SaVertex& b) {
    return w>0 || (w==0 && (b.y<a.y || (b.y==a.y && b.x>a.x)));
}
SAE_INLINE bool coords(const Triangle& tri,float x,float y,float& u,float& v) {
    auto& a=tri.v[0]; auto& b=tri.v[1]; auto& c=tri.v[2];
    float w0=edge(b,c,x,y);
    if (!inside(w0,b,c)) return false;
    float w1=edge(c,a,x,y);
    if (!inside(w1,c,a)) return false;
    float w2=edge(a,b,x,y);
    if (!inside(w2,a,b)) return false;
    float inv=1/(w0+w1+w2);
    u=(a.u*w0+b.u*w1+c.u*w2)*inv;
    v=(a.v*w0+b.v*w1+c.v*w2)*inv;
    return true;
}
SAE_INLINE void sampleOffset(int count,int sample,float& dx,float& dy) {
    if (count==1) { dx=.5f; dy=.5f; return; }
    if (count==2) { dx=dy=sample?.75f:.25f; return; }
    dx=sample==0?.375f:sample==1?.875f:sample==2?.125f:.625f;
    dy=.125f+sample*.25f;
}

struct Scene {
    const Triangle* triangles;
    const Material* materials;
    const unsigned* refs;
    const PageView* pages;
    int samples,nearest,front,straight;
    const SaGroup* groups;
    float quantum=0;
};

// Per-sample isolation for nested runs. A triangle outside this pixel does not
// start or end a group. Walk to the common ancestor of consecutive hits instead.
struct Layers {
    Color saved[SA_MAX_DEPTH];
    unsigned current;
    SAE_INLINE Color close(const SaGroup* groups,Color c,unsigned parent) const {
        for (unsigned i=current;i!=parent;) {
            const auto& g=groups[i-1];
            c=blend(saved[g.depth-1],tint(c,g),g.blend,g.amount);
            i=g.parent;
        }
        return c;
    }
    SAE_INLINE void enter(const SaGroup* groups,unsigned next,Color& dst) {
        if (current==next) return;
        unsigned a=current,b=next;
        while (a!=b) {
            if (!b || (a && groups[a-1].depth>=groups[b-1].depth)) a=groups[a-1].parent;
            else b=groups[b-1].parent;
        }
        dst=close(groups,dst,a);
        unsigned depth=a?groups[a-1].depth:0;
        unsigned target=next?groups[next-1].depth:0;
        while (depth<target) {
            saved[depth++]=dst;
            dst={};
        }
        current=next;
    }
};

template<bool Grouped>
SAE_INLINE Color evaluate(const Scene& scene,Tile tile,float x,float y,Color& backgrounds,float& opacity) {
    Color dst{};
    Layers stack;
    stack.current=0;
    float coverage=0;
    bool foreground=false;
    for (unsigned i=tile.start;i<tile.start+tile.count;++i) {
        const auto& tri=scene.triangles[scene.refs[i]];
        float u,v;
        if (!coords(tri,x,y,u,v)) continue;
        auto& m=scene.materials[tri.material];
        const auto& page=scene.pages[m.page];
        if (!page.rgba) continue;
        if (scene.front && m.foreground && !foreground) {
            // The split may be inside a group. Resolve the background without
            // actually closing the open groups needed for the complete image.
            backgrounds=plus(backgrounds,Grouped?stack.close(scene.groups,dst,0):dst);
            foreground=true;
        }
        if constexpr (Grouped) stack.enter(scene.groups,m.group,dst);
        auto c=tint(fetch(page,u,v,scene.nearest!=0,tri.footprint,m.patch),m);
        dst=blend(dst,c,m.blend,m.amount);
        if (foreground) coverage=c.a+coverage*(1-c.a);
    }
    if constexpr (Grouped) dst=stack.close(scene.groups,dst,0);
    if (scene.front && !foreground) backgrounds=plus(backgrounds,dst);
    opacity+=coverage;
    return dst;
}

// Residual subtraction happens *after* AA resolve. Keep all backdrop
// samples if even one foreground sample touches the pixel.
SAE_INLINE bool touchesFront(const Scene& scene,Tile tile,int x,int y) {
    for (unsigned i=tile.firstFront;i<tile.count;++i) {
        const auto& tri=scene.triangles[scene.refs[tile.start+i]];
        if (!scene.materials[tri.material].foreground) continue;
        for (int j=0;j<scene.samples;++j) {
            float dx,dy,u,v;
            sampleOffset(scene.samples,j,dx,dy);
            if (coords(tri,x+dx,y+dy,u,v)) return true;
        }
    }
    return false;
}

template<bool Grouped>
SAE_INLINE Color shade(const Scene& scene,Tile tile,int x,int y) {
    Color color{},backgrounds{};
    float opacity=0;
    if (!tile.count || (scene.front && tile.firstFront && !touchesFront(scene,tile,x,y))) return color;
    for (int i=0;i<scene.samples;++i) {
        float dx,dy;
        sampleOffset(scene.samples,i,dx,dy);
        color=plus(color,evaluate<Grouped>(scene,tile,x+dx,y+dy,backgrounds,opacity));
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
#ifndef __CUDACC__
inline Color pixel(const Scene& scene,Tile tile,int x,int y) {
    return scene.groups?shade<true>(scene,tile,x,y):shade<false>(scene,tile,x,y);
}
#endif
}}
#undef SAE_INLINE
