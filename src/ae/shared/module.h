#pragma once
#include "AEConfig.h"
#include "entry.h"
#include "AE_GeneralPlug.h"

// The two macOS bundles are thin SDK entry points over one shared implementation.
// Only host ABI types pass through the dynamic library boundary.
extern "C" A_Err saeStart(SPBasicSuite*,A_long,A_long,AEGP_PluginID,AEGP_GlobalRefcon*);
extern "C" PF_Err saeDispatch(A_Boolean view,PF_Cmd,PF_InData*,PF_OutData*,PF_ParamDef**,PF_LayerDef*,void*);
