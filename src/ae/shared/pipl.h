#include "AEConfig.h"
#ifdef AE_OS_MAC
#include "AE_General.r"
#if defined(AE_PROC_ARM64)
#define SAE_CODE CodeMacARM64
#else
#define SAE_CODE CodeMacIntel64
#endif
#else
#define SAE_CODE CodeWin64X86
#endif
