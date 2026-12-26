#include "sae/language.h"
#include "textures.h"
#include "pixel.h"
#include <algorithm>
#include <cstring>
#include <execution>
#include <stdexcept>

namespace sae {
namespace {
int pixelSize(Format format) {
    return format==Format::argb8 ? 4 : format==Format::argb16 ? 8 : 16;
}
template<class T,int Max>
void pack(void* ptr,SaColor c) {
    auto* out=static_cast<T*>(ptr);
    out[0]=T(raster::saturate(c.a)*Max+.5f);
    out[1]=T(raster::saturate(c.r)*Max+.5f);
    out[2]=T(raster::saturate(c.g)*Max+.5f);
    out[3]=T(raster::saturate(c.b)*Max+.5f);
}
void store(uint8_t* ptr,SaColor c,Format format) {
    switch(format) {
    case Format::argb8: pack<uint8_t,255>(ptr,c); break;
    case Format::argb16: pack<uint16_t,32768>(ptr,c); break;
    case Format::argb32f: *reinterpret_cast<SaColor*>(ptr)={c.a,c.r,c.g,c.b}; break;
    case Format::rgba32f: *reinterpret_cast<SaColor*>(ptr)=c; break;
    }
}
}

int hitSlot(const SaFrame& frame,const Transform& matrix,const std::vector<Texture>& textures,Filter filter,Vec2 point,
            const std::vector<int>& replacedSlots) {
    for (auto i=frame.draw_count;i>0;--i) {
        const auto& draw=frame.draws[i-1];
        bool replaced=std::find(replacedSlots.begin(),replacedSlots.end(),draw.slot)!=replacedSlots.end();
        if (draw.light.a<=0) continue;
        if (!replaced && (draw.page<0 || size_t(draw.page)>=textures.size() || !textures[draw.page].available())) continue;
        bool hidden=false;
        for (auto group=draw.group;group;group=frame.groups[group-1].parent)
            if (frame.groups[group-1].light.a<=0) { hidden=true;break; }
        if (hidden) continue;
        for (uint32_t j=0;j<draw.count;j+=3) {
            Triangle triangle{};
            auto& v=triangle.v;
            for (int k=0;k<3;++k) {
                auto& src=frame.vertices[frame.indices[draw.start+j+k]];
                auto p=matrix.map(src.x,src.y);
                v[k]={p.x,p.y,src.u,src.v};
            }
            float area=raster::edge(v[0],v[1],v[2].x,v[2].y);
            if (!area || !std::isfinite(area)) continue;
            if (area<0) std::swap(v[1],v[2]);
            float u,w;
            if (!raster::coords(triangle,point.x,point.y,u,w)) continue;
            if (replaced) return draw.slot;
            const auto& page=textures.at(draw.page);
            auto& p=draw.patch;
            auto held=page.stream?page.region(p.x,p.y,p.w,p.h):nullptr;
            auto& pixels=held?*held:page;
            auto texture=pageView(pixels,pixels.rgba.data(),bool(held));
            if (raster::fetch(texture,u,w,filter==Filter::nearest,textureLod(v,area,draw.patch),draw.patch).a>0) return draw.slot;
        }
    }
    return -1;
}

void clear(Surface s) {
    size_t length=size_t(s.width)*pixelSize(s.format);
    for (int i=0;i<s.height;++i)
        std::memset(static_cast<uint8_t*>(s.data)+ptrdiff_t(i)*s.stride,0,length);
}

void renderCpu(const Plan& plan,const std::vector<Texture>& textures,Surface s,bool parallel,
               const std::vector<PageView>& external) {
    int size=pixelSize(s.format);
    if (!s.data || s.width!=plan.width || s.height!=plan.height || std::abs(s.stride)<s.width*size ||
        int(plan.tiles.size())!=plan.columns*plan.rows)
        throw std::invalid_argument(sae::tr("渲染目标无效","Invalid render target"));
    Bindings bindings(plan,textures,external.size());
    std::vector<PageView> pages;
    pages.reserve(bindings.pages.size()+external.size());
    for (size_t i=0;i<bindings.pages.size();++i) {
        bindings.resolve(i);
        pages.push_back(bindings.view(i,bindings.pages[i]->rgba.data()));
    }
    pages.insert(pages.end(),external.begin(),external.end());
    if (plan.settings.alpha!=Alpha::automatic)
        for (auto& page:pages) if (!page.lockAlpha) page.pma=plan.settings.alpha==Alpha::premultiplied;
    raster::Scene scene{plan.triangles.data(),bindings.materials.data(),plan.refs.data(),pages.data(),
                        plan.settings.samples,plan.settings.filter==Filter::nearest,
                        plan.settings.band!=0,plan.settings.straightOutput,plan.groups.empty()?nullptr:plan.groups.data()};
    if (scene.straight && scene.front)
        scene.quantum=s.format==Format::argb8?1.f/255:s.format==Format::argb16?1.f/32768:0;
    auto render=[&](const Tile& tile) {
        int index=int(&tile-plan.tiles.data());
        int x0=index%plan.columns*Plan::tileSize, y0=index/plan.columns*Plan::tileSize;
        int x1=std::min(x0+Plan::tileSize,s.width), y1=std::min(y0+Plan::tileSize,s.height);
        for (int y=y0;y<y1;++y) {
            auto* row=static_cast<uint8_t*>(s.data)+ptrdiff_t(y)*s.stride;
            if (!tile.count) std::memset(row+x0*size,0,(x1-x0)*size);
            else for (int x=x0;x<x1;++x) store(row+x*size,raster::pixel(scene,tile,x,y),s.format);
        }
    };
    if (parallel && plan.tiles.size()>=64)
        std::for_each(std::execution::par,plan.tiles.begin(),plan.tiles.end(),render);
    else std::for_each(plan.tiles.begin(),plan.tiles.end(),render);
}

std::vector<uint8_t> straightRgba(const std::vector<SaColor>& pixels) {
    std::vector<uint8_t> rgba(pixels.size()*4);
    auto byte=[](float x){return uint8_t(raster::saturate(x)*255+.5f);};
    for (size_t i=0;i<pixels.size();++i) {
        SaColor c=pixels[i];
        float inv=c.a>0?1/c.a:0;
        rgba[i*4]=byte(c.r*inv);
        rgba[i*4+1]=byte(c.g*inv);
        rgba[i*4+2]=byte(c.b*inv);
        rgba[i*4+3]=byte(c.a);
    }
    return rgba;
}
}
