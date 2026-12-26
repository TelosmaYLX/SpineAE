#pragma once
#include "sae/runtime.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>
#include <stdexcept>

namespace adapter {
inline const SaTexturePlacement* placementFor(const SaSample& sample,int slot) {
    for (uint32_t i=0;i<sample.placement_count;++i)
        if (sample.placements[i].slot==slot) return sample.placements+i;
    return nullptr;
}

// Attachment space is in untrimmed pixels with Y down. All input arrays are
// borrowed from Spine. Only the scratch mesh is ever changed, before clipping.
struct ReplacementMesh {
    struct P {
        double x=0,y=0;
        P operator+(P b) const {return {x+b.x,y+b.y};}
        P operator-(P b) const {return {x-b.x,y-b.y};}
        P operator*(double k) const {return {x*k,y*k};}
        double dot(P b) const {return x*b.x+y*b.y;}
        double cross(P b) const {return x*b.y-y*b.x;}
    };
    struct Point {P local,world; bool boundary=false;};
    using Edge=std::pair<unsigned short,unsigned short>;
    std::vector<Edge> edges;
    std::vector<Point> points;
    std::vector<float> xy,uv;
    std::vector<unsigned short> indices;
    P origin,right,down;

    // Count undirected edges. Interior vertices can move independently of the
    // attachment and must not pull a free replacement around as they deform.
    void findBoundary(const unsigned short* triangles,size_t count) {
        edges.reserve(count);
        for (size_t i=0;i<count;i+=3) for (int k=0;k<3;++k) {
            auto a=triangles[i+k],b=triangles[i+(k+1)%3];
            if (a>=points.size()) throw std::runtime_error("Invalid mesh index");
            edges.push_back(std::minmax(a,b));
        }
        std::sort(edges.begin(),edges.end());
        size_t kept=0;
        for (size_t i=0;i<count;) {
            size_t j=i+1;
            while (j<count && edges[j]==edges[i]) ++j;
            if (j==i+1) {
                auto [a,b]=edges[i];
                points[a].boundary=points[b].boundary=true;
                edges[kept++]=edges[i];
            }
            i=j;
        }
        edges.resize(kept);
    }
    // Recover the two axes in the current pose, including flips.
    bool fit(const float* coords,const float* tex,SaUvMap map) {
        P center{},world{};
        size_t n=0;
        for (size_t i=0;i<points.size();++i) {
            double u=tex[2*i],v=tex[2*i+1];
            auto& p=points[i];
            p.local={(map.ua*u+map.ub*v+map.uc-.5)*map.width,(map.va*u+map.vb*v+map.vc-.5)*map.height};
            p.world={coords[2*i],coords[2*i+1]};
            if (!p.boundary) continue;
            ++n;
            center=center+p.local;
            world=world+p.world;
        }
        if (n<3) return false;
        center=center*(1./n);
        world=world*(1./n);
        double xx=0,yy=0,xySum=0;
        P wx{},wy{};
        for (auto& p:points) {
            if (!p.boundary) continue;
            auto a=p.local-center,b=p.world-world;
            xx+=a.x*a.x; yy+=a.y*a.y; xySum+=a.x*a.y;
            wx=wx+b*a.x; wy=wy+b*a.y;
        }
        double det=xx*yy-xySum*xySum;
        if (det<=1e-12*xx*yy) return false;
        right=(wx*yy-wy*xySum)*(1./det);
        down=(wy*xx-wx*xySum)*(1./det);
        origin=world-right*center.x-down*center.y;
        return true;
    }
    P rigid(P p) const {return origin+right*p.x+down*p.y;}

    // Interpolate already skinned vertices, so bone weights, physics and
    // animated vertex offsets follow the same barycentric coordinates.
    // Beyond the old contour extend the boundary displacement, not the UVs.
    P deform(P p,const unsigned short* triangles,size_t count) const {
        double best=INFINITY;
        P offset{};
        for (size_t i=0;i<count;i+=3) {
            auto a=triangles+i;
            const auto& v=points[a[0]];
            const auto& w=points[a[1]];
            const auto& z=points[a[2]];
            P e=w.local-v.local,f=z.local-v.local,q=p-v.local;
            double area=e.cross(f);
            if (area==0) continue;
            double b=q.cross(f)/area,c=e.cross(q)/area;
            if (b>=0 && c>=0 && b+c<=1)
                return v.world*(1-b-c)+w.world*b+z.world*c;
        }
        for (auto [a,b]:edges) {
            const auto& start=points[a];
            const auto& end=points[b];
            P edge=end.local-start.local;
            if (edge.dot(edge)==0) continue;
            double t=std::clamp((p-start.local).dot(edge)/edge.dot(edge),0.,1.);
            P local=start.local+edge*t,d=p-local;
            double distance=d.dot(d);
            if (distance<best) {
                best=distance;
                offset=start.world+(end.world-start.world)*t-rigid(local);
            }
        }
        return rigid(p)+offset;
    }
    // Sample the original deformation once in attachment UV space. Keep the
    // lattice fixed while animating the replacement, so keys cannot drag a
    // different part of the image across each original triangle.
    struct Warp {
        int cols=0,rows=0;
        std::vector<P> offsets;
        static std::array<double,4> basis(double x) {
            // Uniform cubic B-spline, with non-negative weights summing to one.
            double y=1-x;
            return {y*y*y/6,(4-6*x*x+3*x*x*x)/6,(4-6*y*y+3*y*y*y)/6,x*x*x/6};
        }
        P at(double u,double v) const {
            double x=u*cols,y=v*rows;
            int ix=int(x),iy=int(y);
            auto wx=basis(x-ix),wy=basis(y-iy);
            P delta{};
            for (int j=0;j<4;++j) {
                int base=std::clamp(iy+j-1,0,rows)*(cols+1);
                for (int i=0;i<4;++i)
                    delta=delta+offsets[base+std::clamp(ix+i-1,0,cols)]*(wx[i]*wy[j]);
            }
            return delta;
        }
    };
    Warp sampleWarp(const SaTexturePlacement& t,const SaUvMap& map,const unsigned short* triangles,size_t count) const {
        Warp warp;
        double det=right.cross(down);
        if (!map.width || !map.height || std::abs(det)<=1e-10*(right.dot(right)+down.dot(down))) return warp;
        // The original mesh sets the spatial frequency. Even subdivisions
        // include the center and avoid losing the middle pin of a sparse mesh.
        auto cells=[&](double aspect) {
            return 2*std::clamp(int(std::ceil(std::sqrt(points.size()*aspect)/2)),1,16);
        };
        // Spread the source field across oversized artwork. A narrower axis
        // keeps its original pixel spacing instead of amplifying transverse strain.
        double w=std::min(t.width,map.width),h=std::min(t.height,map.height);
        warp.cols=cells(w/h);
        warp.rows=cells(h/w);
        warp.offsets.reserve((warp.cols+1)*(warp.rows+1));
        for (int j=0;j<=warp.rows;++j) for (int i=0;i<=warp.cols;++i) {
            P p{(double(i)/warp.cols-.5)*w,(double(j)/warp.rows-.5)*h};
            P d=deform(p,triangles,count)-rigid(p);
            warp.offsets.push_back({d.cross(down)/det,right.cross(d)/det});
        }
        return warp;
    }
    // Returns true when the source topology has been replaced. Inherit mode
    // keeps Spine's topology and applies the inverse placement during sampling.
    bool build(const SaTexturePlacement& t,SaUvMap& map,const float* coords,const float* tex,
               size_t length,const unsigned short* triangles,size_t count) {
        if (!t.scale_x || !t.scale_y) return true;
        double angle=t.rotation*3.141592653589793/180.,cs=std::cos(angle),sn=std::sin(angle);
        if (t.mode==SA_INHERIT || t.mode==SA_TRIMMED) {
            if (!t.x && !t.y && !t.rotation && t.scale_x==1 && t.scale_y==1 &&
                t.anchor_x==.5f && t.anchor_y==.5f) return false;
            double w=map.width,h=map.height;
            auto inverse=[&](double u,double v) {
                double x=(u-.5)*w-t.x,y=(v-.5)*h-t.y;
                return P{t.anchor_x+(cs*x+sn*y)/(w*t.scale_x),t.anchor_y+(-sn*x+cs*y)/(h*t.scale_y)};
            };
            auto o=inverse(map.uc,map.vc);
            auto x=inverse(map.ua+map.uc,map.va+map.vc)-o;
            auto y=inverse(map.ub+map.uc,map.vb+map.vc)-o;
            map={float(x.x),float(y.x),float(o.x),float(x.y),float(y.y),float(o.y),map.width,map.height};
            return false;
        }
        if (t.width<=0 || t.height<=0 || !length) return false;
        points.resize(length/2);
        findBoundary(triangles,count);
        if (!fit(coords,tex,map)) return false;
        Warp warp;
        if (t.mode==SA_ADAPTIVE) warp=sampleWarp(t,map,triangles,count);
        // Tessellate the smooth displacement, not the underlying rigid image.
        // Keep the cap below the Spine clipper's 16-bit vertex limit.
        auto subdivisions=[](int n){return n?std::min(64,4*n):1;};
        int nx=subdivisions(warp.cols),ny=subdivisions(warp.rows);
        xy.reserve(2*(nx+1)*(ny+1));
        uv.reserve(xy.capacity());
        indices.reserve(6*nx*ny);
        for (int j=0;j<=ny;++j) for (int i=0;i<=nx;++i) {
            float u=float(i)/nx,v=float(j)/ny;
            auto delta=warp.offsets.empty()?P{}:warp.at(u,v);
            double x=((u-t.anchor_x)*t.width+delta.x)*t.scale_x;
            double y=((v-t.anchor_y)*t.height+delta.y)*t.scale_y;
            auto world=rigid({t.x+cs*x-sn*y,t.y+sn*x+cs*y});
            xy.insert(xy.end(),{float(world.x),float(world.y)});
            uv.insert(uv.end(),{u,v});
            if (i && j) {
                auto d=static_cast<unsigned short>(j*(nx+1)+i);
                unsigned short a=d-nx-2,b=a+1,c=d-1;
                indices.insert(indices.end(),{a,b,d,a,d,c});
            }
        }
        map={1,0,0,0,1,0,t.width,t.height};
        return true;
    }
};
}
