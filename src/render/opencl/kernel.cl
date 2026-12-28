#pragma OPENCL FP_CONTRACT OFF
#include "sae/primitives.h"
#include "pixel.h"
#include "layout.h"

static inline void rasterize(__global const uchar* packet,__global const uchar* atlas,
                             __global uchar* dst,Dispatch d,bool grouped) {
    int x=get_global_id(0),y=get_global_id(1);
    if (x>=d.width || y>=d.height) return;
    Scene scene={(__global const Triangle*)(packet+d.triangles),
                 (__global const Material*)(packet+d.materials),
                 (__global const unsigned*)(packet+d.refs),
                 (__global const PageView*)(packet+d.pages),
                 d.samples,d.nearest,d.front,d.straight,
                 (__global const SaGroup*)(packet+d.groups),d.quantum,
                 (__global const ulong*)(packet+d.offsets),atlas,packet};
    __global const Tile* tiles=(__global const Tile*)(packet+d.tiles);
    Tile tile=tiles[(y/SAE_TILE_SIZE)*d.columns+x/SAE_TILE_SIZE];
    Color c=shade(scene,tile,x,y,grouped);
    __global Color* row=(__global Color*)(dst+(size_t)y*d.stride);
    row[x]=rgba(c.b,c.g,c.r,c.a);
}

// Keep the nested blend stack out of the common, ungrouped kernel.
__kernel void spineRasterPlain(__global const uchar* packet,__global const uchar* atlas,
                               __global uchar* dst,Dispatch d) {
    rasterize(packet,atlas,dst,d,false);
}

__kernel void spineRasterGrouped(__global const uchar* packet,__global const uchar* atlas,
                                 __global uchar* dst,Dispatch d) {
    rasterize(packet,atlas,dst,d,true);
}
