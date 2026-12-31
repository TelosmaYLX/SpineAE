#include <metal_stdlib>
using namespace metal;

// Keep the shared helpers (e.g. level and saturate) separate from Metal's overloads.
namespace sae {
#include "sae/primitives.h"
#include "pixel.h"
}

// The tile grid is independent of the GPU's threadgroup shape.
kernel void spineRasterPlain(device const uchar* packet [[buffer(0)]],
                             device const uchar* atlas [[buffer(1)]],
                             device uchar* dst [[buffer(2)]],
                             constant sae::Dispatch& d [[buffer(3)]],
                             uint2 pos [[thread_position_in_grid]]) {
    sae::rasterize(packet,atlas,dst,d,pos.x,pos.y,d.tileSize,false);
}

kernel void spineRasterGrouped(device const uchar* packet [[buffer(0)]],
                               device const uchar* atlas [[buffer(1)]],
                               device uchar* dst [[buffer(2)]],
                               constant sae::Dispatch& d [[buffer(3)]],
                               uint2 pos [[thread_position_in_grid]]) {
    sae::rasterize(packet,atlas,dst,d,pos.x,pos.y,d.tileSize,true);
}
