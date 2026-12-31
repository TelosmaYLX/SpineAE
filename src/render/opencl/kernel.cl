#pragma OPENCL FP_CONTRACT OFF
#include "sae/primitives.h"
#include "pixel.h"

// Keep the nested blend stack out of the common, ungrouped kernel.
__kernel void spineRasterPlain(__global const uchar* packet,__global const uchar* atlas,
                               __global uchar* dst,Dispatch d) {
    rasterize(packet,atlas,dst,d,get_global_id(0),get_global_id(1),SAE_TILE_SIZE,false);
}

__kernel void spineRasterGrouped(__global const uchar* packet,__global const uchar* atlas,
                                 __global uchar* dst,Dispatch d) {
    rasterize(packet,atlas,dst,d,get_global_id(0),get_global_id(1),SAE_TILE_SIZE,true);
}
