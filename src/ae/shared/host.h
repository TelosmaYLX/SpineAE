#pragma once
#include "model/params.h"
#include "shared/text.h"
#include "shared/window.h"
#include "AEConfig.h"
#include "entry.h"
#include "AE_GeneralPlug.h"
#ifdef _WIN32
#include "AE_GeneralPlugPanels.h"
#endif
#include "AE_EffectCBSuites.h"
#include "AE_EffectSuites.h"
#include "AE_EffectGPUSuites.h"
#include <stdexcept>
#include <cstdint>
#include <vector>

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
// SDK strings always count UTF-16 code units, even with 32-bit wchar_t.
class HostText {
    std::vector<A_UTF16Char> units;
public:
    explicit HostText(std::wstring_view);
    const A_UTF16Char* c_str() const { return units.data(); }
    operator const A_UTF16Char*() const { return c_str(); }
    A_long size() const { return A_long(units.size()-1); }
};
inline HostText unicode(std::wstring_view text) { return HostText(text); }
std::wstring fromUnicode(const A_UTF16Char*,size_t length=SIZE_MAX);
std::string takeScriptText(SPBasicSuite*,AEGP_MemHandle);
std::wstring takeText(SPBasicSuite*,AEGP_MemHandle);
fs::path chooseFile(NativeWindow parent,const wchar_t* folderTitle=nullptr);
fs::path chooseSkeletonIn(NativeWindow parent,const fs::path& folder);
fs::path chooseTextureFile(NativeWindow parent);
int chooseItem(NativeWindow parent,const std::vector<std::string>& items,int current=-1);
NativeWindow mainWindow(SPBasicSuite*);
bool modalDialogOpen(NativeWindow main,NativeWindow panel=nullptr);
bool modalDialogOpen(SPBasicSuite*,NativeWindow panel=nullptr);
uint64_t milliseconds();
std::string newAssetId();
struct ScriptResult {
    A_Err err=A_Err_NONE;
    bool hasValue=false;
    std::string value,error;
    explicit operator bool() const { return !err && error.empty(); }
};
ScriptResult runScript(SPBasicSuite*,AEGP_PluginID,const char* code,bool wantResult=true);
std::string commandText(std::string_view text,std::string_view fallback="SpineAE");
AEGP_LayerIDVal effectLayerId(PF_InData&);
bool ownsParts(const Binding&,const AEGP_LayerSuite8&,AEGP_LayerH);
bool ownsParts(const Binding&,PF_InData&);
}
