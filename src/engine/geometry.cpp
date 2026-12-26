#include "sae/geometry.h"
#include <algorithm>

namespace sae {
void Bounds::add(Vec2 p) {
    left=std::min(left,p.x); top=std::min(top,p.y);
    right=std::max(right,p.x); bottom=std::max(bottom,p.y);
}
void Bounds::add(Bounds b) {
    if (b.valid()) { add(Vec2{b.left,b.top}); add(Vec2{b.right,b.bottom}); }
}
Transform Transform::raster(float sx,float sy,float left,float top) const {
    return {a*sx,b*sx,c*sy,d*sy,x*sx-left,y*sy-top};
}

Vec2 Placement::pivot(Bounds reference) const {
    if (anchor!=Anchor::center || !reference.valid()) return {};
    return {(reference.left+reference.right)*.5f,(reference.top+reference.bottom)*.5f};
}

Transform Placement::matrix(Bounds reference) const {
    float radians=rotation*0.0174532925199433f;
    float co=std::cos(radians),si=std::sin(radians);
    float sx=flipX?-scale:scale, sy=flipY?scale:-scale;
    Transform layer{co*sx,-si*sy,si*sx,co*sy,x,y};
    auto p=pivot(reference);
    layer.x-=layer.a*p.x+layer.b*p.y;
    layer.y-=layer.c*p.x+layer.d*p.y;
    return layer;
}

Pin decompose(const SaMatrix& m,const Transform& t) {
    // Flip the local Y basis as well, so an unmirrored rest pose has positive scales.
    float a=t.a*m.a+t.b*m.c, b=-(t.a*m.b+t.b*m.d);
    float c=t.c*m.a+t.d*m.c, d=-(t.c*m.b+t.d*m.d);
    float sx=std::hypot(a,c);
    float sy=sx>1e-8f?(a*d-b*c)/sx:std::hypot(b,d);
    float angle=sx>1e-8f?std::atan2(c,a):std::atan2(-b,d);
    return {t.map(m.x,m.y),angle*57.295779513f,sx*100,sy*100,m.active!=0};
}
float unwrap(float previous,float rotation) {
    return previous+std::remainder(rotation-previous,360.f);
}
Bounds measure(const SaFrame& f,const Transform& t) {
    Bounds bounds;
    for (uint32_t i=0;i<f.vertex_count;++i) bounds.add(t.map(f.vertices[i].x,f.vertices[i].y));
    return bounds;
}
Transform fit(Bounds b,int width,int height,float coverage) {
    float scale=b.valid()?coverage*std::min(width/b.width(),height/b.height()):1;
    return Placement{width*.5f,height*.5f,scale}.matrix(b);
}
}
