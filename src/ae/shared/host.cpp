#include "shared/host.h"
#include <chrono>
#include <type_traits>

namespace sae::ae {
uint64_t milliseconds() {
    using Clock=std::chrono::steady_clock;
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

// AE 26.5 already expects UTF-8 for AEGP menu and undo titles. An invalid
// title can prevent a whole edit from being undone. PF control labels remain ANSI.
std::string commandText(std::string_view text,std::string_view fallback) {
#ifdef _WIN32
    static const bool utf8Titles=[] {
        wchar_t path[32768]{};
        GetModuleFileNameW(nullptr,path,DWORD(std::size(path)));
        DWORD unused=0;
        std::vector<BYTE> data(GetFileVersionInfoSizeW(path,&unused));
        VS_FIXEDFILEINFO* info=nullptr;
        UINT n=0;
        if (GetFileVersionInfoW(path,0,DWORD(data.size()),data.data()) &&
            VerQueryValueW(data.data(),L"\\",reinterpret_cast<void**>(&info),&n))
            return HIWORD(info->dwFileVersionMS)>26 ||
                   (HIWORD(info->dwFileVersionMS)==26 && LOWORD(info->dwFileVersionMS)>=5);
        return false;
    }();
    if (!utf8Titles) return platformText(text,SIZE_MAX,fallback);
#endif
    return std::string(text);
}

template<class Char>
static std::basic_string<Char> takeString(SPBasicSuite* basic,AEGP_MemHandle handle) {
    if (!handle) return {};
    Suite<AEGP_MemorySuite1> memory(basic,kAEGPMemorySuite,kAEGPMemorySuiteVersion1);
    void* ptr=nullptr;
    std::basic_string<Char> path;
    if (!memory->AEGP_LockMemHandle(handle,&ptr)) {
        if (ptr) {
            if constexpr (std::is_same_v<Char,wchar_t>) path=fromUnicode(static_cast<const A_UTF16Char*>(ptr));
            else path=static_cast<const char*>(ptr);
        }
        memory->AEGP_UnlockMemHandle(handle);
    }
    memory->AEGP_FreeMemHandle(handle);
    return path;
}

std::wstring takeText(SPBasicSuite* basic,AEGP_MemHandle handle) {
    return takeString<wchar_t>(basic,handle);
}
std::string takeScriptText(SPBasicSuite* basic,AEGP_MemHandle handle) {
    return takeString<char>(basic,handle);
}

bool modalDialogOpen(SPBasicSuite* basic,NativeWindow panel) {
    return modalDialogOpen(mainWindow(basic),panel);
}

ScriptResult runScript(SPBasicSuite* basic,AEGP_PluginID id,const char* code,bool wantResult) {
    Suite<AEGP_UtilitySuite6> util(basic,kAEGPUtilitySuite,kAEGPUtilitySuiteVersion6);
    AEGP_MemHandle result=nullptr,error=nullptr;
    ScriptResult out;
    out.err=util->AEGP_ExecuteScript(id,code,false,wantResult?&result:nullptr,&error);
    out.hasValue=result!=nullptr;
    out.value=takeScriptText(basic,result);
    out.error=takeScriptText(basic,error);
    return out;
}

AEGP_LayerIDVal effectLayerId(PF_InData& in) {
    Suite<AEGP_PFInterfaceSuite1> effect(in.pica_basicP,kAEGPPFInterfaceSuite,kAEGPPFInterfaceSuiteVersion1);
    Suite<AEGP_LayerSuite8> layers(in.pica_basicP,kAEGPLayerSuite,kAEGPLayerSuiteVersion8);
    AEGP_LayerH layer=nullptr;
    AEGP_LayerIDVal layerId=0;
    SAE_CHECK(effect->AEGP_GetEffectLayer(in.effect_ref,&layer));
    SAE_CHECK(layers->AEGP_GetLayerID(layer,&layerId));
    return layerId;
}

bool ownsParts(const Binding& b,const AEGP_LayerSuite8& layers,AEGP_LayerH layer) {
    if (b.splitMaster) {
        AEGP_LayerIDVal id=0;
        SAE_CHECK(layers.AEGP_GetLayerID(layer,&id));
        return id==b.splitMaster;
    }
    // Legacy split: Ctrl+D copied the original child IDs verbatim.
    AEGP_CompH comp=nullptr;
    SAE_CHECK(layers.AEGP_GetLayerParentComp(layer,&comp));
    for (auto& part:b.parts) {
        AEGP_LayerH child=nullptr,parent=nullptr;
        if (!layers.AEGP_GetLayerFromLayerID(comp,part.layer,&child) && child &&
            !layers.AEGP_GetLayerParent(child,&parent) && parent==layer) return true;
    }
    return false;
}
bool ownsParts(const Binding& b,PF_InData& in) {
    Suite<AEGP_PFInterfaceSuite1> effect(in.pica_basicP,kAEGPPFInterfaceSuite,kAEGPPFInterfaceSuiteVersion1);
    Suite<AEGP_LayerSuite8> layers(in.pica_basicP,kAEGPLayerSuite,kAEGPLayerSuiteVersion8);
    AEGP_LayerH layer=nullptr;
    SAE_CHECK(effect->AEGP_GetEffectLayer(in.effect_ref,&layer));
    return ownsParts(b,*layers.operator->(),layer);
}

fs::path chooseSkeletonIn(NativeWindow parent,const fs::path& path) {
    auto files=discover(path);
    if (files.empty()) throw std::runtime_error(tr("目录中没有可用的 Spine 骨架","No Spine skeleton in this folder"));
    if (files.size()==1) return files.front();
    std::vector<std::string> names;
    for (auto& f:files) names.push_back(f.filename().u8string());
    int index=chooseItem(parent,names);
    return index<0?fs::path{}:files[index];
}
}
