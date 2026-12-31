#include "console/console.h"
#include <cstring>

namespace sae::ae::console {
namespace {
using Input=Suite<AEGP_IOInSuite4>;
bool supports(const A_UTF16Char* name) noexcept {
    try { return name && isSpineData(fs::u8path(utf8(fromUnicode(name)))); }
    catch (...) { return false; }
}
// AE may initialize a file directly without a preceding VerifyFileImportable.
A_Err init(AEIO_BasicData* data,const A_UTF16Char* name,AEIO_InSpecH in) {
    try {
        if (!supports(name)) return AEIO_Err_UNSUPPORTED_FILETYPE;
        Input api(const_cast<SPBasicSuite*>(data->pica_basicP),kAEGPIOInSuite,kAEGPIOInSuiteVersion4);
        SAE_CHECK(api->AEGP_SetInSpecDimensions(in,1,1));
        SAE_CHECK(api->AEGP_SetInSpecDepth(in,32));
        const A_Ratio aspect{1,1};
        const A_Time duration{1,30};
        SAE_CHECK(api->AEGP_SetInSpecHSF(in,&aspect));
        SAE_CHECK(api->AEGP_SetInSpecDuration(in,&duration));
        SAE_CHECK(api->AEGP_SetInSpecNativeFPS(in,30<<16));
        AEIO_AlphaLabel alpha{};
        alpha.version=AEIO_AlphaLabel_VERSION;
        alpha.alpha=AEIO_Alpha_STRAIGHT;
        SAE_CHECK(api->AEGP_SetInSpecAlphaLabel(in,&alpha));
        return A_Err_NONE;
    } catch (...) {return AEIO_Err_INITIALIZE_FAILED;}
}
A_Err verify(AEIO_BasicData*,AEIO_ModuleSignature,const A_UTF16Char* name,A_Boolean* ok) {
    *ok=supports(name);
    return A_Err_NONE;
}
// Spine data files are transparent stills. Only the effect draws the rig.
A_Err draw(AEIO_BasicData*,AEIO_InSpecH,const AEIO_DrawSparseFramePB*,PF_EffectWorld* world,AEIO_DrawingFlags* flags) {
    if (world && world->data) {
        for (int y=0;y<world->height;++y)
            std::memset(reinterpret_cast<char*>(world->data)+y*world->rowbytes,0,world->width*sizeof(PF_Pixel));
    }
    if (flags) *flags=0;
    return A_Err_NONE;
}
}
void registerData(SPBasicSuite* basic,AEGP_PluginID id) {
    Suite<AEGP_RegisterSuite5> reg(basic,kAEGPRegisterSuite,kAEGPRegisterSuiteVersion5);
    AEIO_ModuleInfo info{};
    info.sig='SpnD';
    label(info.name,sizeof(info.name),"SpineAE Data");
    info.flags=AEIO_MFlag_INPUT|AEIO_MFlag_FILE|AEIO_MFlag_STILL|AEIO_MFlag_NO_TIME|AEIO_MFlag_NO_OPTIONS|AEIO_MFlag_HSF_AWARE;
    info.max_width=info.max_height=1;
    info.num_filetypes=1;
    info.create_kind={info.sig,'SpAE'};
    info.read_kinds[0].mac={info.sig,AEIO_ANY_CREATOR};
    AEIO_FunctionBlock4 fn{};
    fn.AEIO_InitInSpecFromFile=init;
    fn.AEIO_VerifyFileImportable=verify;
    fn.AEIO_DrawSparseFrame=draw;
    fn.AEIO_GetInSpecInfo=[](AEIO_BasicData*,AEIO_InSpecH,AEIO_Verbiage* v)->A_Err {
        label(v->type,sizeof(v->type),"SpineAE Data"); return A_Err_NONE;
    };
    fn.AEIO_DisposeInSpec=[](AEIO_BasicData*,AEIO_InSpecH)->A_Err {return A_Err_NONE;};
    fn.AEIO_CloseSourceFiles=fn.AEIO_DisposeInSpec;
    fn.AEIO_SynchInSpec=[](AEIO_BasicData*,AEIO_InSpecH,A_Boolean* changed)->A_Err {
        if (changed) *changed=false;
        return A_Err_NONE;
    };
    fn.AEIO_GetActiveExtent=[](AEIO_BasicData*,AEIO_InSpecH,const A_Time*,A_LRect*)->A_Err {return AEIO_Err_USE_DFLT_CALLBACK;};
    fn.AEIO_GetDimensions=[](AEIO_BasicData*,AEIO_InSpecH,const AEIO_RationalScale*,A_long*,A_long*)->A_Err {return AEIO_Err_USE_DFLT_CALLBACK;};
    fn.AEIO_GetDuration=[](AEIO_BasicData*,AEIO_InSpecH,A_Time*)->A_Err {return AEIO_Err_USE_DFLT_CALLBACK;};
    fn.AEIO_GetTime=fn.AEIO_GetDuration;
    fn.AEIO_InqNextFrameTime=[](AEIO_BasicData*,AEIO_InSpecH,const A_Time*,AEIO_TimeDir,A_Boolean*,A_Time*)->A_Err {
        return AEIO_Err_USE_DFLT_CALLBACK;
    };
    fn.AEIO_FlattenOptions=[](AEIO_BasicData*,AEIO_InSpecH,AEIO_Handle* flat)->A_Err {*flat=nullptr;return A_Err_NONE;};
    fn.AEIO_InflateOptions=[](AEIO_BasicData*,AEIO_InSpecH,AEIO_Handle)->A_Err {return A_Err_NONE;};
    fn.AEIO_Idle=[](AEIO_BasicData*,AEIO_ModuleSignature,AEIO_IdleFlags*)->A_Err {return A_Err_NONE;};
    fn.AEIO_NumAuxFiles=[](AEIO_BasicData*,AEIO_InSpecH,A_long* count)->A_Err {if (count) *count=0;return A_Err_NONE;};
    SAE_CHECK(reg->AEGP_RegisterIO(id,0,&info,&fn));

    // AEIO_FileExt holds only three letters. Map the full dotted extensions
    // to this AEIO file type so AE can link and collect the original files.
    Input api(basic,kAEGPIOInSuite,kAEGPIOInSuiteVersion4);
    for (auto ext:{".skel",".atlas",".bytes",".spine"})
        SAE_CHECK(api->AEGP_AddAuxExtMap(ext,info.sig,info.create_kind.creator));
}
}
