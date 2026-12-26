#include "sae/language.h"
#include "internal.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <execution>
#include <numeric>
#include <stdexcept>

namespace sae {
// One table covers the logical base and all reduced levels of a cropped
// attachment. Its byte size is independent of the color representation.
size_t assets::indexBytes(const Texture& t) {
    if (!t.blockShift) return 0;
    int w=t.width,h=t.height;
    size_t pixels=size_t(w)*h;
    while (t.sampling.mip && (w>1 || h>1)) {
        w=std::max(1,w/2);h=std::max(1,h/2);
        pixels+=size_t(w)*h;
    }
    if (pixels>UINT32_MAX) throw std::runtime_error(sae::tr("贴图过大","Texture too large"));
    size_t blocks=((pixels-1)>>t.blockShift)+1;
    return (blocks*sizeof(uint32_t)+15)&~size_t(15);
}
namespace {
// Halving an odd extent covers three source texels at most. Compute their
// exact area weights once per column/row, including the last partial texel.
struct Span {
    int first,end;
    double weight[3];
    Span(int i,int src,int dst) {
        double left=double(i)*src/dst,right=double(i+1)*src/dst;
        first=2*i;
        end=std::min(src,first+2+(src&1));
        for (int x=first;x<end;++x)
            weight[x-first]=std::min(x+1.,right)-std::max(double(x),left);
    }
};
// Each region has its own pyramid, so no coarse level includes an adjacent attachment.
// Reduced levels store premultiplied colors regardless of the base alpha encoding.
template<typename T,bool sparse>
void reduce(Texture& tex,size_t src,int pitch,int w,int h,bool pma) {
    constexpr float max=sizeof(T)==1?255.f:sizeof(T)==2?65535.f:1.f;
    int nw=std::max(1,w/2),nh=std::max(1,h/2);
    size_t start=sparse?src+size_t(w)*h:tex.rgba.size()/(4*sizeof(T));
    if constexpr (!sparse) tex.rgba.resize((start+size_t(nw)*nh)*4*sizeof(T));
    const unsigned shift=tex.blockShift,block=1u<<shift;
    auto* in=reinterpret_cast<T*>(tex.rgba.data());
    auto* index=reinterpret_cast<uint32_t*>(in);
    std::vector<Span> columns;
    columns.reserve(nw);
    for (int x=0;x<nw;++x) columns.emplace_back(x,w,nw);
    auto reduceRow=[&](int y) {
        Span rows(y,h,nh);
        for (int x=0;x<nw;++x) {
            auto& cols=columns[x];
            if constexpr (sparse) {
                // Skip a span only when its complete area filter is empty.
                if (x%16==0 && x+16<=nw) {
                    size_t end=columns[x+15].end-1;
                    bool empty=true;
                    for (int j=rows.first;empty && j<rows.end;++j) {
                        size_t row=src+size_t(j)*pitch;
                        for (auto b=(row+cols.first)>>shift;b<=(row+end)>>shift;++b)
                            if (index[b]) { empty=false;break; }
                    }
                    if (empty) { x+=15;continue; }
                }
            }
            float sum[4]{};
            for (int j=rows.first;j<rows.end;++j) for (int i=cols.first;i<cols.end;++i) {
                size_t at=src+size_t(j)*pitch+i;
                if constexpr (sparse) {
                    auto base=index[at>>shift];
                    if (!base) continue;
                    at=base+(at&(block-1));
                }
                auto* p=in+4*at;
                float weight=float(cols.weight[i-cols.first]*rows.weight[j-rows.first]);
                float rgb=pma?weight:weight*(p[3]/max);
                for (int k=0;k<3;++k) sum[k]+=p[k]*rgb;
                sum[3]+=p[3]*weight;
            }
            size_t dst=start+size_t(y)*nw+x;
            if constexpr (sparse) {
                if (!(sum[0] || sum[1] || sum[2] || sum[3])) continue;
                if (!index[dst>>shift]) {
                    auto size=tex.rgba.size();
                    index[dst>>shift]=uint32_t(size/(4*sizeof(T)));
                    tex.rgba.resize(size+block*4*sizeof(T));
                    in=reinterpret_cast<T*>(tex.rgba.data());
                    index=reinterpret_cast<uint32_t*>(in);
                }
                dst=index[dst>>shift]+(dst&(block-1));
            }
            auto* out=in+4*dst;
            for (auto v:sum) {
                float value=v*float(nw)/w*float(nh)/h;
                if constexpr (sizeof(T)==4) *out++=value;
                else *out++=T(std::min(max,value+.5f));
            }
        }
    };
    // Dense rows write disjoint ranges in a preallocated level. Sparse
    // blocks append to a shared buffer and must stay in scan order.
    if (!sparse && size_t(nw)*nh>=65536) {
        std::vector<int> rows(nh);
        std::iota(rows.begin(),rows.end(),0);
        std::for_each(std::execution::par,rows.begin(),rows.end(),reduceRow);
    } else for (int y=0;y<nh;++y) reduceRow(y);
}
template<typename T>
void reduceLevel(Texture& t,size_t src,int pitch,int w,int h,bool pma) {
    if (t.blockShift) reduce<T,true>(t,src,pitch,w,h,pma);
    else reduce<T,false>(t,src,pitch,w,h,pma);
}
}
void buildMipmaps(Asset& asset) {
    for (auto& t:asset.textures) if (!t.rgba.empty()) {
        if (!t.blockShift) t.rgba.resize(t.baseBytes());
        if (t.sampling.mip) t.rgba.reserve(t.rgba.size()+t.rgba.size()/2);
    }
    std::map<std::array<int,5>,uint32_t> offsets;
    for (auto& r:asset.regions) {
        auto& t=asset.textures.at(r.page);
        r.mip=0;
        if (!t.sampling.mip || !t.available()) continue;
        bool rotate=r.degrees==90 || r.degrees==270;
        int w=rotate?r.height:r.width,h=rotate?r.width:r.height;
        if (r.x<0 || r.y<0 || w<=0 || h<=0 || w>t.width-r.x || h>t.height-r.y || (w==1 && h==1)) continue;
        // Streamed regions start at texel zero in their own packed buffer.
        if (t.stream) { r.mip=uint32_t(w)*h;continue; }
        auto& offset=offsets[{r.page,r.x,r.y,w,h}];
        if (!offset) {
            int pitch=t.width;
            size_t src=size_t(r.y)*pitch+r.x;
            bool pma=t.pma;
            while (w>1 || h>1) {
                auto dst=t.blockShift?src+size_t(w)*h:t.rgba.size()/(4*t.channelBytes);
                if (dst>UINT32_MAX) throw std::runtime_error(sae::tr("贴图过大","Texture too large"));
                if (!offset) offset=uint32_t(dst);
                if (t.channelBytes==1) reduceLevel<uint8_t>(t,src,pitch,w,h,pma);
                else if (t.channelBytes==2) reduceLevel<uint16_t>(t,src,pitch,w,h,pma);
                else reduceLevel<float>(t,src,pitch,w,h,pma);
                pitch=w=std::max(1,w/2);h=std::max(1,h/2);
                src=dst;pma=true;
            }
        }
        r.mip=offset;
    }
}
}
