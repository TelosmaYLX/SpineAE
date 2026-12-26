#pragma once
#include "sae/runtime.h"
#include <cmath>
#include <limits>
#include <vector>

namespace sae {
struct Vec2 { float x,y; };
struct Bounds {
    float left=INFINITY, top=INFINITY, right=-INFINITY, bottom=-INFINITY;
    void add(Vec2 p);
    void add(Bounds b);
    bool valid() const { return left<right && top<bottom; }
    float width() const { return right-left; }
    float height() const { return bottom-top; }
};
struct Transform {
    float a=1,b=0,c=0,d=1,x=0,y=0;
    Vec2 map(float u,float v) const { return {a*u+b*v+x,c*u+d*v+y}; }
    Transform raster(float sx,float sy,float left=0,float top=0) const;
};
enum class Anchor { origin, center, bottomCenter };
struct Placement {
    float x=0,y=0,scale=1,rotation=0;
    bool flipX=false,flipY=false;
    Anchor anchor=Anchor::center;
    Vec2 pivot(Bounds reference) const;
    Transform matrix(Bounds reference) const;
};
struct Pin {
    Vec2 position;
    float rotation,scaleX,scaleY;
    bool active;
    double z=0;
};
Pin decompose(const SaMatrix& bone,const Transform& layer);
float unwrap(float previous,float rotation);
Bounds measure(const SaFrame& frame,const Transform& transform={});
Transform fit(Bounds bounds,int width,int height,float coverage=.9f);
}
