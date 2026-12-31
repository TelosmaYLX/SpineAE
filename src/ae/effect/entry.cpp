#include "shared/module.h"

extern "C" DllExport PF_Err EffectMain(PF_Cmd cmd,PF_InData* in,PF_OutData* out,PF_ParamDef** params,
                                          PF_LayerDef* output,void* extra) {
    return saeDispatch(false,cmd,in,out,params,output,extra);
}

extern "C" DllExport PF_Err ViewMain(PF_Cmd cmd,PF_InData* in,PF_OutData* out,PF_ParamDef** params,
                                        PF_LayerDef* output,void* extra) {
    return saeDispatch(true,cmd,in,out,params,output,extra);
}
