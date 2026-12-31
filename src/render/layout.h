#pragma once
// Host, OpenCL and Metal share this layout. CUDA resolves the same byte offsets
// to native pointers before launching its kernel.
typedef struct Dispatch {
    unsigned triangles,materials,groups,refs,pages,tiles,offsets;
    int width,height,stride,columns,tileSize;
    int samples,nearest,front,straight,grouped;
    float quantum;
} Dispatch;

// Fail device setup if the compiler cannot consume the host's packet layout.
typedef char CheckPage[sizeof(PageView)==72 ? 1 : -1];
typedef char CheckColor[sizeof(SaColor)==16 ? 1 : -1];
typedef char CheckGroup[sizeof(SaGroup)==48 ? 1 : -1];
typedef char CheckTile[sizeof(Tile)==12 ? 1 : -1];
typedef char CheckMaterial[sizeof(Material)==80 ? 1 : -1];
typedef char CheckTriangle[sizeof(Triangle)==60 ? 1 : -1];
typedef char CheckDispatch[sizeof(Dispatch)==72 ? 1 : -1];
