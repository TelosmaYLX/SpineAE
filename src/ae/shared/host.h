#pragma once
#include "model/params.h"
#include "shared/text.h"
#include <windows.h>
#include "AEConfig.h"
#include "entry.h"
#include "AE_GeneralPlug.h"
#include "AE_GeneralPlugPanels.h"
#include "AE_EffectCBSuites.h"
#include "AE_EffectSuites.h"
#include "AE_EffectGPUSuites.h"
#include <stdexcept>

namespace sae::ae {
struct HostError : std::runtime_error {
    explicit HostError(A_Err code,const std::string& where)
        : std::runtime_error(where+" ("+std::to_string(code)+")") {}
};
inline void check(A_Err err,const char* where) {
    if (err) throw HostError(err,where);
}
#define SAE_CHECK(call) ::sae::ae::check((call),#call)
template<class T> class Suite {
    SPBasicSuite* basic_;
    const char* name_;
    int version_;
    const T* api_=nullptr;
public:
    Suite(SPBasicSuite* basic,const char* name,int version,bool optional=false)
        : basic_(basic),name_(name),version_(version) {
        const void* suite=nullptr;
        auto err=basic_->AcquireSuite(name_,version_,&suite);
        if (!optional) check(err,name);
        if (!err) api_=static_cast<const T*>(suite);
    }
    Suite(const Suite&)=delete;
    Suite& operator=(const Suite&)=delete;
    ~Suite() { if (api_) basic_->ReleaseSuite(name_,version_); }
    const T* operator->() const { return api_; }
    explicit operator bool() const { return api_!=nullptr; }
};
using Handles=Suite<PF_HandleSuite1>;
PF_Handle makeHandle(const Handles&,std::string_view);
std::string readHandle(const Handles&,PF_Handle);
PF_Err arbitrary(SPBasicSuite*,PF_ArbParamsExtra&);
bool takeWarmupMigration();
std::string takeScriptText(SPBasicSuite*,AEGP_MemHandle);
std::wstring takeText(SPBasicSuite*,AEGP_MemHandle);
fs::path chooseFile(HWND parent,const wchar_t* folderTitle=nullptr);
fs::path chooseTextureFile(HWND parent);
int chooseItem(HWND parent,const std::vector<std::string>& items,int current=-1);
HWND mainWindow(SPBasicSuite*);
bool modalDialogOpen(HWND main,HWND panel=nullptr);
bool modalDialogOpen(SPBasicSuite*,HWND panel=nullptr);
struct ScriptResult {
    A_Err err=A_Err_NONE;
    bool hasValue=false;
    std::string value,error;
    explicit operator bool() const { return !err && error.empty(); }
};
ScriptResult runScript(SPBasicSuite*,AEGP_PluginID,const char* code,bool wantResult=true);
std::string commandText(std::string_view text,std::string_view fallback="SpineAE");
inline constexpr wchar_t consoleKey[]=L"SAE.SpineConsole.Requests";
inline constexpr UINT actionMessage=WM_APP+38,pickMessage=WM_APP+39,timeMessage=WM_APP+40;
AEGP_LayerIDVal effectLayerId(PF_InData&);
bool ownsParts(const Binding&,const AEGP_LayerSuite8&,AEGP_LayerH);
bool ownsParts(const Binding&,PF_InData&);
void requestConsole(PF_InData&,Param);
void notifyConsoleTime(PF_InData&,HWND receiver=nullptr,AEGP_LayerIDVal layer=0);
}
