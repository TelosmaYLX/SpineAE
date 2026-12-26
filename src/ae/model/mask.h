#pragma once
#include "sae/engine.h"

namespace sae::ae {
// Input uses relative tangents. Both suites repeat vertex zero for closed paths.
template<class VertexAt>
CubicPath maskCubics(int segments,bool closed,int width,int height,VertexAt vertexAt) {
    CubicPath path;
    if (segments<1) return path;
    path.closed=closed;
    path.vertices.reserve(2+size_t(segments)*6);
    auto add=[&](double x,double y) {
        path.vertices.push_back(float(x-width*.5));
        path.vertices.push_back(float(y-height*.5));
    };
    auto a=vertexAt(0);
    add(a.x,a.y);
    for (int i=1;i<=segments;++i) {
        auto b=vertexAt(i);
        add(a.x+a.tan_out_x,a.y+a.tan_out_y);
        add(b.x+b.tan_in_x,b.y+b.tan_in_y);
        add(b.x,b.y);
        a=b;
    }
    return path;
}
}
