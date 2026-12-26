#pragma once
#include "effect/effect.h"
#include <cmath>

namespace sae::ae::effect {
// A singular layer/camera is a transient viewer state, not an effect error.
struct NoProjection {};
class ViewerTransform {
    PF_FloatMatrix forward{},inverse{};
    double x,y,ux,uy,vx,vy,det;
    static Vec2 point(double a,double b) {
        if (!(std::abs(a)<1e12 && std::abs(b)<1e12)) throw NoProjection{};
        return {float(a),float(b)};
    }
public:
    ViewerTransform(const PF_InData& in,PF_EventExtra& e) {
        auto& c=e.cbs;
        A_long exists=0;
        if (!c.get_layer2comp_xform || !c.get_comp2layer_xform || !c.frame_to_source ||
            c.get_layer2comp_xform(c.refcon,e.contextH,in.current_time,in.time_scale,&forward) ||
            c.get_comp2layer_xform(c.refcon,e.contextH,in.current_time,in.time_scale,&exists,&inverse) || !exists)
            throw NoProjection{};
        // Pan, zoom and pixel aspect form an affine map. Only bounded viewer
        // probes pass through 16.16, never bone positions or projected pixels.
        constexpr int step=128;
        auto probe=[&](int i,int j) {
            PF_FixedPoint p{};
            p.x=i*65536;p.y=j*65536;
            if (c.frame_to_source(c.refcon,e.contextH,&p) || p.x==INT32_MIN || p.y==INT32_MIN ||
                p.x==INT32_MAX || p.y==INT32_MAX) throw NoProjection{};
            return p;
        };
        auto o=probe(0,0),a=probe(step,0),b=probe(0,step);
        x=o.x/65536.;y=o.y/65536.;
        ux=(a.x/65536.-x)/step;uy=(a.y/65536.-y)/step;
        vx=(b.x/65536.-x)/step;vy=(b.y/65536.-y)/step;
        det=ux*vy-uy*vx;
        if (!det) throw NoProjection{};
    }
    Vec2 project(Vec2 p) const {
        auto& m=forward.mat;
        double w=p.x*m[0][2]+p.y*m[1][2]+m[2][2];
        if (!w) throw NoProjection{};
        double a=(p.x*m[0][0]+p.y*m[1][0]+m[2][0])/w-x;
        double b=(p.x*m[0][1]+p.y*m[1][1]+m[2][1])/w-y;
        return point((a*vy-b*vx)/det,(b*ux-a*uy)/det);
    }
    Vec2 toLayer(Vec2 p) const {
        auto& m=inverse.mat;
        double a=x+p.x*ux+p.y*vx,b=y+p.x*uy+p.y*vy;
        double w=a*m[0][2]+b*m[1][2]+m[2][2];
        if (!w) throw NoProjection{};
        return point((a*m[0][0]+b*m[1][0]+m[2][0])/w,(a*m[0][1]+b*m[1][1]+m[2][1])/w);
    }
};
}
