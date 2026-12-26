#include "effect/effect.h"
#include "AE_EffectVers.h"
#include "shared/version.h"

using namespace sae;
using namespace sae::ae;
namespace {
constexpr PF_OutFlags flags=PF_OutFlag_CUSTOM_UI|PF_OutFlag_WIDE_TIME_INPUT|PF_OutFlag_NON_PARAM_VARY|PF_OutFlag_I_EXPAND_BUFFER|
    PF_OutFlag_DEEP_COLOR_AWARE|PF_OutFlag_SEND_UPDATE_PARAMS_UI|PF_OutFlag_I_USE_SHUTTER_ANGLE;
constexpr PF_OutFlags2 flags2=
#ifdef SAE_CUDA_ENABLED
    PF_OutFlag2_SUPPORTS_GPU_RENDER_F32|
#endif
    PF_OutFlag2_PARAM_GROUP_START_COLLAPSED_FLAG|PF_OutFlag2_REVEALS_ZERO_ALPHA|
    PF_OutFlag2_SUPPORTS_SMART_RENDER|PF_OutFlag2_FLOAT_COLOR_AWARE|PF_OutFlag2_AUTOMATIC_WIDE_TIME_INPUT|
    PF_OutFlag2_SUPPORTS_GET_FLATTENED_SEQUENCE_DATA|
    PF_OutFlag2_I_MIX_GUID_DEPENDENCIES|PF_OutFlag2_SUPPORTS_THREADED_RENDERING;
constexpr PF_OutFlags viewFlags=(flags&~(PF_OutFlag_CUSTOM_UI|PF_OutFlag_SEND_UPDATE_PARAMS_UI))|PF_OutFlag_I_AM_OBSOLETE;
static_assert(viewFlags==SAE_VIEW_OUT);
static_assert(flags==SAE_AE_OUT && flags2==SAE_AE_OUT2);
static_assert(SAE_VERSION_NUMBER==SAE_SDK_VERSION);
// AE serializes effects declaring an API earlier than 13.25 even with the MFR flag.
static_assert(PF_AE_MAJOR_MINOR(PF_PLUG_IN_VERSION,PF_PLUG_IN_SUBVERS)>=PF_AE_MAJOR_MINOR(13,25));
}

static PF_Err dispatch(bool view,PF_Cmd cmd,PF_InData* in,PF_OutData* out,PF_ParamDef** params,
                       PF_LayerDef* output,void* extra) {
    static unsigned clients=0;
    try {
        switch(cmd) {
        case PF_Cmd_ABOUT:
            label(out->return_msg,sizeof(out->return_msg),SAE_ABOUT);
            break;
        case PF_Cmd_GLOBAL_SETUP:
            if (!clients) {
                loadLanguage();
                effect::observeProject(in->pica_basicP);
                effect::registerCache(in->pica_basicP,true);
            }
            ++clients;
            out->my_version=SAE_VERSION_NUMBER;
            out->out_flags=view?viewFlags:flags;
            out->out_flags2=flags2;
            break;
        case PF_Cmd_GLOBAL_SETDOWN:
            if (!--clients) {
                effect::registerCache(in->pica_basicP,false);
                purgeSources();
            }
            break;
#ifdef SAE_CUDA_ENABLED
        case PF_Cmd_GPU_DEVICE_SETUP:
            effect::gpuSetup(*in,*out,*static_cast<PF_GPUDeviceSetupExtra*>(extra));break;
        case PF_Cmd_GPU_DEVICE_SETDOWN:
            effect::gpuSetdown(*in,*static_cast<PF_GPUDeviceSetdownExtra*>(extra));break;
        case PF_Cmd_SMART_RENDER_GPU:
            effect::gpuRender(*in,*static_cast<PF_SmartRenderExtra*>(extra));break;
#endif
        case PF_Cmd_SEQUENCE_SETUP:
        case PF_Cmd_SEQUENCE_RESETUP:
            effect::readProjectMedia(in->pica_basicP);
            break;
        case PF_Cmd_PARAMS_SETUP: effect::setup(*in,*out,view); break;
        case PF_Cmd_ARBITRARY_CALLBACK:
            return arbitrary(in->pica_basicP,*static_cast<PF_ArbParamsExtra*>(extra));
        case PF_Cmd_USER_CHANGED_PARAM:
            effect::changed(*in,params,Param(static_cast<PF_UserChangedParamExtra*>(extra)->param_index));
            break;
        case PF_Cmd_GET_FLATTENED_SEQUENCE_DATA: out->sequence_data=nullptr;break;
        case PF_Cmd_EVENT: if (!view) effect::pickerEvent(*in,*out,params,*static_cast<PF_EventExtra*>(extra));break;
        case PF_Cmd_UPDATE_PARAMS_UI: if (!view) effect::update(*in,params); break;
        case PF_Cmd_SMART_PRE_RENDER: effect::preRender(*in,*static_cast<PF_PreRenderExtra*>(extra),view); break;
        case PF_Cmd_SMART_RENDER: effect::smartRender(*in,*static_cast<PF_SmartRenderExtra*>(extra)); break;
        case PF_Cmd_RENDER: effect::classic(*in,*output,view); break;
        default: break;
        }
        return PF_Err_NONE;
    } catch (const std::bad_alloc&) { return PF_Err_OUT_OF_MEMORY; }
    catch (const std::exception& e) {
        if (out) {
            label(out->return_msg,sizeof(out->return_msg),e.what());
            out->out_flags|=PF_OutFlag_DISPLAY_ERROR_MESSAGE;
        }
        return PF_Err_INTERNAL_STRUCT_DAMAGED;
    } catch (...) { return PF_Err_INTERNAL_STRUCT_DAMAGED; }
}

extern "C" DllExport PF_Err EffectMain(PF_Cmd cmd,PF_InData* in,PF_OutData* out,PF_ParamDef** params,
                                          PF_LayerDef* output,void* extra) {
    return dispatch(false,cmd,in,out,params,output,extra);
}

extern "C" DllExport PF_Err ViewMain(PF_Cmd cmd,PF_InData* in,PF_OutData* out,PF_ParamDef** params,
                                        PF_LayerDef* output,void* extra) {
    return dispatch(true,cmd,in,out,params,output,extra);
}
