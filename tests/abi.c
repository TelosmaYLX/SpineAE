/* Compile as C. The C++ adapter must return the same table layout and reject unknown ABIs. */
#include <sae/runtime.h>
#include <math.h>
#include <stdio.h>

static int32_t rest(void* user, double now, double before, const SaKey** keys) {
    return 0;
}
static int32_t dynamicSkin(void* user, double now, const int32_t** skins) {
    static const int32_t first = 1, second = 2;
    *skins = now < 0.5 ? &first : &second;
    return 1;
}
static int32_t hideSlot0(void* user, double now, const int32_t** slots) {
    static const int32_t slot = 0;
    *slots = &slot;
    return now >= 0.5 ? 1 : 0;
}
static int32_t driveIk(void* user, double now, const SaIkTarget** ik, int32_t* ikCount,
                       const SaSlider** sliders, int32_t* sliderCount, SaForces* forces,
                       const SaBoneControl** bones, int32_t* boneCount) {
    static const SaIkTarget takeoverIk = {0, SA_BONE_TAKEOVER, 0.0f, 20.0f, 1.0f};
    static const SaIkTarget additiveIk = {0, SA_BONE_ADDITIVE, -20.0f, 20.0f, 1.0f};
    static const SaBoneControl additive = {1, SA_BONE_ADDITIVE, 15.0f, -5.0f, 90.0f, 2.0f, 2.0f, 0.0f, 1.0f};
    static const SaBoneControl takeover = {1, SA_BONE_TAKEOVER, 5.0f, 8.0f, 0.0f, -1.0f, 1.0f, 0.0f, 1.0f};
    *ik = (now >= 0.2 && now < 0.5) ? &additiveIk : &takeoverIk;
    *ikCount = (now >= 0.2 && now < 1.5) ? 1 : 0;
    *sliders = NULL;
    *sliderCount = 0;
    *bones = now >= 2.0 ? &takeover : now >= 1.5 ? &additive : NULL;
    *boneCount = now >= 1.5 ? 1 : 0;
    if (now >= 2.0) *ikCount = 1;
    forces->wind = 0;
    forces->gravity = 0;
    return 1;
}

/* No optional hash. Check the old skin map, borrowed composite attachments, guide tint,
   dynamic skins, slot hiding, and IK target override across all 9 versions. */
static int sample(const SaApi* api, const char* line) {
    const char* skins = api->version < 38
        ? "{\"default\":{},\"skinA\":{\"slot\":{\"tile\":{\"width\":4,\"height\":4}}},\"skinB\":{}}"
        : "[{\"name\":\"default\",\"attachments\":{}},"
          "{\"name\":\"skinA\",\"attachments\":{\"slot\":{\"tile\":{\"width\":4,\"height\":4}}}},"
          "{\"name\":\"skinB\",\"attachments\":{}}]";
    const char* ik = api->version >= 43
        ? "\"constraints\":[{\"name\":\"arm_ik\",\"type\":\"ik\",\"bones\":[\"arm\"],\"target\":\"target\",\"mix\":0}]"
        : "\"ik\":[{\"name\":\"arm_ik\",\"bones\":[\"arm\"],\"target\":\"target\",\"mix\":0}]";
    char json[1536];
    int size = snprintf(json, sizeof(json), "{\"skeleton\":{\"spine\":\"%s.0\"},"
        "\"bones\":[{\"name\":\"root\",\"length\":10,\"color\":\"ff7800ff\"},"
        "{\"name\":\"arm\",\"parent\":\"root\",\"length\":20},"
        "{\"name\":\"target\",\"parent\":\"root\",\"x\":20,\"y\":0}],"
        "\"slots\":[{\"name\":\"slot\",\"bone\":\"root\",\"attachment\":\"tile\"}],"
        "%s,\"skins\":%s}", line, ik, skins);
    SaRegion region = {"tile",0,4,4,0,0,4,4,4,4,0,0,0};
    SaInput input = {(const uint8_t*)json,size,0,&region,1};
    SaError error = {0};
    SaRuntime* runtime = api->create(&input,&error);
    if (!runtime) { puts(error.text); return 4; }
    SaInfo info = api->info(runtime);
    if (!info.import_bytes) { api->destroy(runtime); return 5; }
    int tint = 0, ikTarget = -1;
    for (uint32_t i=0;i<info.count;++i) {
        if (info.items[i].kind==SA_BONE && info.items[i].rgba==0xff7800ffu) tint = 1;
        if (info.items[i].kind==SA_IK) ikTarget = info.items[i].parent;
    }
    int32_t indices[] = {1,2};
    SaSample request = {0};
    request.resolve = rest;
    request.skins = indices;
    request.skin_count = 2;
    request.draw = SA_GUIDES;
    SaFrame frame = {0};
    int ok = api->sample(runtime,&request,&frame,&error) && frame.bone_count==3 && frame.bones[0].active && frame.bones[0].d>0;
    request.cycle_warmup = -1;
    ok = ok && !api->sample(runtime,&request,&frame,&error);
    request.cycle_warmup = SA_MAX_WARMUP_SECONDS+1;
    ok = ok && !api->sample(runtime,&request,&frame,&error);
    request.cycle_warmup = 0;
    request.skin_count = 1;
    request.draw = SA_DRAW;
    ok = ok && api->sample(runtime,&request,&frame,&error) && frame.draw_count==1;
    request.skins_at = dynamicSkin;
    request.seconds = 0.0;
    ok = ok && api->sample(runtime,&request,&frame,&error) && frame.draw_count==1;
    request.seconds = 0.6;
    ok = ok && api->sample(runtime,&request,&frame,&error) && frame.draw_count==0;
    request.skins_at = NULL;
    request.hidden_at = hideSlot0;
    request.seconds = 0.0;
    ok = ok && api->sample(runtime,&request,&frame,&error) && frame.draw_count==1;
    request.seconds = 0.6;
    ok = ok && api->sample(runtime,&request,&frame,&error) && frame.draw_count==0;
    request.hidden_at = NULL;
    request.controls_at = driveIk;
    request.draw = SA_POSE;
    request.seconds = 0.0;
    ok = ok && api->sample(runtime,&request,&frame,&error) && frame.bones[1].a > 0.9f && frame.bones[1].c < 0.1f;
    /* Additive IK on a mix=0 constraint starts from the arm tip (20,0) + (-20,20) = (0,20) and rotates arm to +Y. */
    request.seconds = 0.3;
    ok = ok && api->sample(runtime,&request,&frame,&error) &&
         frame.bones[1].a < 0.1f && frame.bones[1].c > 0.9f &&
         frame.bones[2].x > -0.1f && frame.bones[2].x < 0.1f &&
         frame.bones[2].y > 19.9f && frame.bones[2].y < 20.1f;
    request.seconds = 0.6;
    ok = ok && api->sample(runtime,&request,&frame,&error) && frame.bones[1].c > 0.9f;
    request.seconds = 1.6;
    ok = ok && api->sample(runtime,&request,&frame,&error) &&
         frame.bones[1].x > 14.9f && frame.bones[1].x < 15.1f &&
         frame.bones[1].y < -4.9f && frame.bones[1].y > -5.1f &&
         frame.bones[1].c > 1.9f && frame.bones[1].b < -1.9f;
    request.seconds = 2.1;
    ok = ok && api->sample(runtime,&request,&frame,&error) &&
         frame.bones[1].x > 4.9f && frame.bones[1].x < 5.1f &&
         frame.bones[1].y > 7.9f && frame.bones[1].y < 8.1f &&
         frame.bones[1].c > 0.9f;
    api->destroy(runtime);
    if (!ok) { puts(error.text); return 5; }
    region.missing = 1;
    runtime = api->create(&input,&error);
    if (!runtime) { puts(error.text); return 7; }
    info = api->info(runtime);
    int marked = 0;
    for (uint32_t i=0;i<info.count;++i)
        if (info.items[i].kind==SA_MISSING_SLOT && info.items[i].parent==0) marked=1;
    request.controls_at = NULL;
    request.draw = SA_DRAW;
    ok = marked && api->sample(runtime,&request,&frame,&error) && frame.draw_count==0;
    api->destroy(runtime);
    if (!ok) return 8;
    return (tint && ikTarget == 2) ? 0 : 6;
}

static int test_uv_maps(const SaApi* api, const char* line) {
    const int degrees_list[] = {0, 90, 180, 270};
    const int count = api->version >= 38 ? 4 : 2;
    for (int di = 0; di < count; ++di) {
        int deg = degrees_list[di];
        /* Atlas 100x80, packed 12x16 at (10,14), untrimmed 24x30 with offset (4,6). */
        SaRegion regions[2] = {
            {"reg", 0, 100, 80, 10, 14, 12, 16, 24, 30, 4, 6, deg, 0, 0},
            {"msh", 0, 100, 80, 30, 18, 12, 16, 24, 30, 4, 6, deg, 0, 0}
        };
        const char* skins = api->version < 38
            ? "{\"default\":{\"s_reg\":{\"reg\":{\"width\":24,\"height\":30}},"
              "\"s_msh\":{\"msh\":{\"type\":\"mesh\","
              "\"uvs\":[0,0, 1,0, 1,1, 0.25,0.75],"
              "\"triangles\":[0,1,2, 0,2,3],"
              "\"vertices\":[-12,15, 12,15, 12,-15, -6,-7.5],"
              "\"hull\":4}}}}"
            : "[{\"name\":\"default\",\"attachments\":{\"s_reg\":{\"reg\":{\"width\":24,\"height\":30}},"
              "\"s_msh\":{\"msh\":{\"type\":\"mesh\","
              "\"uvs\":[0,0, 1,0, 1,1, 0.25,0.75],"
              "\"triangles\":[0,1,2, 0,2,3],"
              "\"vertices\":[-12,15, 12,15, 12,-15, -6,-7.5],"
              "\"hull\":4}}}}]";
        char json[1536];
        int size = snprintf(json, sizeof(json),
            "{\"skeleton\":{\"spine\":\"%s.0\"},"
            "\"bones\":[{\"name\":\"root\"}],"
            "\"slots\":[{\"name\":\"s_reg\",\"bone\":\"root\",\"attachment\":\"reg\"},"
            "{\"name\":\"s_msh\",\"bone\":\"root\",\"attachment\":\"msh\"}],"
            "\"skins\":%s}", line, skins);
        SaInput input = {(const uint8_t*)json, size, 0, regions, 2};
        SaError error = {0};
        SaRuntime* runtime = api->create(&input, &error);
        if (!runtime) { puts(error.text); return 10; }
        SaSample req = {0};
        req.resolve = rest;
        req.draw = SA_DRAW;
        SaFrame frame = {0};
        int ok = api->sample(runtime, &req, &frame, &error) && frame.draw_count == 2;
        if (ok) {
            /* Verify trimmed RegionAttachment inverse UV map covers exact packed sub-rect in [0,1]. */
            const SaDraw* dr = &frame.draws[0];
            ok = dr->region == 0 && dr->uv_map.width == 24 && dr->uv_map.height == 30;
            float minU = 9, maxU = -9, minV = 9, maxV = -9, minX = 999, maxX = -999;
            for (uint32_t i = 0; i < dr->count; ++i) {
                SaVertex v = frame.vertices[frame.indices[dr->start + i]];
                float su = dr->uv_map.ua * v.u + dr->uv_map.ub * v.v + dr->uv_map.uc;
                float sv = dr->uv_map.va * v.u + dr->uv_map.vb * v.v + dr->uv_map.vc;
                if (su < minU) minU = su;
                if (su > maxU) maxU = su;
                if (sv < minV) minV = sv;
                if (sv > maxV) maxV = sv;
                if (v.x < minX) minX = v.x;
                if (v.x > maxX) maxX = v.x;
            }
            float expW = 12.0f;
            float expH = 16.0f;
            ok = ok && fabsf(minU - 4.0f/24.0f) < 1e-4f && fabsf(maxU - (4.0f+expW)/24.0f) < 1e-4f &&
                 fabsf(minV - (30.0f-6.0f-expH)/30.0f) < 1e-4f && fabsf(maxV - 24.0f/30.0f) < 1e-4f &&
                 fabsf((maxX - minX) - expW) < 1e-3f;
            /* Verify MeshAttachment inverse UV map recovers exact authored regionUVs across all 9 versions. */
            const SaDraw* dm = &frame.draws[1];
            const float expU[4] = {0.f, 1.f, 1.f, 0.25f};
            const float expV[4] = {0.f, 0.f, 1.f, 0.75f};
            ok = ok && dm->region == 1 && dm->uv_map.width == 24 && dm->uv_map.height == 30;
            uint32_t base = frame.indices[dm->start];
            for (int k = 0; k < 4 && ok; ++k) {
                SaVertex v = frame.vertices[base + (uint32_t)k];
                float su = dm->uv_map.ua * v.u + dm->uv_map.ub * v.v + dm->uv_map.uc;
                float sv = dm->uv_map.va * v.u + dm->uv_map.vb * v.v + dm->uv_map.vc;
                if (fabsf(su - expU[k]) > 1e-4f || fabsf(sv - expV[k]) > 1e-4f) ok = 0;
            }
        }
        /* Verify uncropped RegionAttachment mode restores full 24x30 bounds and [0,1] UVs. */
        if (ok) {
            SaTexturePlacement uncropped={0,SA_INHERIT,24,30,0,0,1,1,0,.5f,.5f};
            req.placements=&uncropped;
            req.placement_count=1;
            ok = api->sample(runtime, &req, &frame, &error) && frame.draw_count == 2;
            const SaDraw* dr = &frame.draws[0];
            float minU = 9, maxU = -9, minV = 9, maxV = -9, minX = 999, maxX = -999, minY = 999, maxY = -999;
            for (uint32_t i = 0; i < dr->count; ++i) {
                SaVertex v = frame.vertices[frame.indices[dr->start + i]];
                float su = dr->uv_map.ua * v.u + dr->uv_map.ub * v.v + dr->uv_map.uc;
                float sv = dr->uv_map.va * v.u + dr->uv_map.vb * v.v + dr->uv_map.vc;
                if (su < minU) minU = su;
                if (su > maxU) maxU = su;
                if (sv < minV) minV = sv;
                if (sv > maxV) maxV = sv;
                if (v.x < minX) minX = v.x;
                if (v.x > maxX) maxX = v.x;
                if (v.y < minY) minY = v.y;
                if (v.y > maxY) maxY = v.y;
            }
            ok = ok && fabsf(minU) < 1e-4f && fabsf(maxU - 1.f) < 1e-4f &&
                 fabsf(minV) < 1e-4f && fabsf(maxV - 1.f) < 1e-4f &&
                 fabsf(minX + 12.f) < 1e-3f && fabsf(maxX - 12.f) < 1e-3f &&
                 fabsf(minY + 15.f) < 1e-3f && fabsf(maxY - 15.f) < 1e-3f;
        }
        if (ok) {
            /* Non-square image with a corner pivot, independent scale and a quarter turn.
               Check both adapters, both topologies and all supported atlas rotations. */
            SaTexturePlacement placements[]={
                {0,SA_FREE,40,10,3,4,2,.5f,90,0,0},
                {1,SA_ADAPTIVE,40,10,3,4,2,.5f,90,0,0}
            };
            req.placements=placements;req.placement_count=2;
            ok=api->sample(runtime,&req,&frame,&error) && frame.draw_count==2;
            for (int slot=0;slot<2 && ok;++slot) {
                const SaDraw *d=frame.draws+slot;
                ok=d->slot==slot && (slot ? d->count>6 : d->count==6);
                for (uint32_t i=0;i<d->count && ok;++i) {
                    SaVertex p=frame.vertices[frame.indices[d->start+i]];
                    ok=fabsf(p.x-(3-5*p.v))<.001f && fabsf(p.y+4+80*p.u)<.001f;
                }
            }
            placements[0].scale_x=0;
            ok=ok && api->sample(runtime,&req,&frame,&error) && frame.draw_count==1 && frame.draws[0].slot==1;
        }
        api->destroy(runtime);
        if (!ok) { printf("UV map check failed for %s deg=%d\n", line, deg); return 11; }
    }
    return 0;
}

static int validate(SaGetApi get, unsigned version, const char* line) {
    const SaApi* api = get ? get(SAE_ABI) : NULL;
    int result = 0;
    if (!api || api->abi != SAE_ABI || api->size != sizeof(SaApi) || api->version != version ||
        !api->create || !api->destroy || !api->info || !api->sample || get(SAE_ABI+1) || get(0)) result = 2;
    else {
        SaError error = {0};
        if (api->create(NULL, &error) || !error.text[0]) result = 3;
        api->destroy(NULL);
        if (version < 37) {
            /* The C reader's bounds check must unwind through C into the adapter.
               A failed import must release its arena before the next successful load. */
            const uint8_t truncated[] = {1};
            SaInput input = {truncated, 1, 1, NULL, 0};
            error.text[0] = 0;
            SaRuntime* partial = api->create(&input, &error);
            if (partial || !error.text[0]) result = 12;
            api->destroy(partial);
        }
        if (!result) result = sample(api,line);
        if (!result) result = test_uv_maps(api,line);
    }
    return result;
}
int main(void) {
    int failed = 0;
#define SAE_LINE(id, line) { int err = validate(sae_get_api##id,id,line); \
    if (err) { printf("Failed ABI " line " (%d)\n",err); failed = 1; } }
#include "sae/versions.inc"
#undef SAE_LINE
    return failed;
}
