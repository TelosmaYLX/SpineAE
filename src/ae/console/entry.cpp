#include "shared/module.h"

extern "C" DllExport A_Err EntryPointFunc(SPBasicSuite* basic,A_long major,A_long minor,
                                         AEGP_PluginID id,AEGP_GlobalRefcon* ref) {
    return saeStart(basic,major,minor,id,ref);
}
