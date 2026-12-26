#pragma once
#include "sae/assets.h"
#include "sae/geometry.h"

namespace sae {
enum class Filter { linear, nearest };
enum class Format { rgba32f, argb8, argb16, argb32f };
struct Surface {
    void* data;
    int width,height,stride;
    Format format;
};
struct Options {
    Filter filter=Filter::linear;
    Alpha alpha=Alpha::automatic;
    int samples=1;
    // cuts are setup slot indices. band 0 is below all cuts, N is the top.
    std::vector<int> cuts;
    size_t band=0;
    std::vector<int> fixed;
    bool extract=false; // include only fixed slots instead of excluding them
    bool straightOutput=false;
    float quantum=0;    // Target quantization step for 8/16bpc split-band residuals (0 for float32)
    bool sliced() const {return !cuts.empty() || !fixed.empty();}
};
struct SlotTexture {
    int slot=-1;
    int externalPage=-1;
    int width=0,height=0;
};

inline PageView pageView(const Texture& t,const unsigned char* data,bool cropped=false) {
    auto& s=t.sampling;
    return {t.rgba.empty()?nullptr:data,t.width,t.height,t.pma,t.channelBytes,s.repeat,
            s.minNearest,s.magNearest,s.mipNearest,cropped,t.blockShift};
}
// Project the pose once. Layer crops share winding, the subpixel
// grid, texture footprints and the bounds of each draw in layer space.
struct Projected {
    struct Draw {
        SaDraw paint;
        Bounds bounds;
        uint32_t first,count;
    };
    std::vector<Triangle> triangles;
    std::vector<Draw> draws;
    std::vector<SaGroup> groups;
    std::vector<int32_t> order;
    Projected(const SaFrame&,const Transform&);
    size_t bytes() const;
};
struct Slice {
    int first=0,end=INT32_MAX;
    std::vector<bool> excluded;
    Slice(const Projected&,const Options&);
    bool includes(int order) const { return order<end && (excluded.empty() || !excluded.at(order)); }
    // Output coverage excludes the backdrop needed only for blend evaluation.
    Bounds bounds(const Projected&) const;
};
float textureLod(const SaVertex* v,float area,const SaPatch& patch);
class Plan {
public:
    static constexpr int tileSize=16;
    Plan(int width,int height,Options settings={});
    void add(const SaFrame& frame,const Transform& matrix,int originX=0,int originY=0,
             const std::vector<SlotTexture>& replacements={});
    void add(const Projected&,int originX=0,int originY=0,
             const std::vector<SlotTexture>& replacements={});
    void bin();
    int width,height,columns,rows;
    Options settings;
    std::vector<Triangle> triangles;
    std::vector<Material> materials;
    std::vector<SaGroup> groups;
    std::vector<Tile> tiles;
    std::vector<uint32_t> refs;
private:
    struct Range { int x0,y0,x1,y1; };
    std::vector<Range> ranges;
};

// Frontmost textured slot at a layer-space point, or -1 for a miss.
int hitSlot(const SaFrame&,const Transform&,const std::vector<Texture>&,Filter,Vec2 point,
            const std::vector<int>& replacedSlots={});
// Pixel values are premultiplied unless straightOutput is requested. ARGB16 follows AE's 0..32768 range.
void renderCpu(const Plan&,const std::vector<Texture>&,Surface output,bool parallel=true,
               const std::vector<PageView>& external={});
void clear(Surface);
std::vector<uint8_t> straightRgba(const std::vector<SaColor>&);
}
