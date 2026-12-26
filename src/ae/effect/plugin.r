#include "AEConfig.h"
#include "AE_EffectVers.h"
#include "shared/version.h"
resource 'PiPL' (16001) {
    {
        Kind { AEEffect },
        Name { "SpineAE" },
        Category { "SpineAE" },
        CodeWin64X86 { "EffectMain" },
        AE_PiPL_Version { 2, 0 },
        AE_Effect_Spec_Version { PF_PLUG_IN_VERSION, PF_PLUG_IN_SUBVERS },
        AE_Effect_Version { SAE_VERSION_NUMBER },
        AE_Effect_Info_Flags { 0 },
        AE_Effect_Global_OutFlags { SAE_AE_OUT },
        AE_Effect_Global_OutFlags_2 { SAE_AE_OUT2 },
        AE_Effect_Match_Name { "SpineAE" },
        AE_Reserved_Info { 8 }
    }
};
resource 'PiPL' (16002) {
    {
        Kind { AEEffect },
        Name { "SpineAE" },
        Category { "SpineAE" },
        CodeWin64X86 { "ViewMain" },
        AE_PiPL_Version { 2, 0 },
        AE_Effect_Spec_Version { PF_PLUG_IN_VERSION, PF_PLUG_IN_SUBVERS },
        AE_Effect_Version { SAE_VERSION_NUMBER },
        AE_Effect_Info_Flags { 0 },
        AE_Effect_Global_OutFlags { SAE_VIEW_OUT },
        AE_Effect_Global_OutFlags_2 { SAE_AE_OUT2 },
        AE_Effect_Match_Name { "SpineAE View" },
        AE_Reserved_Info { 8 }
    }
};
