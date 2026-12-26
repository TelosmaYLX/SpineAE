#include "sae/primitives.h"
#include "pixel.h"

template<bool Grouped>
__device__ __forceinline__ void rasterize(sae::raster::Scene scene,const sae::Tile* tiles,
                                      unsigned char* dst,int width,int height,int stride) {
    int x=blockIdx.x*blockDim.x+threadIdx.x;
    int y=blockIdx.y*blockDim.y+threadIdx.y;
    if (x>=width || y>=height) return;
    sae::Tile tile=tiles[blockIdx.y*gridDim.x+blockIdx.x];
    auto color=sae::raster::shade<Grouped>(scene,tile,x,y);
    auto row=reinterpret_cast<float4*>(dst+static_cast<unsigned long long>(y)*stride);
    row[x]=make_float4(color.b,color.g,color.r,color.a);
}

extern "C" __global__ void spineRasterPlain(sae::raster::Scene scene,const sae::Tile* tiles,
        unsigned char* dst,int width,int height,int stride) {
    rasterize<false>(scene,tiles,dst,width,height,stride);
}

extern "C" __global__ void spineRasterGrouped(sae::raster::Scene scene,const sae::Tile* tiles,
        unsigned char* dst,int width,int height,int stride) {
    rasterize<true>(scene,tiles,dst,width,height,stride);
}
