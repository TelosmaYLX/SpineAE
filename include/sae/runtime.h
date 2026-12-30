#pragma once
#include <stdint.h>
#include "sae/primitives.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Static adapter contract. Borrowed UTF-8 strings. Only destroy() can free a runtime.
   No exceptions, STL objects, Windows or Spine headers cross this boundary. */
#define SAE_ABI 27u
enum { SA_PHYSICS_HZ=60, SA_MAX_WARMUP_SECONDS=600 };
enum SaPhysicsMode { SA_PHYSICS_OFF, SA_PHYSICS_AUTHORED, SA_PHYSICS_CONTINUOUS };
typedef struct SaRuntime SaRuntime;
typedef struct SaError { char text[1024]; } SaError;
typedef struct SaRegion {
    const char *name;
    int32_t page, page_width, page_height;
    int32_t x, y, width, height, original_width, original_height, offset_x, offset_y, degrees;
    uint32_t mip, missing;
} SaRegion;
typedef struct SaInput {
    const uint8_t *bytes; /* JSON is terminated, size excludes the trailing zero. */
    int32_t size, binary;
    const SaRegion *regions;
    uint32_t region_count;
} SaInput;

enum SaItemKind { SA_ACTION, SA_SKIN, SA_BONE, SA_SLOT, SA_POINT, SA_EVENT, SA_MISSING, SA_PHYSICS, SA_CLIP,
                  SA_IK, SA_EVENT_DEFINITION, SA_TRANSFORM_CONSTRAINT, SA_PATH_CONSTRAINT, SA_SLIDER,
                  SA_CONSTRAINT_BONE, // Follows its constraint. parent is a driven bone index.
                  SA_AUDIO_DIRECTORY, SA_SLOT_HIDDEN, SA_PATH_ATTACHMENT, SA_MISSING_SLOT };
typedef struct SaEventValues {
    int32_t integer;
    float number;
    const char *text, *audio;
    float volume, balance;
} SaEventValues;
typedef struct SaItem {
    int32_t kind, parent; /* bone parent, slot's bone, attachment's slot, event's action */
    const char *name;
    float value; /* duration, bone length, blend mode, event time, clip end slot or constraint step */
    uint32_t rgba; /* bone tint, 0xRRGGBBAA */
    SaEventValues event;
} SaItem;
typedef struct SaInfo {
    const SaItem *items;
    uint32_t count;
    float x, y, width, height;
    uint64_t import_bytes; /* Live adapter arena allocations at end of import. */
} SaInfo;

typedef struct SaKey {
    int32_t track, animation, loop, additive;
    float local, previous, weight, mix;
    double start;
} SaKey;
/* Callback returns an ordered list of still-contributing transitions. Valid until next call. */
typedef int32_t (*SaResolve)(void *user, double seconds, double previous, const SaKey **keys);
enum SaSampleMode { SA_POSE, SA_DRAW, SA_GUIDES, SA_MESH_GUIDES /* guides plus unclipped draws */, SA_OUTLINES };
/* Motion of the placement pivot in unscaled, Y-up skeleton coordinates. */
typedef struct SaMotion { float x,y,degrees,pivot_x,pivot_y; } SaMotion;
typedef int32_t (*SaMotionAt)(void* user,double previous,double seconds,SaMotion* out);
typedef struct SaIkTarget { int32_t index,mode; float x,y,mix; } SaIkTarget;
typedef struct SaSlider { int32_t index; float time,mix; int32_t additive; } SaSlider;
typedef struct SaConstraintControl {
    int32_t kind, index;
    float mix, position, spacing;
    /* Optional world-space cubics: start, then c1/c2/end per segment. */
    const float *vertices;
    int32_t count, closed, takeover;
} SaConstraintControl;
typedef int32_t (*SaConstraintsAt)(void*,double,const SaConstraintControl**);
typedef struct SaForces { float wind,gravity; } SaForces;
// One-based values shared by the effect popup, timeline and runtime.
enum SaBoneMode { SA_BONE_ADDITIVE=1, SA_BONE_TAKEOVER=2 };
typedef struct SaBoneControl { int32_t index,mode; float x,y,a,b,c,d,mix; } SaBoneControl;
typedef int32_t (*SaSkinsAt)(void* user,double seconds,const int32_t** skins);
typedef int32_t (*SaHiddenAt)(void* user,double seconds,const int32_t** slots);
typedef int32_t (*SaControlsAt)(void* user,double seconds,const SaIkTarget** ik,int32_t* ik_count,
                                const SaSlider** sliders,int32_t* slider_count,SaForces* forces,
                                const SaBoneControl** bones,int32_t* bone_count);
/* Positions in original attachment pixels, anchor as fractions of the replacement. */
enum SaTextureMode { SA_INHERIT=1, SA_TRIMMED, SA_FREE, SA_ADAPTIVE };
typedef struct SaTexturePlacement {
    int32_t slot,mode,width,height;
    float x,y,scale_x,scale_y,rotation,anchor_x,anchor_y;
} SaTexturePlacement;
typedef struct SaSample {
    double seconds, warmup, cycle_warmup; /* Held pose or animated lead-in, in seconds. */
    uint64_t revision;
    int32_t physics, draw;
    const int32_t *skins;
    uint32_t skin_count;
    SaResolve resolve;
    void *user;
    SaMotionAt motion;
    SaSkinsAt skins_at;
    SaHiddenAt hidden_at;
    SaControlsAt controls_at;
    SaConstraintsAt constraints_at;
    int32_t preview_slot; /* One-based slot for SA_MESH_GUIDES, zero disables preview. */
    const SaTexturePlacement *placements;
    uint32_t placement_count;
} SaSample;
typedef struct SaMatrix { float x, y, a, b, c, d; int32_t active; } SaMatrix;
typedef struct SaCubic { float x[4],y[4]; uint32_t rgba,first; } SaCubic;
/* SA_OUTLINES indexes original attachments, even when an AE path drives a constraint.
   first/count refer to clip_edges for clipping polygons, paths for Bezier curves. */
typedef struct SaOutline {
    const char *name;
    int32_t slot;
    uint32_t first,count,closed,clip;
} SaOutline;
typedef struct SaEdge { float x0,y0,x1,y1; } SaEdge;
typedef struct SaMeshEdge { uint32_t a,b; } SaMeshEdge;
typedef struct SaDraw {
    uint32_t start, count; /* triangular index range, indices are absolute */
    int32_t page, slot, order, blend;
    SaColor light, dark;
    uint32_t group; /* 1-based index in the frame's group array, or 0 */
    float amount;
    SaPatch patch;
    int32_t region; /* Index into SaInput::regions, or -1 for synthetic draws. */
    SaUvMap uv_map; /* Atlas UV -> untrimmed attachment UV [0, 1]. */
} SaDraw;
/* All frame views expire on the next sample or destroy. Y points up. */
typedef struct SaFrame {
    const SaMatrix *bones, *points;
    const int32_t *order; /* slot index -> current draw position */
    const SaVertex *vertices;
    const uint32_t *indices;
    const SaDraw *draws;
    uint32_t bone_count, point_count, slot_count, vertex_count, index_count, draw_count;
    int32_t restored_tick, simulated_steps;
    const SaEdge *clip_edges; /* active world-space contours, in guide modes */
    uint32_t edge_count;
    const SaCubic *paths; /* active world-space path attachments, in guide modes */
    uint32_t path_count;
    const SaGroup *groups;
    uint32_t group_count;
    const SaMeshEdge *mesh_edges; /* Exported edges including the hull, absolute vertex indices, SA_MESH_GUIDES only. */
    uint32_t mesh_edge_count;
    const SaOutline *outlines;
    uint32_t outline_count;
} SaFrame;
typedef struct SaApi {
    uint32_t abi, size, version;
    SaRuntime *(*create)(const SaInput *, SaError *);
    void (*destroy)(SaRuntime *);
    SaInfo (*info)(const SaRuntime *);
    int32_t (*sample)(SaRuntime *, const SaSample *, SaFrame *, SaError *);
} SaApi;
typedef const SaApi *(*SaGetApi)(uint32_t abi);
#define SAE_LINE(id, line) const SaApi *sae_get_api##id(uint32_t abi);
#include "sae/versions.inc"
#undef SAE_LINE

#ifdef __cplusplus
}
#endif
