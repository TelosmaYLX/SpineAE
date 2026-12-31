#include "check.h"
#include "model/params.h"
#include <AE_Effect.h>
#include <AE_EffectCBSuites.h>
#include <AE_EffectGPUSuites.h>
#include <AE_EffectSuites.h>
#include <AE_EffectUI.h>
#include <AE_GeneralPlug.h>
#include <AE_GeneralPlugPanels.h>
#include <AE_IO.h>
#include <SPBasic.h>
#include "sae/entrypoint.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include <cstring>
#include <string_view>
#include <vector>

// Check the shipped module without AE or any extra plug-in search paths.
int SAE_MAIN {
    return runTest([&] {
#ifdef _WIN32
        CHECK(argc==2);
        auto module=LoadLibraryExW(argv[1],nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        CHECK(module);
        auto entry=[&](int id,const char* kind,const char* name) {
            auto fn=GetProcAddress(module,name);
            CHECK(fn);
            auto resource=FindResourceW(module,MAKEINTRESOURCEW(id),L"PiPL");
            CHECK(resource);
            auto data=LockResource(LoadResource(module,resource));
            CHECK(data);
            std::string_view bytes(static_cast<const char*>(data),SizeofResource(module,resource));
            CHECK(bytes.find("SpineAE")!=bytes.npos);
            if (id==16001) CHECK(bytes.find("SAE Spine")==bytes.npos && bytes.rfind("SpineAE")!=bytes.find("SpineAE"));
            CHECK(bytes.find(kind)!=bytes.npos);
            CHECK(bytes.find(name)!=bytes.npos);
            return fn;
        };
        auto symbol=[&](const char* name){return GetProcAddress(module,name);};
#else
        bool effectFirst=argc==4 && std::string_view(argv[3])=="--effect-first";
        CHECK(argc==3 || effectFirst);
        [NSApplication sharedApplication];
        auto load=[](const char* path) {
            void* handle=dlopen(path,RTLD_NOW|RTLD_LOCAL);
            if (!handle) throw std::runtime_error(dlerror());
            return handle;
        };
        auto first=load(argv[effectFirst?2:1]);
        auto console=effectFirst?load(argv[1]):first;
        auto module=effectFirst?first:load(argv[2]);
        auto symbol=[&](const char* name){return dlsym(module,name);};
        auto entry=[&](int id,const char*,const char* name) {
            auto fn=dlsym(id==16000?console:module,name);
            CHECK(fn);
            return fn;
        };
#endif
        auto entryPoint=reinterpret_cast<A_Err(*)(SPBasicSuite*,A_long,A_long,AEGP_PluginID,AEGP_GlobalRefcon*)>(
            entry(16000,"xgEA","EntryPointFunc"));
        auto effectMain=reinterpret_cast<PF_Err(*)(PF_Cmd,PF_InData*,PF_OutData*,PF_ParamDef**,PF_LayerDef*,void*)>(
            entry(16001,"TKFe","EffectMain"));
        auto viewMain=reinterpret_cast<PF_Err(*)(PF_Cmd,PF_InData*,PF_OutData*,PF_ParamDef**,PF_LayerDef*,void*)>(
            entry(16002,"TKFe","ViewMain"));
        CHECK(!symbol("sae_get_api38"));
        CHECK(!symbol("sae_get_api42"));
        CHECK(!symbol("xImportEntry"));

        // Verify registered PF_ParamDef flags on the shipped binary (e.g. collapsed angle dials).
        static PF_HandleSuite1 handleSuite{};
        handleSuite.host_new_handle=[](A_HandleSize size)->PF_Handle {
            return reinterpret_cast<PF_Handle>(new std::vector<char>(size));
        };
        handleSuite.host_lock_handle=[](PF_Handle h)->void* {
            return reinterpret_cast<std::vector<char>*>(h)->data();
        };
        handleSuite.host_unlock_handle=[](PF_Handle) {};
        handleSuite.host_get_handle_size=[](PF_Handle h)->A_HandleSize {
            return reinterpret_cast<std::vector<char>*>(h)->size();
        };
        handleSuite.host_dispose_handle=[](PF_Handle h) {
            delete reinterpret_cast<std::vector<char>*>(h);
        };
        static PF_ParamUtilsSuite3 paramSuite{};
        SPBasicSuite basic{};
        basic.AcquireSuite=[](const char* name,int32 version,const void** suite)->SPErr {
            if (!std::strcmp(name,kPFHandleSuite) && version==kPFHandleSuiteVersion1) {
                *suite=&handleSuite;
                return kSPNoError;
            }
            if (!std::strcmp(name,kPFParamUtilsSuite) && version==kPFParamUtilsSuiteVersion3) {
                *suite=&paramSuite;
                return kSPNoError;
            }
            return kSPSuiteNotFoundError;
        };
        basic.ReleaseSuite=[](const char*,int32)->SPErr { return kSPNoError; };
        auto checkSetup=[&](auto mainFn,bool expectUi) {
            std::vector<PF_ParamDef> defs;
            bool registeredUi=false;
            struct Context { std::vector<PF_ParamDef>* defs; bool* ui; } ctx{&defs,&registeredUi};
            paramSuite.PF_UpdateParamUI=[](PF_ProgPtr ref,PF_ParamIndex index,const PF_ParamDef* def)->PF_Err {
                reinterpret_cast<Context*>(ref)->defs->at(index-1).ui_flags=def->ui_flags;
                return PF_Err_NONE;
            };
            PF_InData in{};
            in.pica_basicP=&basic;
            in.effect_ref=reinterpret_cast<PF_ProgPtr>(&ctx);
            in.inter.add_param=[](PF_ProgPtr ref,PF_ParamIndex,PF_ParamDefPtr def)->PF_Err {
                reinterpret_cast<Context*>(ref)->defs->push_back(*def);
                return PF_Err_NONE;
            };
            in.inter.register_ui=[](PF_ProgPtr ref,PF_CustomUIInfo*)->PF_Err {
                *reinterpret_cast<Context*>(ref)->ui=true;
                return PF_Err_NONE;
            };
            PF_OutData out{};
            CHECK(mainFn(PF_Cmd_PARAMS_SETUP,&in,&out,nullptr,nullptr,nullptr)==PF_Err_NONE);
            CHECK(out.num_params==A_long(defs.size()+1));
            CHECK(registeredUi==expectUi);
            if (expectUi) {
                using namespace sae::ae;
                CHECK(out.num_params==Count && ResetTransform+1==PositionEnd);
                std::vector<PF_ParamDef*> params{nullptr};
                for (auto& def:defs) {
                    CHECK(def.uu.id==params.size());
                    def.uu.change_flags=0;
                    params.push_back(&def);
                }
                CHECK(!(params[PositionGroup]->flags&PF_ParamFlag_START_COLLAPSED));
                CHECK(params[ResetTransform]->param_type==PF_Param_BUTTON);
                CHECK(params[ResetTransform]->flags&PF_ParamFlag_SUPERVISE);
                CHECK(!(params[ResetTransform]->ui_flags&PF_PUI_INVISIBLE));
                CHECK(params[MotionGroup]->param_type==PF_Param_GROUP_START);
                CHECK(params[MotionEnabled]->param_type==PF_Param_CHECKBOX && !params[MotionEnabled]->u.bd.value);
                CHECK(!params[MotionEnabled]->u.bd.dephault && params[Physics]->u.bd.dephault);
                CHECK(params[Physics]->flags&PF_ParamFlag_SUPERVISE);
                CHECK(params[MotionEnabled]->flags&PF_ParamFlag_SUPERVISE);
                CHECK(!(params[MotionEnabled]->flags&PF_ParamFlag_CANNOT_TIME_VARY));
                CHECK(params[MotionEnd]->param_type==PF_Param_GROUP_END);
                for (auto p:{MoveInfluence,TurnInfluence}) {
                    CHECK(params[p]->param_type==PF_Param_FLOAT_SLIDER);
                    CHECK(!(params[p]->flags&PF_ParamFlag_CANNOT_TIME_VARY));
                }
                CHECK(params[Warmup]->flags&PF_ParamFlag_CANNOT_TIME_VARY);
                CHECK(params[Warmup]->param_type==PF_Param_FLOAT_SLIDER);
                CHECK(params[Warmup]->u.fs_d.precision==PF_Precision_INTEGER);
                CHECK(params[Warmup]->u.fs_d.slider_max==maxWarmupCycles);
                CHECK(params[Loop]->flags&PF_ParamFlag_SUPERVISE);
                params[X]->u.fs_d.value=25;
                params[Y]->u.fs_d.value=-40;
                params[Scale]->u.fs_d.value=50;
                params[Rotation]->u.ad.value=90*65536;
                params[Align]->u.pd.value=3;
                params[Expand]->u.bd.value=false;
                params[Wind]->u.fs_d.value=3;
                PF_UserChangedParamExtra change{};
                change.param_index=ResetTransform;
                CHECK(mainFn(PF_Cmd_USER_CHANGED_PARAM,&in,&out,params.data(),nullptr,&change)==PF_Err_NONE);
                CHECK(params[X]->u.fs_d.value==0 && params[Y]->u.fs_d.value==0 && params[Scale]->u.fs_d.value==100);
                CHECK(params[Rotation]->u.ad.value==0 && params[Align]->u.pd.value==2 && params[Expand]->u.bd.value);
                CHECK(params[Wind]->u.fs_d.value==3);
                for (int i=1;i<Count;++i)
                    CHECK(bool(params[i]->uu.change_flags&PF_ChangeFlag_CHANGED_VALUE)==(i>=X && i<=Expand));
                params[X]->u.fs_d.value=10;
                for (auto& def:defs) def.uu.change_flags=0;
                CHECK(mainFn(PF_Cmd_USER_CHANGED_PARAM,&in,&out,params.data(),nullptr,&change)==PF_Err_NONE);
                CHECK(params[X]->u.fs_d.value==0 && !params[Scale]->uu.change_flags);

                Binding binding;
                binding.file="rig.json";
                auto data=binding.encode();
                std::vector<char> bytes(data.c_str(),data.c_str()+data.size()+1);
                params[Data]->u.arb_d.value=reinterpret_cast<PF_Handle>(&bytes);
                auto disabled=[&](Param p){return bool(params[p]->ui_flags&PF_PUI_DISABLED);};
                auto checkPhysics=[&](bool physics,bool motion) {
                    params[Physics]->u.bd.value=physics;
                    params[MotionEnabled]->u.bd.value=motion;
                    CHECK(mainFn(PF_Cmd_UPDATE_PARAMS_UI,&in,&out,params.data(),nullptr,nullptr)==PF_Err_NONE);
                    CHECK(!disabled(Physics));
                    for (auto p:{MotionGroup,MotionEnabled,Wind,Gravity,Warmup}) CHECK(disabled(p)==!physics);
                    for (auto p:{MoveInfluence,TurnInfluence}) CHECK(disabled(p)==(!physics || !motion));
                    CHECK(bool(params[MotionEnabled]->u.bd.value)==motion && params[Wind]->u.fs_d.value==3);
                };
                checkPhysics(true,true);
                checkPhysics(false,true);
                checkPhysics(true,true);
                checkPhysics(false,false);
                checkPhysics(true,false);
                params[Warmup]->u.fs_d.value=5;
                params[Loop]->u.bd.value=false;
                CHECK(mainFn(PF_Cmd_UPDATE_PARAMS_UI,&in,&out,params.data(),nullptr,nullptr)==PF_Err_NONE);
                CHECK(disabled(Warmup) && !disabled(Wind) && !disabled(Gravity));
                params[Loop]->u.bd.value=true;
                checkPhysics(true,false);
                CHECK(!disabled(Warmup) && params[Warmup]->u.fs_d.value==5);
            }
            int angles=0,hiddenAngles=0;
            for (auto& def:defs) {
                if (def.param_type==PF_Param_ARBITRARY_DATA && def.u.arb_d.dephault)
                    handleSuite.host_dispose_handle(def.u.arb_d.dephault);
                if (def.param_type==PF_Param_ANGLE) {
                    ++angles;
                    if (def.ui_flags&PF_PUI_INVISIBLE) ++hiddenAngles;
                    CHECK((def.flags&PF_ParamFlag_START_COLLAPSED)!=0);
                }
            }
            return std::pair{angles,hiddenAngles};
        };
        auto [mainAngles,mainHidden]=checkSetup(effectMain,true);
        CHECK(mainAngles==9 && mainHidden==8);
        auto [viewAngles,viewHidden]=checkSetup(viewMain,false);
        CHECK(viewAngles==2 && viewHidden==2);

        // A CPU-only host or an incomplete OpenCL device must not claim GPU support.
        static PF_GPUDeviceSuite1 gpuSuite{};
        gpuSuite.GetDeviceInfo=[](PF_ProgPtr,A_u_long,PF_GPUDeviceInfo* info)->PF_Err {
            info->compatibleB=true;
            info->device_framework=PF_GPU_Framework_OPENCL;
            return PF_Err_NONE;
        };
        SPBasicSuite gpuHost=basic;
        gpuHost.AcquireSuite=[](const char* name,int32 version,const void** suite)->SPErr {
            if (std::strcmp(name,kPFGPUDeviceSuite) || version!=kPFGPUDeviceSuiteVersion1) return kSPSuiteNotFoundError;
            *suite=&gpuSuite;
            return kSPNoError;
        };
        for (auto mainFn:{effectMain,viewMain}) for (auto host:{&basic,&gpuHost}) {
            PF_InData in{};
            in.pica_basicP=host;
            PF_OutData out{};
            PF_GPUDeviceSetupInput input{PF_GPU_Framework_OPENCL,0};
            PF_GPUDeviceSetupOutput output{};
            PF_GPUDeviceSetupExtra setup{&input,&output};
            CHECK(mainFn(PF_Cmd_GPU_DEVICE_SETUP,&in,&out,nullptr,nullptr,&setup)==PF_Err_NONE);
            CHECK(!output.gpu_data && !(out.out_flags2&PF_OutFlag2_SUPPORTS_GPU_RENDER_F32));
        }

        // Verify the shipped AEGP console idle hook pauses all host polling and scripting during modal dialogs.
        struct HostMock {
#ifdef _WIN32
            HWND main=nullptr;
#endif
            AEGP_IdleHook idle=nullptr;
            AEGP_IdleRefcon idleRef=nullptr;
            AEGP_DeathHook death=nullptr;
            AEGP_DeathRefcon deathRef=nullptr;
            AEGP_CreatePanelHook createPanel=nullptr;
            AEGP_CreatePanelRefcon createRef=nullptr;
            AEGP_Command nextCmd=100;
            bool blockPolling=false;
            int polledSuites=0,scriptCalls=0,doCommandCalls=0;
        };
        static HostMock mock;
        mock=HostMock{};
        static AEGP_UtilitySuite6 utilSuite{};
#ifdef _WIN32
        utilSuite.AEGP_GetMainHWND=[](void* out)->A_Err {
            *reinterpret_cast<HWND*>(out)=mock.main;
            return A_Err_NONE;
        };
#endif
        utilSuite.AEGP_CauseIdleRoutinesToBeCalled=[]()->A_Err {return A_Err_NONE;};
        utilSuite.AEGP_IsScriptingAvailable=[](A_Boolean* ok)->A_Err {
            *ok=true;
            return A_Err_NONE;
        };
        utilSuite.AEGP_ExecuteScript=[](AEGP_PluginID,const A_char*,A_Boolean,AEGP_MemHandle*,AEGP_MemHandle*)->A_Err {
            ++mock.scriptCalls;
            return A_Err_GENERIC;
        };
        static AEGP_CommandSuite1 cmdSuite{};
        cmdSuite.AEGP_GetUniqueCommand=[](AEGP_Command* cmd)->A_Err {
            *cmd=mock.nextCmd++;
            return A_Err_NONE;
        };
        cmdSuite.AEGP_InsertMenuCommand=[](AEGP_Command,const A_char*,AEGP_MenuID,A_long)->A_Err { return A_Err_NONE; };
        cmdSuite.AEGP_DoCommand=[](AEGP_Command)->A_Err {
            ++mock.doCommandCalls;
            return A_Err_NONE;
        };
        static AEGP_PanelSuite1 panelSuite{};
        panelSuite.AEGP_RegisterCreatePanelHook=[](AEGP_PluginID,const A_u_char*,AEGP_CreatePanelHook fn,
                                                   AEGP_CreatePanelRefcon ref,A_Boolean)->A_Err {
            mock.createPanel=fn;mock.createRef=ref;
            return A_Err_NONE;
        };
        panelSuite.AEGP_SetTitle=[](AEGP_PanelH,const A_u_char*)->A_Err { return A_Err_NONE; };
        static AEGP_RegisterSuite5 regSuite{};
        regSuite.AEGP_RegisterCommandHook=[](AEGP_PluginID,AEGP_HookPriority,AEGP_Command,AEGP_CommandHook,
                                             AEGP_CommandRefcon)->A_Err { return A_Err_NONE; };
        regSuite.AEGP_RegisterUpdateMenuHook=[](AEGP_PluginID,AEGP_UpdateMenuHook,AEGP_UpdateMenuRefcon)->A_Err {
            return A_Err_NONE;
        };
        regSuite.AEGP_RegisterIdleHook=[](AEGP_PluginID,AEGP_IdleHook fn,AEGP_IdleRefcon ref)->A_Err {
            mock.idle=fn;mock.idleRef=ref;
            return A_Err_NONE;
        };
        regSuite.AEGP_RegisterDeathHook=[](AEGP_PluginID,AEGP_DeathHook fn,AEGP_DeathRefcon ref)->A_Err {
            mock.death=fn;mock.deathRef=ref;
            return A_Err_NONE;
        };
        regSuite.AEGP_RegisterIO=[](AEGP_PluginID,AEGP_IORefcon,const AEIO_ModuleInfo*,const AEIO_FunctionBlock4*)->A_Err {
            return A_Err_NONE;
        };
        static AEGP_IOInSuite4 ioSuite{};
        ioSuite.AEGP_AddAuxExtMap=[](const A_char*,A_long,A_long)->A_Err { return A_Err_NONE; };
        static AEGP_PFInterfaceSuite1 effectSuite{};
        effectSuite.AEGP_GetEffectLayer=[](PF_ProgPtr,AEGP_LayerH* layer)->A_Err {
            *layer=reinterpret_cast<AEGP_LayerH>(&mock);
            return A_Err_NONE;
        };
        static AEGP_LayerSuite8 layerSuite{};
        layerSuite.AEGP_GetLayerID=[](AEGP_LayerH,AEGP_LayerIDVal* id)->A_Err { *id=7;return A_Err_NONE; };
        SPBasicSuite hostBasic{};
        hostBasic.AcquireSuite=[](const char* name,int32 version,const void** suite)->SPErr {
            if (!std::strcmp(name,kAEGPPFInterfaceSuite) && version==kAEGPPFInterfaceSuiteVersion1) { *suite=&effectSuite; return kSPNoError; }
            if (!std::strcmp(name,kAEGPLayerSuite) && version==kAEGPLayerSuiteVersion8) { *suite=&layerSuite; return kSPNoError; }
            if (!std::strcmp(name,kAEGPUtilitySuite) && version==kAEGPUtilitySuiteVersion6) { *suite=&utilSuite; return kSPNoError; }
            if (!std::strcmp(name,kAEGPCommandSuite) && version==kAEGPCommandSuiteVersion1) { *suite=&cmdSuite; return kSPNoError; }
            if (!std::strcmp(name,kAEGPPanelSuite) && version==kAEGPPanelSuiteVersion1) { *suite=&panelSuite; return kSPNoError; }
            if (!std::strcmp(name,kAEGPRegisterSuite) && version==kAEGPRegisterSuiteVersion5) { *suite=&regSuite; return kSPNoError; }
            if (!std::strcmp(name,kAEGPIOInSuite) && version==kAEGPIOInSuiteVersion4) { *suite=&ioSuite; return kSPNoError; }
            if (mock.blockPolling) ++mock.polledSuites;
            return kSPSuiteNotFoundError;
        };
        hostBasic.ReleaseSuite=[](const char*,int32)->SPErr { return kSPNoError; };
#ifdef _WIN32
        mock.main=CreateWindowExW(0,L"STATIC",L"MockAE",WS_OVERLAPPEDWINDOW,0,0,400,300,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        CHECK(mock.main);
#endif
        AEGP_GlobalRefcon globalRef=nullptr;
        CHECK(entryPoint(&hostBasic,0,0,7,&globalRef)==A_Err_NONE);
        CHECK(mock.idle && mock.death && mock.createPanel);
        A_long sleep=50;
#ifdef _WIN32
        // Case 1: AE main window disabled by a modal dialog.
        EnableWindow(mock.main,FALSE);
        mock.blockPolling=true;
        CHECK(mock.idle(globalRef,mock.idleRef,&sleep)==A_Err_NONE);
        CHECK(mock.polledSuites==0 && mock.scriptCalls==0 && mock.doCommandCalls==0 && sleep==50);
        // Case 2: Main window enabled, but floating panel frame disabled by a modal dialog.
        EnableWindow(mock.main,TRUE);
        HWND floating=CreateWindowExW(0,L"STATIC",L"FloatingPanel",WS_OVERLAPPEDWINDOW,0,0,360,560,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
#else
        // A button sent through the effect bundle must reach the console before its first idle.
        PF_InData input{};
        input.pica_basicP=&hostBasic;
        PF_UserChangedParamExtra change{sae::ae::ConsoleButton};
        CHECK(effectMain(PF_Cmd_USER_CHANGED_PARAM,&input,nullptr,nullptr,nullptr,&change)==PF_Err_NONE);
        CHECK(mock.doCommandCalls==0);
        auto floating=[[NSView alloc] initWithFrame:NSMakeRect(0,0,360,560)];
#endif
        CHECK(floating);
        AEGP_PanelFunctions1 panelFns{};
        AEGP_PanelRefcon panelRef=nullptr;
        mock.blockPolling=false;
        CHECK(mock.createPanel(globalRef,mock.createRef,floating,nullptr,&panelFns,&panelRef)==A_Err_NONE);
        CHECK(panelFns.GetSnapSizes && panelFns.PopulateFlyout && panelFns.DoFlyoutCommand);
        A_LPoint size[5]{};
        A_long count=5;
        CHECK(panelFns.GetSnapSizes(panelRef,size,&count)==A_Err_NONE && count==1 && size[0].x>0 && size[0].y>0);
#ifdef _WIN32
        EnableWindow(floating,FALSE);
        mock.blockPolling=true;
        sleep=50;
        CHECK(mock.idle(globalRef,mock.idleRef,&sleep)==A_Err_NONE);
        CHECK(mock.polledSuites==0 && mock.scriptCalls==0 && mock.doCommandCalls==0 && sleep==50);
#else
        CHECK(floating.subviews.count>0);
        CHECK(mock.idle(globalRef,mock.idleRef,&sleep)==A_Err_NONE);
        CHECK(mock.doCommandCalls==1);
#endif
        CHECK(mock.death(globalRef,mock.deathRef)==A_Err_NONE);
#ifdef _WIN32
        DestroyWindow(floating);
        DestroyWindow(mock.main);

        CHECK(FreeLibrary(module));
#else
        CHECK(floating.subviews.count==0);
        CHECK(dlclose(module)==0 && dlclose(console)==0);
#endif
    });
}
