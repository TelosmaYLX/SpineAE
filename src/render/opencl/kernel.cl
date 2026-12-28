#pragma OPENCL FP_CONTRACT OFF
#include "sae/primitives.h"
#include "pixel.h"
#include "layout.h"

__kernel void spineRaster(__global const uchar* packet,__global const uchar* atlas,
                          __global uchar* dst,Dispatch d) {
    int x=get_global_id(0),y=get_global_id(1);
    Scene scene={(__global const Triangle*)(packet+d.triangles),
                 (__global const Material*)(packet+d.materials),
                 (__global const unsigned*)(packet+d.refs),
                 (__global const PageView*)(packet+d.pages),
                 d.samples,d.nearest,d.front,d.straight,
                 (__global const SaGroup*)(packet+d.groups),d.quantum,
                 (__global const ulong*)(packet+d.offsets),atlas,packet};
    __global const Tile* tiles=(__global const Tile*)(packet+d.tiles);
    Tile tile=tiles[(y/d.tileSize)*d.columns+x/d.tileSize];
    Color c=shade(scene,tile,x,y,d.grouped!=0);
    __global Color* row=(__global Color*)(dst+(size_t)y*d.stride);
    row[x]=rgba(c.b,c.g,c.r,c.a);
}
