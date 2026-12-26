#pragma once
#include "sae/runtime.h"
#include <algorithm>
#include <vector>
#include <cmath>
#include <stdexcept>

struct SaRuntime {};

namespace adapter {
// Additive edits feed the constraint solver. Hold absolute targets until it finishes.
inline bool collectTakeovers(const SaBoneControl* bones,int32_t count,std::vector<SaBoneControl>& post) {
    bool additive=false;
    for (int32_t i=0;i<count;++i) {
        const auto& b=bones[i];
        if (b.mode==SA_BONE_ADDITIVE) additive=true;
        else if (b.mode==SA_BONE_TAKEOVER && b.mix>0 && std::isfinite(b.x) && std::isfinite(b.y) &&
                 std::isfinite(b.a) && std::isfinite(b.b) && std::isfinite(b.c) && std::isfinite(b.d))
            post.push_back(b);
    }
    return additive;
}
struct BoneLocalState { float x,y,rotation,scaleX,scaleY,shearX,shearY; };
struct PostIk {
    int32_t index,targetIdx;
    float localX,localY,desiredWx,desiredWy,mix;
};
inline bool computeIkOverride(const SaIkTarget& ov,bool hasParent,
                              float px,float py,float pa,float pb,float pc,float pd,
                              float curLocalX,float curLocalY,
                              float curTargetWx,float curTargetWy,
                              float tipWx,float tipWy,float curMix,
                              PostIk& out) {
    float w=std::clamp(ov.mix,0.f,1.f);
    if (w<=0.f || !std::isfinite(ov.x) || !std::isfinite(ov.y)) return false;
    auto toLocal=[&](float wx,float wy,bool isDelta,float& lx,float& ly)->bool {
        if (!hasParent) { lx=wx; ly=wy; return true; }
        float det=pa*pd-pb*pc;
        if (std::fabs(det)<=1e-12f) return false;
        float dx=isDelta?wx:(wx-px), dy=isDelta?wy:(wy-py);
        lx=(dx*pd-dy*pb)/det;
        ly=(dy*pa-dx*pc)/det;
        return true;
    };
    float lx=0,ly=0;
    if (ov.mode==SA_BONE_ADDITIVE) {
        if (curMix<=1e-4f) {
            // An inactive IK (mix=0) starts from the current animated effector tip instead of a faraway setup target.
            out.desiredWx=tipWx+ov.x;
            out.desiredWy=tipWy+ov.y;
            if (!toLocal(out.desiredWx,out.desiredWy,false,lx,ly)) return false;
            out.localX=lx; out.localY=ly;
            out.mix=w;
            return true;
        }
        if (!toLocal(ov.x,ov.y,true,lx,ly)) return false;
        out.desiredWx=curTargetWx+ov.x*w;
        out.desiredWy=curTargetWy+ov.y*w;
        out.localX=curLocalX+lx*w;
        out.localY=curLocalY+ly*w;
        out.mix=curMix;
        return true;
    }
    if (!toLocal(ov.x,ov.y,false,lx,ly)) return false;
    if (curMix<=1e-4f) {
        out.desiredWx=ov.x;
        out.desiredWy=ov.y;
        out.localX=lx; out.localY=ly;
        out.mix=w;
    } else {
        out.desiredWx=curTargetWx+(ov.x-curTargetWx)*w;
        out.desiredWy=curTargetWy+(ov.y-curTargetWy)*w;
        out.localX=curLocalX+(lx-curLocalX)*w;
        out.localY=curLocalY+(ly-curLocalY)*w;
        out.mix=curMix+(1.f-curMix)*w;
    }
    return true;
}
inline float wrapDegrees(float d) { return float(std::remainder(double(d),360.)); }
inline bool applyBoneOverride(const SaBoneControl& ov,bool hasParent,
                              float px,float py,float pa,float pb,float pc,float pd,
                              BoneLocalState& s) {
    float w=std::clamp(ov.mix,0.f,1.f);
    if (w<=0.f || !std::isfinite(ov.x) || !std::isfinite(ov.y)) return false;
    if (ov.mode==SA_BONE_ADDITIVE) {
        if (!std::isfinite(ov.a) || !std::isfinite(ov.b) || !std::isfinite(ov.c)) return false;
        float dlx=ov.x,dly=ov.y,rotSign=1.f;
        if (hasParent) {
            float detP=pa*pd-pb*pc;
            if (std::fabs(detP)<=1e-12f) return false;
            float inv=1.f/detP;
            dlx=(ov.x*pd-ov.y*pb)*inv;
            dly=(-ov.x*pc+ov.y*pa)*inv;
            if (detP<0.f) rotSign=-1.f;
        }
        s.x+=dlx*w;
        s.y+=dly*w;
        s.rotation+=ov.a*rotSign*w;
        s.scaleX*=1.f+(ov.b-1.f)*w;
        s.scaleY*=1.f+(ov.c-1.f)*w;
        return true;
    }
    if (!std::isfinite(ov.a) || !std::isfinite(ov.b) || !std::isfinite(ov.c) || !std::isfinite(ov.d)) return false;
    float lx=ov.x,ly=ov.y,la=ov.a,lb=ov.b,lc=ov.c,ld=ov.d;
    if (hasParent) {
        float detP=pa*pd-pb*pc;
        if (std::fabs(detP)<=1e-12f) return false;
        float inv=1.f/detP;
        float dx=ov.x-px,dy=ov.y-py;
        lx=(dx*pd-dy*pb)*inv;
        ly=(-dx*pc+dy*pa)*inv;
        la=(ov.a*pd-ov.c*pb)*inv;
        lb=(ov.b*pd-ov.d*pb)*inv;
        lc=(-ov.a*pc+ov.c*pa)*inv;
        ld=(-ov.b*pc+ov.d*pa)*inv;
    }
    float sx=std::hypot(la,lc);
    float syMag=std::hypot(lb,ld);
    float detL=la*ld-lb*lc;
    float signY=detL<0.f?-1.f:1.f;
    float rotRad=sx>1e-6f?std::atan2(lc,la):std::atan2(-lb*signY,ld*signY);
    float yRad=syMag>1e-6f?std::atan2(ld*signY,lb*signY):(rotRad+1.57079632679f);
    float lrot=rotRad*57.295779513f;
    float lsx=sx,lsy=syMag*signY;
    float lshearY=wrapDegrees((yRad-(rotRad+1.57079632679f))*57.295779513f);
    if (s.scaleX<0.f && lsx>0.f) {
        lsx=-lsx; lsy=-lsy; lrot=wrapDegrees(lrot+180.f);
    }
    s.x+=(lx-s.x)*w;
    s.y+=(ly-s.y)*w;
    s.rotation+=wrapDegrees(lrot-s.rotation)*w;
    s.scaleX+=(lsx-s.scaleX)*w;
    s.scaleY+=(lsy-s.scaleY)*w;
    s.shearX*=1.f-w;
    s.shearY+=wrapDegrees(lshearY-s.shearY)*w;
    return true;
}
inline float constraintMix(const SaConstraintControl& d,float original) {
    return d.takeover?d.mix:original*d.mix;
}
struct FrameBuffers {
    struct RegionView {
        int page;
        SaPatch patch;
        SaUvMap map;
        bool halfTurn;

        SaUvMap identity() const { return {1,0,0, 0,1,0, map.width,map.height}; }

        // Rotate around the packed rectangle, never around the whole sheet.
        void turn(const float* src,float* dst,size_t length) const {
            float u=(2.f*patch.x+patch.w)/patch.pageWidth;
            float v=(2.f*patch.y+patch.h)/patch.pageHeight;
            for (size_t i=0;i<length;i+=2) {
                dst[i]=u-src[i];
                dst[i+1]=v-src[i+1];
            }
        }
    };
    std::vector<RegionView> regions;
    SaRegion addRegion(SaRegion r) {
        // All runtimes support 0/90 for both meshes and quads. Keep the extra
        // half turn in the adapter so both use the same geometry and trim.
        bool half=r.degrees==180 || r.degrees==270;
        if (half) r.degrees-=180;
        bool rotate=r.degrees==90;
        SaPatch patch{r.x,r.y,rotate?r.height:r.width,rotate?r.width:r.height,r.mip,r.page_width,r.page_height};
        int ow=r.original_width>0?r.original_width:r.width;
        int oh=r.original_height>0?r.original_height:r.height;
        float left=float(r.offset_x),top=float(oh-r.offset_y-r.height);
        // From packed atlas UV to the original (untrimmed, top-down) image.
        float sign=half?-1.f:1.f;
        float pw=sign*r.page_width,ph=sign*r.page_height;
        float x=half?float(r.x)+patch.w:-float(r.x);
        float y=half?float(r.y)+patch.h:-float(r.y);
        SaUvMap map=rotate?
            SaUvMap{0,-ph/ow,(left+r.width-y)/ow,pw/oh,0,(top+x)/oh,ow,oh}:
            SaUvMap{pw/ow,0,(left+x)/ow,0,ph/oh,(top+y)/oh,ow,oh};
        regions.push_back({r.page,patch,map,half});
        return r;
    }
    static void computeUncroppedQuad(float x,float y,float scaleX,float scaleY,float rotation,float width,float height,
                                     float bx,float by,float ba,float bb,float bc,float bd,
                                     float outXY[8],float outUV[8],bool legacy35Order) {
        float lx=-width*.5f*scaleX, ly=-height*.5f*scaleY;
        float lx2=-lx, ly2=-ly;
        float rad=rotation*0.017453292519943295f;
        float cs=std::cos(rad), sn=std::sin(rad);
        auto corner=[&](float cx,float cy,float& wx,float& wy) {
            float ox=cx*cs-cy*sn+x, oy=cy*cs+cx*sn+y;
            wx=ox*ba+oy*bb+bx;
            wy=ox*bc+oy*bd+by;
        };
        float blX,blY,ulX,ulY,urX,urY,brX,brY;
        corner(lx,ly,blX,blY);
        corner(lx,ly2,ulX,ulY);
        corner(lx2,ly2,urX,urY);
        corner(lx2,ly,brX,brY);
        if (legacy35Order) {
            outXY[0]=blX; outXY[1]=blY; outUV[0]=0; outUV[1]=1;
            outXY[2]=ulX; outXY[3]=ulY; outUV[2]=0; outUV[3]=0;
            outXY[4]=urX; outXY[5]=urY; outUV[4]=1; outUV[5]=0;
            outXY[6]=brX; outXY[7]=brY; outUV[6]=1; outUV[7]=1;
        } else {
            outXY[0]=brX; outXY[1]=brY; outUV[0]=1; outUV[1]=1;
            outXY[2]=blX; outXY[3]=blY; outUV[2]=0; outUV[3]=1;
            outXY[4]=ulX; outXY[5]=ulY; outUV[4]=0; outUV[5]=0;
            outXY[6]=urX; outXY[7]=urY; outUV[6]=1; outUV[7]=0;
        }
    }
    std::vector<SaVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<SaDraw> draws;
    std::vector<SaGroup> groups;
    std::vector<SaMatrix> bones, points;
    std::vector<SaEdge> edges;
    std::vector<SaMeshEdge> meshEdges;
    std::vector<SaCubic> paths;
    std::vector<SaOutline> outlines;
    std::vector<int> maskedSlots;
    std::vector<int32_t> order;

    void reset() {
        bones.clear(); points.clear(); edges.clear(); meshEdges.clear(); paths.clear(); maskedSlots.clear(); outlines.clear();
        vertices.clear(); indices.clear(); draws.clear(); groups.clear();
    }

    void addDraw(const float* coords,size_t length,const float* uv,const unsigned short* triangles,
                 size_t count,int texture,int slot,int position,int mode,SaColor light,SaColor dark,SaUvMap uvMap) {
        auto& region=regions.at(texture);
        SaDraw d{};
        d.start=uint32_t(indices.size()); d.count=uint32_t(count);
        d.page=region.page; d.slot=slot; d.order=position; d.blend=mode;
        d.light=light; d.dark=dark; d.patch=region.patch;
        d.region=texture; d.uv_map=uvMap;
        draws.push_back(d);
        uint32_t start=uint32_t(vertices.size());
        for (size_t i=0;i<length;i+=2) {
            SaVertex v{coords[i],coords[i+1],uv[i],uv[i+1]};
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.u) || !std::isfinite(v.v))
                throw std::runtime_error("附件坐标无效");
            vertices.push_back(v);
        }
        for (size_t i=0;i<count;++i) {
            auto index=start+triangles[i];
            if (index>=vertices.size()) throw std::runtime_error("三角形索引越界");
            indices.push_back(index);
        }
    }

    // Spine stores offsets into the XY array. Convert before leaving the runtime.
    template<class T> void addMeshEdges(const T* offsets,size_t count,size_t xyLength) {
        uint32_t base=uint32_t(vertices.size()-xyLength/2);
        for (size_t i=0;i+1<count;i+=2) {
            uint32_t a=offsets[i],b=offsets[i+1];
            if ((a|b)&1 || a>=xyLength || b>=xyLength || a==b) continue;
            meshEdges.push_back({base+a/2,base+b/2});
        }
    }

    void contour(const float* xy,size_t length,int slot,const char* name) {
        if (name && length>=6) outlines.push_back({name,slot,uint32_t(edges.size()),uint32_t(length/2),1,1});
        for (size_t j=0;j+1<length;j+=2) {
            size_t k=(j+2)%length;
            edges.push_back({xy[j],xy[j+1],xy[k],xy[k+1]});
        }
    }

    void maskGuide(int slot,const float* xy,int count) {
        maskedSlots.push_back(slot);
        for (int i=0;i+7<count;i+=6) {
            SaCubic curve{};
            curve.first=i==0;
            curve.rgba=0xff7f00ffu;
            for (int j=0;j<4;++j) {
                curve.x[j]=xy[i+2*j];
                curve.y[j]=xy[i+2*j+1];
            }
            paths.push_back(curve);
        }
    }
    bool masked(int slot) const {
        return std::find(maskedSlots.begin(),maskedSlots.end(),slot)!=maskedSlots.end();
    }

    void addPath(const float* xy,size_t n,bool closed,uint32_t rgba,int slot,const char* name) {
        // Spine stores a handle before the first knot and after the last.
        // Only closed paths use these handles, wrapping back to knot 1.
        size_t count=n/3-(closed?0:1);
        if (name && count) outlines.push_back({name,slot,uint32_t(paths.size()),uint32_t(count),closed,0});
        for (size_t k=0;k<count;++k) {
            SaCubic curve{};
            curve.rgba=rgba;
            curve.first=k==0;
            for (int j=0;j<4;++j) {
                size_t index=2*((1+3*k+j)%n);
                curve.x[j]=xy[index];
                curve.y[j]=xy[index+1];
            }
            paths.push_back(curve);
        }
    }

    void publish(SaFrame& frame) const {
        frame.bones=bones.data(); frame.bone_count=uint32_t(bones.size());
        frame.points=points.data(); frame.point_count=uint32_t(points.size());
        frame.order=order.data(); frame.slot_count=uint32_t(order.size());
        frame.vertices=vertices.data(); frame.vertex_count=uint32_t(vertices.size());
        frame.indices=indices.data(); frame.index_count=uint32_t(indices.size());
        frame.groups=groups.data(); frame.group_count=uint32_t(groups.size());
        frame.draws=draws.data(); frame.draw_count=uint32_t(draws.size());
        frame.outlines=outlines.data(); frame.outline_count=uint32_t(outlines.size());
        frame.paths=paths.data(); frame.path_count=uint32_t(paths.size());
        frame.mesh_edges=meshEdges.data(); frame.mesh_edge_count=uint32_t(meshEdges.size());
        frame.clip_edges=edges.data(); frame.edge_count=uint32_t(edges.size());
    }
};
}
