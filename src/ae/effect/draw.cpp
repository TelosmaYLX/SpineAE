#include "effect/effect.h"

namespace sae::ae::effect {
Pose::Pose(const SaFrame& v,const Transform& transform):matrix(transform) {
    if (v.vertex_count) vertices.assign(v.vertices,v.vertices+v.vertex_count);
    if (v.index_count) indices.assign(v.indices,v.indices+v.index_count);
    if (v.group_count) groups.assign(v.groups,v.groups+v.group_count);
    if (v.draw_count) draws.assign(v.draws,v.draws+v.draw_count);
    if (v.slot_count) order.assign(v.order,v.order+v.slot_count);
}

SaFrame Pose::view() const {
    SaFrame v{};
    v.vertices=vertices.data();v.vertex_count=uint32_t(vertices.size());
    v.indices=indices.data();v.index_count=uint32_t(indices.size());
    v.groups=groups.data();v.group_count=uint32_t(groups.size());
    v.draws=draws.data();v.draw_count=uint32_t(draws.size());
    v.order=order.data();v.slot_count=uint32_t(order.size());
    return v;
}

Plan prepare(const Frame& f,int width,int height,int x,int y,const std::vector<SlotTexture>& replacements) {
    Plan plan(width,height,f.options);
    // AE applies layer alpha when compositing our generated solid.
    plan.settings.straightOutput=true;
    plan.add(f.geometry->pose,x,y,replacements);
    plan.bin();
    return plan;
}
void draw(const Frame& f,Surface out,int x,int y,const std::vector<SlotTexture>& replacements,const std::vector<PageView>& external) {
    if (!f.geometry) clear(out);
    else {
        auto plan=prepare(f,out.width,out.height,x,y,replacements);
        renderCpu(plan,f.textures().textures,out,true,external);
    }
}
}
