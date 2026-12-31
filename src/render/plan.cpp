#include "sae/language.h"
#include "textures.h"
#include <algorithm>
#include <stdexcept>

namespace sae {
// Texels covered by one screen pixel. Compute once per transformed triangle,
// shared by every covered sample and all render backends.
static float textureLod(const SaVertex* v,float area,const SaPatch& patch) {
    float du1=(v[1].u-v[0].u)*patch.pageWidth,du2=(v[2].u-v[0].u)*patch.pageWidth;
    float dv1=(v[1].v-v[0].v)*patch.pageHeight,dv2=(v[2].v-v[0].v)*patch.pageHeight;
    auto squared=[&](float a,float b) {
        float u=(du1*b-du2*a)/area,w=(dv1*b-dv2*a)/area;
        return u*u+w*w;
    };
    auto rho=std::max(squared(v[1].y-v[0].y,v[2].y-v[0].y),squared(v[1].x-v[0].x,v[2].x-v[0].x));
    return rho>1?.5f*std::log2(rho):0;
}

// Normalize winding once and give every CPU/GPU sample the same rounded
// reciprocal. A one-ulp difference in UVs is visible on large atlas pages.
bool prepareTriangle(Triangle& triangle,const SaPatch& patch) {
    auto& v=triangle.v;
    float area=(v[1].x-v[0].x)*(v[2].y-v[0].y)-(v[1].y-v[0].y)*(v[2].x-v[0].x);
    if (!area || !std::isfinite(area)) return false;
    if (area<0) std::swap(v[1],v[2]);
    triangle.invArea=1.f/std::fabs(area);
    triangle.footprint=textureLod(v,area,patch);
    return true;
}

Plan::Plan(int w,int h,Options options)
    : width(w),height(h),columns((w+tileSize-1)/tileSize),rows((h+tileSize-1)/tileSize),settings(std::move(options)) {
    if (w<=0 || h<=0 || (settings.samples!=1 && settings.samples!=2 && settings.samples!=4))
        throw std::invalid_argument(sae::tr("渲染尺寸或采样数无效","Invalid render dimensions or sample count"));
}

Projected::Projected(const SaFrame& frame,const Transform& t) {
    if (frame.slot_count && frame.order) order.assign(frame.order,frame.order+frame.slot_count);
    if (frame.group_count) groups.assign(frame.groups,frame.groups+frame.group_count);
    draws.reserve(frame.draw_count);
    triangles.reserve(frame.index_count/3);
    for (uint32_t d=0;d<frame.draw_count;++d) {
        const auto& packet=frame.draws[d];
        if (packet.group>frame.group_count) throw std::runtime_error(sae::tr("混合组索引越界","Blend group index out of range"));
        auto first=uint32_t(triangles.size());
        Bounds bounds;
        for (uint32_t i=packet.start;i<packet.start+packet.count;i+=3) {
            Triangle triangle{};
            auto& v=triangle.v;
            for (int j=0;j<3;++j) {
                const auto& src=frame.vertices[frame.indices[i+j]];
                Vec2 p=t.map(src.x,src.y);
                bounds.add(p);
                v[j]={std::round(p.x*16)*.0625f,std::round(p.y*16)*.0625f,src.u,src.v};
            }
            if (prepareTriangle(triangle,packet.patch)) triangles.push_back(triangle);
        }
        draws.push_back({packet,bounds,first,uint32_t(triangles.size())-first});
    }
}
size_t Projected::bytes() const {
    return triangles.capacity()*sizeof(Triangle)+draws.capacity()*sizeof(Draw)
        +groups.capacity()*sizeof(SaGroup)+order.capacity()*sizeof(int32_t);
}

// Resolve cuts in draw order. Crossing boundaries
// exchange ranks, never invert an interval. Fixed extractions ignore the cuts.
Slice::Slice(const Projected& frame,const Options& settings) {
    auto order=[&](int slot) {
        if (slot<0 || size_t(slot)>=frame.order.size()) throw std::runtime_error(sae::tr("找不到分层插槽","Missing split slot"));
        return frame.order[slot];
    };
    auto cuts=settings.cuts;
    if (settings.band>cuts.size() || (settings.extract && !cuts.empty()))
        throw std::runtime_error(sae::tr("分层范围无效","Invalid layer range"));
    for (auto& slot:cuts) slot=order(slot);
    if (!std::is_sorted(cuts.begin(),cuts.end())) std::sort(cuts.begin(),cuts.end());
    if (settings.band) first=cuts[settings.band-1];
    if (settings.band<cuts.size()) end=cuts[settings.band];
    if (!settings.fixed.empty()) {
        excluded.resize(frame.order.size(),settings.extract);
        for (int slot:settings.fixed) excluded.at(order(slot))=!settings.extract;
    }
}

Bounds Slice::bounds(const Projected& frame) const {
    Bounds area;
    for (const auto& d:frame.draws)
        if (d.paint.order>=first && includes(d.paint.order)) area.add(d.bounds);
    return area;
}

void Plan::add(const SaFrame& frame,const Transform& t,int originX,int originY,
               const std::vector<SlotTexture>& replacements) {
    add(Projected(frame,t),originX,originY,replacements);
}
void Plan::add(const Projected& frame,int originX,int originY,
               const std::vector<SlotTexture>& replacements) {
    Slice slice(frame,settings);
    unsigned groupBase=unsigned(groups.size());
    for (uint32_t i=0;i<frame.groups.size();++i) {
        auto group=frame.groups[i];
        if (group.parent>i || group.depth!=(group.parent?frame.groups[group.parent-1].depth+1:1))
            throw std::runtime_error(sae::tr("混合组层级无效","Invalid blend group hierarchy"));
        if (group.depth>SA_MAX_DEPTH) throw std::runtime_error(sae::tr("混合组嵌套过深","Blend groups nested too deeply"));
        if (group.parent) group.parent+=groupBase;
        groups.push_back(group);
    }
    float bias=settings.samples==4?1.f:settings.samples==2?.5f:0.f;
    auto findReplacement=[&](int slot)->const SlotTexture* {
        for (const auto& r:replacements)
            if (r.slot==slot && r.externalPage>=0) return &r;
        return nullptr;
    };
    for (const auto& draw:frame.draws) {
        const auto& packet=draw.paint;
        auto& box=draw.bounds;
        if (!slice.includes(packet.order) || box.right<=originX || box.bottom<=originY ||
            box.left>=originX+width || box.top>=originY+height) continue;
        bool front=settings.band && packet.order>=slice.first;
        const SlotTexture* rep=findReplacement(packet.slot);
        int page=rep?-1-rep->externalPage:packet.page;
        SaPatch patch=rep?SaPatch{0,0,0,0,0,rep->width,rep->height}:packet.patch;
        uint32_t material=uint32_t(materials.size());
        materials.push_back({packet.light,packet.dark,page,packet.blend,front,
                             packet.group?groupBase+packet.group:0,packet.amount,patch});
        for (uint32_t i=draw.first;i<draw.first+draw.count;++i) {
            auto triangle=frame.triangles[i];
            if (rep) {
                const auto& map=packet.uv_map;
                for (auto& v:triangle.v) {
                    float su=map.ua*v.u+map.ub*v.v+map.uc;
                    float sv=map.va*v.u+map.vb*v.v+map.vc;
                    v.u=su; v.v=sv;
                }
                float area=(triangle.v[1].x-triangle.v[0].x)*(triangle.v[2].y-triangle.v[0].y)-
                           (triangle.v[1].y-triangle.v[0].y)*(triangle.v[2].x-triangle.v[0].x);
                triangle.footprint=(area!=0 && std::isfinite(area) && patch.pageWidth>0 && patch.pageHeight>0)
                    ?textureLod(triangle.v,std::fabs(area),patch):0.f;
            }
            Bounds b;
            for (auto& v:triangle.v) {
                v.x-=originX; v.y-=originY;
                b.add(Vec2{v.x,v.y});
            }
            if (b.right<=0 || b.bottom<=0 || b.left>=width || b.top>=height) continue;
            triangle.material=material;
            triangle.footprint=std::max(0.f,triangle.footprint-bias);
            triangles.push_back(triangle);
            ranges.push_back({int(std::max(0.f,b.left))/tileSize, int(std::max(0.f,b.top))/tileSize,
                              int(std::ceil(std::min(float(width),b.right)/tileSize)),
                              int(std::ceil(std::min(float(height),b.bottom)/tileSize))});
        }
        if (triangles.empty() || triangles.back().material!=material) materials.pop_back();
    }
}

Bindings::Bindings(const Plan& plan,const std::vector<Texture>& textures,size_t externalCount):materials(plan.materials) {
    auto key=[&](const Material& m) {
        if (unsigned(m.page)>=textures.size()) throw std::runtime_error(sae::tr("贴图页索引越界","Texture page index out of range"));
        auto& p=m.patch;
        return textures[m.page].stream?Key{m.page,p.x,p.y,p.w,p.h}:Key{m.page};
    };
    std::map<Key,int> slots;
    for (auto& m:materials) if (m.page>=0) slots.emplace(key(m),0);
    for (auto& [id,slot]:slots) {
        const auto& page=textures[id[0]];
        slot=int(keys.size());
        keys.push_back(id);
        if (page.stream) streamed=true;
        pages.push_back(&page);
    }
    for (auto& m:materials) {
        if (m.page>=0) m.page=slots.at(key(m));
        else {
            size_t ext=size_t(-1-m.page);
            if (ext>=externalCount) throw std::runtime_error(sae::tr("外部贴图索引越界","External texture index out of range"));
            m.page=int(pages.size()+ext);
        }
    }
}

// A GPU hit needs only the binding key. Delay decoding until a backend
// actually needs host pixels, even when the CPU cache has already evicted them.
void Bindings::resolve(size_t slot) {
    if (!pages[slot]->stream) return;
    auto& rect=keys[slot];
    held.push_back(pages[slot]->region(rect[1],rect[2],rect[3],rect[4]));
    pages[slot]=held.back().get();
}

// Extremal corners of each edge function bound all samples in the tile.
// A strictly interior foreground triangle makes per-pixel probing redundant.
static int tileCoverage(const Triangle& t,int x,int y) {
    bool full=true;
    for (int i=0;i<3;++i) {
        const auto& a=t.v[i];
        const auto& b=t.v[(i+1)%3];
        float dx=b.x-a.x,dy=b.y-a.y;
        auto edge=[&](int u,int v) {return dx*(v-a.y)-dy*(u-a.x);};
        int left=x*Plan::tileSize,top=y*Plan::tileSize;
        int right=left+Plan::tileSize,bottom=top+Plan::tileSize;
        if (edge(dy>0?left:right,dx>0?bottom:top)<0) return 0;
        full=full && edge(dy>0?right:left,dx>0?top:bottom)>0;
    }
    return full?2:1;
}

void Plan::bin() {
    tiles.assign(columns*rows,{});
    auto visit=[&](auto append) {
        for (uint32_t i=0;i<ranges.size();++i) {
            auto& r=ranges[i];
            for (int y=r.y0;y<r.y1;++y)
                for (int x=r.x0;x<r.x1;++x) {
                    int coverage=settings.band?tileCoverage(triangles[i],x,y):1;
                    if (coverage) append(tiles[y*columns+x],i,coverage);
                }
        }
    };
    // Backdrop-only tiles cancel when resolving a foreground band.
    if (settings.band) {
        visit([&](Tile& t,uint32_t i,int coverage) {
            if (materials[triangles[i].material].foreground) {
                if (!t.start) t.firstFront=t.count;
                if (coverage==2) t.firstFront=0;
                t.start=1;
            }
            ++t.count;
        });
    } else visit([](Tile& t,uint32_t,int){ ++t.count; });
    uint32_t total=0;
    constexpr uint32_t skip=UINT32_MAX;
    for (auto& t:tiles) {
        bool visible=!settings.band || t.start;
        t.start=visible?total:skip;
        if (visible) total+=t.count;
        t.count=0;
    }
    refs.resize(total);
    visit([&](Tile& t,uint32_t i,int){ if (t.start!=skip) refs[t.start+t.count++]=i; });
}
}
