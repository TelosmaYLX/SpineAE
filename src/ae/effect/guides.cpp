#include "effect/effect.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace sae::ae::effect {
bool ViewKey::operator==(const ViewKey& other) const {
    return time==other.time && step==other.step && scale==other.scale &&
           width==other.width && height==other.height && preview==other.preview &&
           flags==other.flags && slots==other.slots && hoverSlot==other.hoverSlot &&
           std::equal(std::begin(stamp.a),std::end(stamp.a),other.stamp.a) &&
           !source.owner_before(other.source) && !other.source.owner_before(source);
}

std::string SlotProbe::at(Vec2 layerPoint) const {
    if (!source) return {};
    int index=hitSlot(pose.view(),pose.matrix,source->asset().textures,filter,layerPoint,replacedSlots);
    return index<0?std::string{}:source->rig().slots.at(index).name;
}

Guides buildGuides(const Rig& rig,const Binding& b,const SaFrame& pose,const Transform& matrix,
                   unsigned flags,const std::vector<std::string>& slots,const std::string& hoverSlot) {
    Guides result;
    std::vector<bool> driven;
    if (flags&Bones) {
        driven.resize(rig.bones.size());
        for (auto group:{&rig.ik,&rig.transform,&rig.path,&rig.physics,&rig.slider})
            for (const auto& constraint:*group)
                for (int index:constraint.bones) driven.at(index)=true;
    }
    if (flags&(Bones|Names)) for (uint32_t i=0;i<pose.bone_count;++i) {
        auto& p=pose.bones[i];
        if (!p.active) continue;
        auto& bone=rig.bones[i];
        auto a=matrix.map(p.x,p.y),z=matrix.map(p.x+p.a*bone.length,p.y+p.c*bone.length);
        if (flags&Names) result.names.push_back({bone.name,{(a.x+z.x)*.5f,(a.y+z.y)*.5f}});
        if (!(flags&Bones)) continue;
        auto driver=std::find_if(b.boneDrivers.begin(),b.boneDrivers.end(),
            [&](auto& d){return d.bone==bone.name;});
        Handle h{{bone.name},a,z,driver==b.boneDrivers.end()?0:driver->layer,bone.rgba};
        if (bone.length==0) h.shape=Handle::zero;
        else if (driven[i]) h.shape=Handle::hollow;
        // Form direction vectors before translation so tiny scales survive
        // large layer offsets. Only the direction is used by the viewer.
        auto tip=[&](float x,float y) {
            float dx=matrix.a*x+matrix.b*y,dy=matrix.c*x+matrix.d*y;
            auto length=std::hypot(dx,dy);
            return length>0?Vec2{a.x+64*(dx/length),a.y+64*(dy/length)}:a;
        };
        if (h.shape==Handle::zero || driver!=b.boneDrivers.end()) h.axis=tip(p.a,p.c);
        if (driver!=b.boneDrivers.end()) h.axisY=tip(p.b,p.d);
        result.handles.push_back(h);
    }
    if (flags&Points) for (uint32_t i=0;i<pose.point_count;++i) {
        auto& p=pose.points[i];
        if (!p.active) continue;
        auto& point=rig.points[i];
        auto origin=matrix.map(p.x,p.y);
        result.handles.push_back({{point.name,rig.slots.at(point.slot).name},origin,origin,0,0xffcc19ff});
    }
    if (flags&(Bones|Points)) {
        std::vector<float> lengths;
        lengths.reserve(rig.bones.size());
        for (const auto& bone:rig.bones) if (bone.length>0) lengths.push_back(bone.length);
        float refLen=60.f;
        if (!lengths.empty()) {
            auto mid=lengths.begin()+lengths.size()/2;
            std::nth_element(lengths.begin(),mid,lengths.end());
            refLen=*mid;
        }
        Vec2 anchor{};
        for (uint32_t i=0;i<pose.bone_count;++i) if (pose.bones[i].active) {
            anchor={pose.bones[i].x,pose.bones[i].y};
            break;
        }
        result.reference={matrix.map(anchor.x,anchor.y),
                          matrix.map(anchor.x+refLen,anchor.y),
                          matrix.map(anchor.x,anchor.y+refLen)};
    }
    if (flags&Clips) for (uint32_t i=0;i<pose.edge_count;++i) {
        auto& edge=pose.clip_edges[i];
        result.edges.push_back({matrix.map(edge.x0,edge.y0),matrix.map(edge.x1,edge.y1)});
    }
    if (flags&Paths) for (uint32_t i=0;i<pose.path_count;++i) {
        auto& curve=pose.paths[i];
        if (curve.first || result.paths.empty()) result.paths.push_back({curve.rgba,{}});
        auto& path=result.paths.back().curves.emplace_back();
        for (int j=0;j<4;++j) path[j]=matrix.map(curve.x[j],curve.y[j]);
    }
    if (!slots.empty() || !hoverSlot.empty()) {
        std::set<std::array<uint32_t,2>> authored;
        for (uint32_t i=0;i<pose.mesh_edge_count;++i) {
            auto [a,b]=pose.mesh_edges[i];
            authored.insert({std::min(a,b),std::max(a,b)});
        }
        std::vector<uint32_t> mapped(pose.vertex_count,UINT32_MAX);
        for (uint32_t i=0;i<pose.draw_count;++i) {
            auto& draw=pose.draws[i];
            auto& name=rig.slots.at(draw.slot).name;
            bool selected=std::find(slots.begin(),slots.end(),name)!=slots.end();
            if (!selected && name!=hoverSlot) continue;
            auto& mesh=selected?result.mesh:result.preview;
            auto vertex=[&](uint32_t index) {
                auto& id=mapped[index];
                if (id==UINT32_MAX) {
                    const auto& v=pose.vertices[index];
                    id=uint32_t(mesh.vertices.size());
                    mesh.vertices.push_back(matrix.map(v.x,v.y));
                }
            };
            std::map<std::array<uint32_t,2>,unsigned> edges;
            for (uint32_t j=0;j<draw.count;j+=3) {
                auto triangle=pose.indices+draw.start+j;
                for (int k=0;k<3;++k) {
                    auto a=triangle[k],b=triangle[(k+1)%3];
                    vertex(a);
                    if (a>b) std::swap(a,b);
                    ++edges[{a,b}];
                }
            }
            for (auto& [edge,count]:edges) {
                // Spine also exports the hull in edges. Only interior pairs are manual seams.
                auto& lines=count==1?mesh.boundary:authored.count(edge)?mesh.manual:mesh.interior;
                lines.push_back({mapped[edge[0]],mapped[edge[1]]});
            }
        }
    }
    return result;
}
}
